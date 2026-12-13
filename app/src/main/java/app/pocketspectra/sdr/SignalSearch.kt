// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlin.math.abs
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.pow
import kotlin.math.roundToLong

/*
 * Building blocks of a search that takes its candidates from the peaks of the searches' spectrum
 * (NativeSdr.searchSpectrumRead: mean and maximum power over a dwell) instead of from raster
 * positions. Pure functions; no search uses them yet.
 */

/**
 * A signal in one stick window: [centreHz] beside the window centre (power-weighted), [widthHz]
 * where it is within 10 dB of its peak, [snrDb] of its peak (three bins, noise taken out) over the
 * noise floor, [peakOnly] when only the maximum over the dwell showed it (on for part of the
 * dwell, e.g. one TDMA slot).
 */
data class FoundSignal(val centreHz: Double, val widthHz: Double, val snrDb: Float, val peakOnly: Boolean)

/** What a found signal is for a search: worth a check, an unmodulated line, or too wide for the mode. */
enum class SignalKind { CANDIDATE, CARRIER, TOO_WIDE }

/**
 * What one search looks for. A signal [minWidthHz]..[maxWidthHz] wide (at -10 dB) is a candidate,
 * narrower a carrier, wider not this mode. [thresholdDb] above the noise floor finds a signal.
 * With a [rasterHz], a centre within [snapHz] of a raster position is named by that position.
 */
data class SearchProfile(
    val minWidthHz: Int,
    val maxWidthHz: Int,
    val thresholdDb: Float = 4f,
    val rasterHz: Int = 0,
    val snapHz: Int = 1_000,
) {
    fun classify(s: FoundSignal): SignalKind = when {
        s.widthHz < minWidthHz -> SignalKind.CARRIER
        s.widthHz > maxWidthHz -> SignalKind.TOO_WIDE
        else -> SignalKind.CANDIDATE
    }

    /**
     * The frequency a signal at [hz] is listed under: the raster position (grid through
     * [rasterOrigin]) when within [snapHz], else the measured frequency to 100 Hz.
     */
    fun name(hz: Double, rasterOrigin: Long = 0): Long {
        if (rasterHz > 0) {
            val pos = rasterOrigin + ((hz - rasterOrigin) / rasterHz).roundToLong() * rasterHz
            if (abs(hz - pos) <= snapHz) return pos
        }
        return (hz / 100).roundToLong() * 100
    }

    /*
     * Widths are the -10 dB width of the signal as findSignals measures it (469 Hz bins): a
     * plain carrier measures about 1 to 2 kHz, so every minimum is above that. The values rest on
     * the modulation's occupied bandwidth; those marked «stick» still need confirming on real
     * signals (fading, the stick's own lines, a busy band).
     */
    companion object {
        /** GMSK 8 kbit/s, BT 0.25, h 0.5: about 7 kHz occupied, in 10/12.5 kHz channels. Min/max: stick. */
        val TETRAPOL = SearchProfile(4_000, 12_000, rasterHz = 12_500)
        /** pi/4-DQPSK 18 ksym/s, root-raised cosine 0.35: 24.3 kHz occupied, 25 kHz channels. Min: stick. */
        val TETRA = SearchProfile(12_000, 30_000, rasterHz = 25_000)
        /** Phase 1 C4FM 4800 sym/s, ±1.8 kHz: about 8 kHz; CQPSK about 6 kHz; 12.5 kHz channels. Stick. */
        val P25 = SearchProfile(4_000, 13_000, rasterHz = 12_500)
        /** DMR: 4FSK 4800 sym/s, ±1944 Hz, root-raised cosine: about 8.5 kHz in 12.5 kHz channels. */
        val DMR = SearchProfile(4_000, 13_000, rasterHz = 12_500)
        /** dPMR (and NXDN 4800): 4FSK 2400 sym/s, ±1050 Hz: about 4 kHz in 6.25 kHz channels. Min: stick (close to a carrier). */
        val DPMR = SearchProfile(2_500, 7_000, rasterHz = 6_250, snapHz = 800)
        /** D-STAR: GMSK 4800 bit/s, BT 0.5, ±1.2 kHz: about 5 kHz in 12.5 kHz channels (often 6.25 apart). Min: stick. */
        val DSTAR = SearchProfile(2_500, 9_000, rasterHz = 12_500)
        /** System Fusion C4FM 4800 sym/s, ±2.7 kHz outer: about 10 kHz in 12.5 kHz channels. */
        val YSF = SearchProfile(4_000, 13_000, rasterHz = 12_500)
        /** M17: 4FSK 4800 sym/s, ±2.4 kHz outer, root-raised cosine: about 9 kHz in 12.5 kHz channels. */
        val M17 = SearchProfile(4_000, 13_000, rasterHz = 12_500)
        /**
         * Analog NFM: 11 kHz by Carson in 12.5 kHz channels, but a channel without audio is a bare
         * carrier, so narrow signals are candidates too (the signal detector judges them).
         */
        val NFM = SearchProfile(0, 16_000, rasterHz = 12_500)
        /** Sondes: RS41 GFSK 4800 bd about 10 kHz, DFM about 6 kHz, M10/M20 9600 bd about 20 kHz; 10 kHz raster (SondeSearch). Min: stick. */
        val SONDE = SearchProfile(3_000, 25_000, rasterHz = SondeSearch.RASTER, snapHz = 2_000)
    }
}

