// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlin.math.abs
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.pow
import kotlin.math.roundToInt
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
 * narrower a carrier, wider not this mode. Power over [minWidthHz] at least [thresholdDb] above the
 * floor finds a signal (findSignals raises it where the floor is noisier).
 * With a [rasterHz], a centre within [snapHz] of a raster position is named by that position.
 */
data class SearchProfile(
    val minWidthHz: Int,
    val maxWidthHz: Int,
    val thresholdDb: Float = 2f,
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
     * signals (fading, the stick's own lines, a busy band). The upper limit of the modes in 12.5 kHz
     * channels is not their occupied width but [NARROW_MAX_HZ]: the measured width of one
     * transmission spreads with level, fading and its neighbours (DMR on the air measured 4 to
     * 17 kHz), and «too wide» is only there to leave out TETRA, DAB and broadcast.
     */
    companion object {
        /** Below TETRA (25 kHz channels, about 22 kHz at -10 dB), above one 12.5 kHz channel with the measurement's spread. */
        const val NARROW_MAX_HZ = 18_000
        /** GMSK 8 kbit/s, BT 0.25, h 0.5: about 7 kHz occupied, in 10/12.5 kHz channels. Min: stick. */
        val TETRAPOL = SearchProfile(4_000, NARROW_MAX_HZ, rasterHz = 12_500)
        /** pi/4-DQPSK 18 ksym/s, root-raised cosine 0.35: 24.3 kHz occupied, 25 kHz channels. Min: stick. */
        val TETRA = SearchProfile(12_000, 30_000, rasterHz = 25_000)
        /** Phase 1 C4FM 4800 sym/s, ±1.8 kHz: about 8 kHz; CQPSK about 6 kHz; 12.5 kHz channels. Min: stick. */
        val P25 = SearchProfile(4_000, NARROW_MAX_HZ, rasterHz = 12_500)
        /** DMR: 4FSK 4800 sym/s, ±1944 Hz, root-raised cosine: about 8.5 kHz in 12.5 kHz channels. */
        val DMR = SearchProfile(4_000, NARROW_MAX_HZ, rasterHz = 12_500)
        /** dPMR (and NXDN 4800): 4FSK 2400 sym/s, ±1050 Hz: about 4 kHz in 6.25 kHz channels. Min: stick (close to a carrier). */
        val DPMR = SearchProfile(2_500, 7_000, rasterHz = 6_250, snapHz = 800)
        /** D-STAR: GMSK 4800 bit/s, BT 0.5, ±1.2 kHz: about 5 kHz in 12.5 kHz channels (often 6.25 apart). Min: stick. */
        val DSTAR = SearchProfile(2_500, NARROW_MAX_HZ, rasterHz = 12_500)
        /** System Fusion C4FM 4800 sym/s, ±2.7 kHz outer: about 10 kHz in 12.5 kHz channels. */
        val YSF = SearchProfile(4_000, NARROW_MAX_HZ, rasterHz = 12_500)
        /** M17: 4FSK 4800 sym/s, ±2.4 kHz outer, root-raised cosine: about 9 kHz in 12.5 kHz channels. */
        val M17 = SearchProfile(4_000, NARROW_MAX_HZ, rasterHz = 12_500)
        /**
         * Analog NFM: 11 kHz by Carson in 12.5 kHz channels, but a channel without audio is a bare
         * carrier, so narrow signals are candidates too (the signal detector judges them).
         */
        val NFM = SearchProfile(0, 16_000, rasterHz = 12_500)
        /** Sondes: RS41 GFSK 4800 bd about 10 kHz, DFM about 6 kHz, M10/M20 9600 bd about 20 kHz; 10 kHz raster (SondeSearch). Min: stick. */
        val SONDE = SearchProfile(3_000, 25_000, rasterHz = SondeSearch.RASTER, snapHz = 2_000)
    }
}

/*
 * The detector's constants rest on the statistics of the searches' spectrum: a bin of the mean of 57
 * transforms spreads about 0.6 dB, the same smoothed over the minimum width of a signal (9 bins for
 * 4 kHz) about 0.2 dB. Width limits come from the profiles.
 */
/** Threshold over the floor in standard deviations of the smoothed floor (6: about one false peak in 10^9 bins of Gaussian noise). */
private const val SIGMA_K = 6f
/** A rise of the smoothed trace by more than this over its lowest point since the peak starts the next signal (twice-ish its noise at 10 sigma). */
private const val VALLEY_DB = 2f
/** A line: at least this far above the spectrum around it, and this far down 3 bins (1.4 kHz) beside its peak (a Hann window's main lobe is 2 bins). */
private const val LINE_DB = 10f
private const val LINE_BINS = 3
/** The spectrum around a line: bins 4..16 (1.9..7.5 kHz) to each side. */
private const val LINE_AROUND = 16
/** Width measured where the signal is within this of its (smoothed) peak, but never below half its SNR in dB. */
private const val WIDTH_DB = 10f

/**
 * The signals in one window of the searches' spectrum ([mean] and [max] in dB, DC in the middle,
 * [binHz] apart) for [profile]. Only signals whose centre lies in the usable part of the window
 * (the DC hole and band edges of [planScanWindows]) are returned; neighbouring windows cover the rest.
 *
 * 1. Lines: a bin far above the spectrum around it and narrow (a carrier, a stick spur) is a
 *    signal of its own; for what follows it is replaced by the level around it, so a line on or
 *    beside a modulated signal neither hides it nor splits it.
 * 2. Modulated signals: the power is summed over the profile's minimum width at every bin (a
 *    channel measurement at every position, not only on the raster), against the floor (the lower
 *    quartile of that trace, so a busy window does not raise it) and a threshold of [SIGMA_K] times
 *    the floor's spread, at least the profile's
 *    [SearchProfile.thresholdDb]. Above it, signals are taken from the highest point outwards until
 *    the trace rises again (a neighbour). Centre and width are measured on the unsmoothed spectrum.
 * 3. The same on [max]: what only the maximum over the dwell shows is [FoundSignal.peakOnly].
 */
fun findSignals(mean: FloatArray, max: FloatArray, binHz: Double, profile: SearchProfile): List<FoundSignal> {
    val n = mean.size
    require(max.size == n && n > 4 * LINE_AROUND) { "mean and max: same size" }
    val edge = scanEdgeHz((binHz * n).toInt()).toDouble()
    val hole = SCAN_HOLE_HZ.toDouble()
    val usable = { c: Double -> abs(c) in hole..edge }
    // floor and spread from the usable bins only: beyond the edges the stick's filters droop, in the
    // hole sits the DC spike, and either would raise the spread and with it the threshold
    val inSpan = (0 until n).filter { usable((it - n / 2) * binHz) }.toIntArray()
    if (inSpan.size < 4 * LINE_AROUND) return emptyList()
    val w = max(4, (profile.minWidthHz / binHz).roundToInt()) or 1  // odd, at least 5 bins
    val lin = DoubleArray(n) { 10.0.pow(mean[it] / 10.0) }
    val linMax = DoubleArray(n) { 10.0.pow(max[it] / 10.0) }

    val out = mutableListOf<FoundSignal>()
    val lines = mutableListOf<IntRange>()
    // 1. lines in the mean, taken out of both spectra
    val smoothed0 = smooth(lin, w)
    val floor0 = floorOf(smoothed0, inSpan)
    for (p in LINE_AROUND until n - LINE_AROUND) {
        if (lin[p] < lin[p - 1] || lin[p] < lin[p + 1]) continue
        val around = around(lin, p)
        if (lin[p] < around * 10.0.pow(LINE_DB / 10.0)) continue
        if (lin[p - LINE_BINS] > lin[p] / 10.0.pow(LINE_DB / 10.0) || lin[p + LINE_BINS] > lin[p] / 10.0.pow(LINE_DB / 10.0)) continue
        var lo = p - LINE_BINS
        var hi = p + LINE_BINS
        // the window's side lobes of a strong line: out to where it is down to twice the level around
        while (lo > p - LINE_AROUND && lin[lo - 1] > 2 * around) lo--
        while (hi < p + LINE_AROUND && lin[hi + 1] > 2 * around) hi++
        val fl = 10.0.pow(floor0 / 10.0)
        val s = measure(lin, p, lo..hi, fl, 10 * log10(lin[p] / fl), binHz, n, false)
        if (usable(s.centreHz)) out += s
        lines += lo..hi
        val aroundMax = around(linMax, p)
        for (k in lo..hi) { lin[k] = around; linMax[k] = aroundMax }
    }
    // 2. and 3.
    val steady = wide(lin, w, binHz, profile, inSpan, false, emptyList(), out)
    wide(linMax, w, binHz, profile, inSpan, true, steady + lines, out)
    return out.filter { usable(it.centreHz) }.sortedBy { it.centreHz }
}

/** Modulated signals in [lin] (one of the two spectra, lines taken out); returns their extents. */
private fun wide(lin: DoubleArray, w: Int, binHz: Double, profile: SearchProfile, inSpan: IntArray, peakOnly: Boolean, before: List<IntRange>, out: MutableList<FoundSignal>): List<IntRange> {
    val n = lin.size
    val s = smooth(lin, w)
    val floor = floorOf(s, inSpan)
    // spread of the smoothed trace over its floor, in the usable span: from the lower part (q25 - q5
    // is 0.97 sigma), so busy stretches do not raise it
    val r = FloatArray(inSpan.size) { s[inSpan[it]] - floor }.also { it.sort() }
    val sigma = (r[r.size / 4] - r[r.size / 20]) / 0.97f
    val thr = max(profile.thresholdDb, SIGMA_K * sigma)
    val above = BooleanArray(n) { s[it] - floor > thr }
    val taken = BooleanArray(n)
    val extents = mutableListOf<IntRange>()
    while (true) {
        var p = -1
        for (k in 0 until n) if (above[k] && !taken[k] && (p < 0 || s[k] > s[p])) p = k
        if (p < 0) break
        fun walk(step: Int): Int {
            var k = p
            var low = s[p]
            while (k + step in 0 until n && above[k + step] && !taken[k + step] && s[k + step] <= low + VALLEY_DB) {
                k += step
                if (s[k] < low) low = s[k]
            }
            return k
        }
        val part = walk(-1)..walk(1)
        for (k in part) taken[k] = true
        // what the maximum shows beside a steady signal or a line is part of it
        if (peakOnly && before.any { b -> part.first - b.last <= w && b.first - part.last <= w }) continue
        extents += part
        val fl = 10.0.pow(floor / 10.0)
        out += measure(lin, p, part, fl, (s[p] - floor).toDouble(), binHz, n, peakOnly, 10.0.pow(s[p] / 10.0))
    }
    return extents
}

/** Linear power averaged over [w] bins around every bin, in dB. */
private fun smooth(lin: DoubleArray, w: Int): FloatArray {
    val n = lin.size
    val sum = DoubleArray(n + 1)
    for (k in 0 until n) sum[k + 1] = sum[k] + lin[k]
    return FloatArray(n) { k ->
        val a = max(0, k - w / 2)
        val b = minOf(n, k + w / 2 + 1)
        (10 * log10((sum[b] - sum[a]) / (b - a))).toFloat()
    }
}

/**
 * The floor of [s]: the lower quartile of its usable bins ([inSpan]), one value for the window.
 * A running quartile over about 330 kHz (to follow a tilted floor) was tried on recordings and
 * found more false candidates and fewer real ones than this.
 */
private fun floorOf(s: FloatArray, inSpan: IntArray): Float = FloatArray(inSpan.size) { s[inSpan[it]] }.also { it.sort() }[inSpan.size / 4]

/** Median of the bins 4..16 to each side of [p] (the spectrum around a line, without the line). */
private fun around(lin: DoubleArray, p: Int): Double {
    val v = ((p - LINE_AROUND)..(p - LINE_BINS - 1)).map { lin[it] } + ((p + LINE_BINS + 1)..(p + LINE_AROUND)).map { lin[it] }
    return v.sorted()[v.size / 2]
}

/**
 * Centre (power over the floor, weighted), width and SNR of the signal peaking at [p] inside [part].
 * The width is measured on a 3-bin average where it is within [WIDTH_DB] of [top] (the line's peak or
 * the smoothed peak of a modulated signal), but not below half the SNR in dB (a weak signal).
 */
private fun measure(lin: DoubleArray, p: Int, part: IntRange, floorLin: Double, snrDb: Double, binHz: Double, n: Int, peakOnly: Boolean, top: Double = lin[p]): FoundSignal {
    val level = max(top / 10.0.pow(WIDTH_DB / 10.0), floorLin * 10.0.pow(snrDb / 20.0))
    fun avg(k: Int) = (lin[max(part.first, k - 1)] + lin[k] + lin[minOf(part.last, k + 1)]) / 3
    var lo = p
    while (lo - 1 in part && avg(lo - 1) >= level) lo--
    var hi = p
    while (hi + 1 in part && avg(hi + 1) >= level) hi++
    var sw = 0.0
    var sx = 0.0
    for (k in lo..hi) {
        val x = max(0.0, lin[k] - floorLin)
        sw += x
        sx += x * k
    }
    val centreBin = if (sw > 0) sx / sw else p.toDouble()
    return FoundSignal((centreBin - n / 2) * binHz, (hi - lo + 1) * binHz, snrDb.toFloat(), peakOnly)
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