/** Factor on the floor's spread (median minus 10 % quantile) the threshold is never below. */
private const val SPREAD_K = 4f
/** Parts of a signal this close (dB) to the lowest point since its peak still belong to it; a rise beyond starts the next. */
private const val VALLEY_DB = 3f
/** Width measured where the signal is within this of its peak. */
private const val WIDTH_DB = 10f

/**
 * The signals in one window of the searches' spectrum: [mean] and [max] in dB, DC in the middle,
 * [binHz] apart. Only signals whose centre lies in the usable part of the window are returned
 * (the DC hole and band edges of [planScanWindows]); neighbouring windows cover the rest.
 *
 * The noise floor is the lower quartile of the usable bins, so a busy window does not raise it.
 * A bin above floor + threshold belongs to a signal; runs of such bins less than [mergeHz] apart
 * are one run. Inside a run, signals are taken from the strongest bin outwards until the level
 * rises again by more than [VALLEY_DB] (a neighbour). Runs seen only in [max] are [FoundSignal.peakOnly].
 * The threshold is [thresholdDb], or more when the floor is noisier (short dwell).
 */
fun findSignals(mean: FloatArray, max: FloatArray, binHz: Double, thresholdDb: Float = 4f, mergeHz: Double = 3_000.0): List<FoundSignal> {
    val n = mean.size
    require(max.size == n && n > 16) { "mean and max: same size" }
    val rate = (binHz * n).toInt()
    val edge = scanEdgeHz(rate).toDouble()
    val hole = SCAN_HOLE_HZ.toDouble()
    fun off(i: Int) = (i - n / 2) * binHz
    val usable = (0 until n).filter { abs(off(it)) in hole..edge }
    if (usable.size < 16) return emptyList()

    fun floorAndThreshold(a: FloatArray): Pair<Float, Float> {
        val v = FloatArray(usable.size) { a[usable[it]] }.also { it.sort() }
        val floor = v[v.size / 4]
        val spread = v[v.size / 2] - v[v.size / 10]
        return floor to max(thresholdDb, SPREAD_K * spread)
    }
    val (meanFloor, meanThr) = floorAndThreshold(mean)
    val (maxFloor, maxThr) = floorAndThreshold(max)
    val inMean = BooleanArray(n) { mean[it] > meanFloor + meanThr }
    val inMax = BooleanArray(n) { max[it] > maxFloor + maxThr }

    // runs of bins above the threshold in either spectrum, gaps under mergeHz bridged
    val gap = max(1, (mergeHz / binHz).toInt())
    val runs = mutableListOf<IntRange>()
    var i = 0
    while (i < n) {
        if (!inMean[i] && !inMax[i]) { i++; continue }
        val a = i
        var b = i
        var j = i + 1
        while (j < n && j - b <= gap) {
            if (inMean[j] || inMax[j]) b = j
            j++
        }
        runs += a..b
        i = b + 1
    }

    val out = mutableListOf<FoundSignal>()
    val taken = BooleanArray(n)
    for (run in runs) {
        val steady = mutableListOf<IntRange>()
        // first what the mean shows, then what only the maximum shows
        for (peakOnly in listOf(false, true)) {
            val level = if (peakOnly) max else mean
            val floor = if (peakOnly) maxFloor else meanFloor
            val seen = if (peakOnly) inMax else inMean
            while (true) {
                val p = run.filter { seen[it] && !taken[it] }.maxByOrNull { level[it] } ?: break
                val part = extent(level, p, run, taken)
                for (k in part) taken[k] = true
                // the edge of a steady signal can show only in the maximum: part of that signal
                if (peakOnly && steady.any { s -> part.first - s.last <= gap && s.first - part.last <= gap }) continue
                if (!peakOnly) steady += part
                val signal = measure(level, floor, p, part, binHz, n, peakOnly)
                if (abs(signal.centreHz) in hole..edge) out += signal
            }
        }
    }
    return out.sortedBy { it.centreHz }
}

/** The bins of the signal peaking at [p]: outwards inside [run] until the level rises again (a neighbour) or a taken bin. */
private fun extent(level: FloatArray, p: Int, run: IntRange, taken: BooleanArray): IntRange {
    fun walk(step: Int): Int {
        var k = p
        var low = level[p]
        while (k + step in run && !taken[k + step] && level[k + step] <= low + VALLEY_DB) {
            k += step
            if (level[k] < low) low = level[k]
        }
        return k
    }
    return walk(-1)..walk(1)
}

/** Centre (power-weighted over the bins within [WIDTH_DB] of the peak), width and SNR of one signal. */
private fun measure(level: FloatArray, floor: Float, p: Int, part: IntRange, binHz: Double, n: Int, peakOnly: Boolean): FoundSignal {
    var lo = p
    while (lo - 1 in part && level[lo - 1] >= level[p] - WIDTH_DB) lo--
    var hi = p
    while (hi + 1 in part && level[hi + 1] >= level[p] - WIDTH_DB) hi++
    val floorLin = 10.0.pow(floor / 10.0)
    var sw = 0.0
    var sx = 0.0
    for (k in lo..hi) {
        val w = max(0.0, 10.0.pow(level[k] / 10.0) - floorLin)
        sw += w
        sx += w * k
    }
    val centreBin = if (sw > 0) sx / sw else p.toDouble()
    // the SNR from the peak and its neighbours with the noise taken out: the single highest bin
    // of a signal is lifted by the noise
    var top = 0.0
    var m = 0
    for (k in max(lo, p - 1)..minOf(hi, p + 1)) { top += 10.0.pow(level[k] / 10.0); m++ }
    val snr = 10 * log10(max(top / m - floorLin, floorLin * 0.01) / floorLin)
    return FoundSignal((centreBin - n / 2) * binHz, (hi - lo + 1) * binHz, snr.toFloat(), peakOnly)
}

/**
 * Stick centres for a search over [fromHz]..[toHz] at [rate]: every frequency of the range lies in
 * the usable part ([SCAN_HOLE_HZ]..[scanEdgeHz] from the centre) of at least one window. Each next
 * window is placed so the first frequency not yet covered sits at the low end of its lower half;
 * near the top of the tuner (no centre above [MAX_FREQ_HZ]) at the low end of its upper half.
 */
fun planSearchWindows(fromHz: Long, toHz: Long, rate: Int): List<Long> {
    val edge = scanEdgeHz(rate) - 1_000   // inside the limit, as planScanWindows keeps its channels
    val hole = SCAN_HOLE_HZ
    require(edge > hole + 1_000) { "Abtastrate $rate zu klein für den Suchlauf" }
    val centres = mutableListOf<Long>()
    // the end of the usable stretch of a window that covers x (x itself when none does)
    fun coveredTo(x: Long): Long {
        var best = x - 1
        for (c in centres) {
            val d = x - c
            if (d in -edge..-hole) best = max(best, c - hole)
            if (d in hole..edge) best = max(best, c + edge)
        }
        return best
    }
    var x = fromHz
    while (x <= toHz) {
        val end = coveredTo(x)
        if (end >= x) { x = end + 1; continue }
        centres += if (x + edge <= MAX_FREQ_HZ) x + edge else x - hole
        x = coveredTo(x) + 1
    }
    return centres.sorted()
}

