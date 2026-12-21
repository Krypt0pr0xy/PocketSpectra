// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withTimeoutOrNull
import kotlin.math.abs
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.pow
import kotlin.math.sqrt

/*
 * Retune check: is a steady narrow line a signal on the air, or one the receiver makes itself?
 *
 * The stick is retuned by about half its band and the line looked for again. A signal on the air
 * stays at its frequency (and level); a line made inside the receiver is tied to the tuner or the
 * converter and moves with the centre, an image of a strong signal moves twice as far (out of the
 * window), and an overload or mixing product usually is somewhere else or gone. Back on the first
 * centre the line must be there again, or the signal simply stopped. On request one more look at a
 * second sample rate catches lines tied to the rate (a harmonic of the sample clock stays where it
 * is when only the centre moves).
 *
 * The shift has a small odd part so that it is no multiple of the spacings a comb of the receiver
 * has (fractions of the rate, of the crystal's 600 kHz comb, channel rasters): a comb tied to the
 * centre would otherwise put its next line on the old frequency and look like it stayed.
 *
 * What it cannot tell: a line from electronics near the antenna (a switching supply, a clock) is on
 * the air as far as the stick knows and stays; so do the crystal's own harmonics (28.8 MHz, the
 * 600 kHz comb): those are in the stick's line table ([STICK_COMBS]) and in the spur filter. Nor
 * do third-order products of two strong signals, made in the stick's front end: they are fixed in
 * frequency like the signals.
 * Bursts are not decided: whether one is there in a look is chance (a line on for part of a look,
 * or there in one look at a centre and not in the next, is [RetuneVerdict.BURSTY]).
 *
 * Pure apart from the [look] the caller gives (the searches' spectrum after a retune), so it runs
 * against synthetic spectra in the tests.
 */

/** What the retune check found out about a line. */
enum class RetuneVerdict {
    /**
     * Still at its frequency with a similar level after the retune: no image and nothing tied to
     * the centre. A signal on the air, interference from close by, or a mixing product of strong
     * signals made in the stick itself (intermodulation is fixed in frequency too).
     */
    STAYS,
    /** At the same distance from the stick centre after the retune: made in the receiver. */
    MOVED,
    /** Gone after the retune (twice), back on the first centre: made in the receiver (an image, overload, mixing). */
    GONE,
    /** Stays when only the centre moves, but is gone at the second sample rate and back at the first: tied to the rate. */
    RATE,
    /** At its frequency after the retune, but more than [RETUNE_LEVEL_DB] stronger or weaker: not clear. */
    LEVEL,
    /** Gone after the retune and not back on the first centre: the signal stopped; not clear. */
    ENDED,
    /** On for only part of a look, or there in one look at a centre and not in the next: comes and goes, not decided. */
    BURSTY,
    /** No line at least [RETUNE_MIN_DB] over the floor at the frequency in the first look. */
    NO_LINE,
    /** A look could not be measured (dropped, timed out), the time ran out, or no centre fits. */
    NOT_MEASURED;

    /** True: made by the receiver; false: on the air; null: not decided. */
    val artefact: Boolean? get() = when (this) {
        STAYS -> false
        MOVED, GONE, RATE -> true
        else -> null
    }
}

/**
 * The check's answer: [verdict] on the line at [lineHz] (where the first look measured it,
 * [levelDb] over the floor). [shiftHz]: how far the centre was moved (0 if it was not);
 * [secondLevelDb]: the line at its frequency after the retune (null: not there);
 * [looks] taken, [elapsedMs] in all.
 */
data class RetuneResult(
    val verdict: RetuneVerdict,
    val lineHz: Double,
    val levelDb: Float = 0f,
    val shiftHz: Long = 0,
    val secondLevelDb: Float? = null,
    val looks: Int = 0,
    val elapsedMs: Long = 0,
)

/**
 * A line in one look: its centre as an offset from the window centre, its level over the floor,
 * the dwell's maximum over its mean at the peak, and its width where the mean is within 10 dB of
 * the peak.
 */
data class LineLevel(val offsetHz: Double, val levelDb: Float, val burstDb: Float, val widthHz: Double = 0.0)

/** A line must be this far over the floor in the first look to be checked (so its absence later means something). */
const val RETUNE_MIN_DB = 10f
/** A line is there in a later look when its peak is this far over the floor. */
const val RETUNE_PRESENT_DB = 6f
/** Levels within this of each other are the same line (the tuner's passband and the dwell's spread). */
const val RETUNE_LEVEL_DB = 6f
/**
 * The maximum over the mean at a line's peak may exceed what a steady line of its level shows by
 * this much. On the stick a line with mains hum on it (73.378 MHz, 11 dB) came up to 3.9 dB over;
 * a carrier on for 15 % of the dwell is about 7 dB over.
 */
const val RETUNE_BURST_DB = 5f
/** The smallest centre move that tells anything: well beyond a line's width and the frequency tolerance. */
const val RETUNE_MIN_SHIFT_HZ = 100_000L
/** The odd part of the shift keeps the shift at least this far from a multiple of the receiver's comb spacings. */
const val RETUNE_ODD_MIN_HZ = 3_000L
/** The odd part is looked for within this of the planned shift. */
private const val RETUNE_ODD_RANGE_HZ = 50_000L
/** The line does not land within this of the mirror of its first place (the image of a line tied to the centre would be there): a few line widths. */
private const val RETUNE_MIRROR_GUARD_HZ = 10_000L
/** Kept inside the usable part of a window by this much (the line's width, the planned odd part). */
private const val RETUNE_MARGIN_HZ = 10_000L
/** The check needs windows that reach past the DC hole: not below this rate. */
const val RETUNE_MIN_RATE = 1_000_000
/** The dwell of one look when the check runs on its own (a search uses its windows' dwell): about 120 transforms at 1.92 MS/s. */
const val RETUNE_DWELL_MS = 250
/** Time for one check by default: up to five looks over the network (about 0.6 s to retune and skip, the dwell, the read). */
const val RETUNE_BUDGET_MS = 8_000L

/** How close the line must be to where it is expected: two bins, at least 1 kHz (the estimate of a line's centre, the tuner's step). */
fun retuneToleranceHz(rate: Int): Double = max(1_000.0, 2.0 * rate / NativeSdr.SEARCH_BINS)

/** Distances from a window centre where a line can be measured: [SCAN_HOLE_HZ]..[scanEdgeHz] with [RETUNE_MARGIN_HZ] inside. */
private fun usableLo(): Long = SCAN_HOLE_HZ + RETUNE_MARGIN_HZ
private fun usableHi(rate: Int): Long = scanEdgeHz(rate) - RETUNE_MARGIN_HZ

/**
 * Spacings of combs the receiver makes: halvings of the sample rate (down to about 15 kHz), the
 * crystal's 600 kHz comb and its fractions, the 25 and 12.5 kHz channel rasters.
 */
private fun combSpacings(rate: Int): List<Double> =
    (1..7).map { rate / 2.0.pow(it) } + listOf(600_000.0, 300_000.0, 200_000.0, 100_000.0, 50_000.0, 25_000.0, 12_500.0)

/** How far [shiftHz] is from the nearest multiple of any of the receiver's comb spacings. */
fun combDistanceHz(shiftHz: Long, rate: Int): Double = combSpacings(rate).minOf { p ->
    val r = abs(shiftHz.toDouble()) % p
    minOf(r, p - r)
}

/**
 * Where to put the stick for the second look: for a line at offset [offsetHz] from [centreHz] at
 * [rate], a centre about half the stick's band away (rate / 2) that puts the line in the usable
 * part of the window on the other side of the centre (smaller shifts on the same side only where
 * that does not fit), not on the mirror of its first place, with the shift no multiple of a comb
 * spacing ([combDistanceHz] at least [RETUNE_ODD_MIN_HZ] where one is found within ±50 kHz).
 * [minCentreHz]..[maxCentreHz]: where the stick can be tuned. Null if no centre fits.
 */
fun retuneCentre(centreHz: Long, offsetHz: Double, rate: Int, minCentreHz: Long = 0, maxCentreHz: Long = MAX_FREQ_HZ): Long? {
    val x = abs(offsetHz).toLong()
    val dir = if (offsetHz < 0) -1L else 1L
    val lo = usableLo()
    val hi = usableHi(rate)
    if (x < lo - RETUNE_MARGIN_HZ || x > hi + RETUNE_MARGIN_HZ || hi <= lo) return null
    val target = rate / 2L
    // (direction of the centre move, shortest and longest shift): the line goes to the other side
    // of the centre, or stays on its side closer in or further out
    val spans = listOf(
        Triple(dir, x + lo, x + hi),
        Triple(dir, x - hi, x - lo),
        Triple(-dir, 0L, hi - x),
    )
    var best: Pair<Long, Long>? = null  // direction, shift
    for ((d, a0, b0) in spans) {
        // at least the smallest useful shift, and the centre in the tuning range
        val a = max(a0, RETUNE_MIN_SHIFT_HZ)
        val b = minOf(b0, if (d > 0) maxCentreHz - centreHz else centreHz - minCentreHz)
        if (a > b) continue
        var s = target.coerceIn(a, b)
        // the mirror: the line at -x, where the image of a line tied to the centre would be
        val mirror = if (d == dir) 2 * x else -1L
        if (mirror > 0 && abs(s - mirror) < RETUNE_MIRROR_GUARD_HZ) {
            s = listOf(mirror + RETUNE_MIRROR_GUARD_HZ, mirror - RETUNE_MIRROR_GUARD_HZ).firstOrNull { it in a..b } ?: continue
        }
        s = oddShift(s, a, b, mirror, rate)
        if (best == null || abs(s - target) < abs(best.second - target)) best = d to s
    }
    return best?.let { (d, s) -> centreHz + d * s }
}

/**
 * [s] moved by the smallest odd part (100 Hz steps, within ±[RETUNE_ODD_RANGE_HZ] and [a]..[b], off
 * the mirror) that puts it [RETUNE_ODD_MIN_HZ] off every comb spacing; else the one furthest off.
 */
private fun oddShift(s: Long, a: Long, b: Long, mirror: Long, rate: Int): Long {
    var best = s
    var bestDist = -1.0
    for (k in 0..(RETUNE_ODD_RANGE_HZ / 100)) {
        for (c in longArrayOf(s + 100 * k, s - 100 * k)) {
            if (c !in a..b || (mirror > 0 && abs(c - mirror) < RETUNE_MIRROR_GUARD_HZ)) continue
            val dist = combDistanceHz(c, rate)
            if (dist >= RETUNE_ODD_MIN_HZ) return c
            if (dist > bestDist) { best = c; bestDist = dist }
        }
    }
    return best
}

/** A centre for a line at [lineHz] at [rate] that puts it in the usable part, as close to [preferredOffsetHz] as fits. */
fun lineCentre(lineHz: Double, rate: Int, preferredOffsetHz: Double): Long {
    val lo = usableLo().toDouble()
    val hi = usableHi(rate).toDouble()
    val sgn = if (preferredOffsetHz < 0) -1.0 else 1.0
    val off = sgn * abs(preferredOffsetHz).coerceIn(lo, max(lo, hi))
    return Math.round(lineHz - off)
}

/**
 * The line nearest [offsetHz] (within [tolHz]) in one look ([mean], [max] in dB, DC in the middle,
 * [binHz] apart): the highest bin there that is a local peak in the mean, its centre (power over
 * the floor, weighted over the peak and its neighbours), its level over the floor (the median of
 * the usable bins), the maximum over the mean at the peak and the width. Null if there is no peak
 * at least [RETUNE_PRESENT_DB] over the floor, or the place is outside the window.
 */
fun lineAt(mean: FloatArray, max: FloatArray, binHz: Double, offsetHz: Double, tolHz: Double, floorDb: Float = lookFloor(mean, binHz)): LineLevel? {
    val n = mean.size
    val first = maxOf(1, Math.floor((offsetHz - tolHz) / binHz).toInt() + n / 2)
    val last = minOf(n - 2, Math.ceil((offsetHz + tolHz) / binHz).toInt() + n / 2)
    var p = -1
    for (k in first..last) {
        if (mean[k] < mean[k - 1] || mean[k] < mean[k + 1]) continue
        if (abs((k - n / 2) * binHz - offsetHz) > tolHz + binHz / 2) continue
        if (p < 0 || mean[k] > mean[p]) p = k
    }
    if (p < 0 || mean[p] - floorDb < RETUNE_PRESENT_DB) return null
    val fl = 10.0.pow(floorDb / 10.0)
    var sw = 0.0
    var sx = 0.0
    for (k in p - 1..p + 1) {
        val w = max(0.0, 10.0.pow(mean[k] / 10.0) - fl)
        sw += w
        sx += w * k
    }
    val c = if (sw > 0) sx / sw else p.toDouble()
    // within 10 dB of the peak, but not below half its level over the floor (a weak line)
    val edge = max(mean[p] - 10f, floorDb + (mean[p] - floorDb) / 2)
    var lo = p
    while (lo > 0 && mean[lo - 1] >= edge) lo--
    var hi = p
    while (hi < n - 1 && mean[hi + 1] >= edge) hi++
    return LineLevel((c - n / 2) * binHz, mean[p] - floorDb, max[p] - mean[p], (hi - lo + 1) * binHz)
}

/** The maximum over the mean of one look where there is only noise: the median over the usable bins (about 6.6 dB for a dwell of 57 transforms). */
fun noiseBurstDb(mean: FloatArray, max: FloatArray, binHz: Double): Float {
    val n = mean.size
    val edge = scanEdgeHz((binHz * n).toInt())
    val v = (0 until n).filter { abs((it - n / 2) * binHz).toLong() in SCAN_HOLE_HZ..edge }.map { max[it] - mean[it] }.sorted()
    return if (v.isEmpty()) 0f else v[v.size / 2]
}

/**
 * Whether [l] was on for only part of the look: a narrow line (a carrier) by the maximum a steady
 * line of its level shows ([steadyBurstLimitDb]); a wider one, whose bins swing like noise with the
 * modulation, by the maximum over the mean of the noise ([noiseBurstDb]) plus [RETUNE_BURST_DB].
 */
fun isBurst(l: LineLevel, noiseBurstDb: Float): Boolean =
    if (l.widthHz <= RETUNE_LINE_MAX_HZ) l.burstDb > steadyBurstLimitDb(l.levelDb, noiseBurstDb) else l.burstDb > noiseBurstDb + RETUNE_BURST_DB

/** Whether the maximum of look [l] shows a line at [offsetHz] (on for part of the dwell). */
private fun inMax(l: RetuneLook, binHz: Double, offsetHz: Double, tolHz: Double): Boolean =
    lineAt(l.second, l.second, binHz, offsetHz, tolHz, lookFloor(l.second, binHz)) != null

/** The floor of one look: the median of its mean over the usable part ([SCAN_HOLE_HZ]..[scanEdgeHz] from the centre). */
fun lookFloor(mean: FloatArray, binHz: Double): Float {
    val n = mean.size
    val edge = scanEdgeHz((binHz * n).toInt())
    val v = (0 until n).filter { abs((it - n / 2) * binHz).toLong() in SCAN_HOLE_HZ..edge }.map { mean[it] }.sorted()
    return if (v.isEmpty()) mean.sorted()[n / 2] else v[v.size / 2]
}

/**
 * What the maximum over the mean at a steady line [levelDb] over the floor is at most (dB): the
 * line plus the highest noise of the dwell's transforms, whose maximum over its mean the noise
 * shows ([noiseBurstDb]: about 4.5 to 5.5 times its power for 57 to 150 transforms), plus
 * [RETUNE_BURST_DB]. More than that and the line was on for only part of the dwell.
 */
fun steadyBurstLimitDb(levelDb: Float, noiseBurstDb: Float): Float {
    val s = 10.0.pow(levelDb / 10.0)
    val peak = (sqrt(s) + sqrt(10.0.pow(noiseBurstDb / 10.0))).pow(2)
    return (10 * log10(peak / (s + 1))).toFloat() + RETUNE_BURST_DB
}

/** One look of the searches' spectrum: mean and maximum in dB, DC in the middle. */
typealias RetuneLook = Pair<FloatArray, FloatArray>

/**
 * Runs the check on the line near [lineHz] (looked for within ±[searchHz]) with the stick at
 * [centreHz] and [rate]. [look] retunes the stick (centre, rate) and returns the searches'
 * spectrum over one dwell, or null if it could not be measured; [first] is a look already taken
 * at [centreHz] (a search's window), so it is not taken again. [secondRate]: one more look there
 * for lines tied to the rate (null: none; the app's button and [checkWindowLines] do not use it).
 * The check stops with [RetuneVerdict.NOT_MEASURED] when [budgetMs] are used up ([now]: a clock in
 * ms; a look still running then is cancelled). The caller puts the stick back.
 *
 * Looks: 1 at [centreHz] (finds the line; a burst ends the check), 2 at [retuneCentre]; a line
 * that stays at its frequency and level is [RetuneVerdict.STAYS] (with [secondRate] only after a
 * look there and, if it is gone, one more back at the first rate: [RetuneVerdict.RATE]); one that
 * is gone gets look 3 back at [centreHz]: not there, [RetuneVerdict.ENDED]; there again and in
 * look 2 at the same distance from the centre, [RetuneVerdict.MOVED]; otherwise look 4 at the
 * second centre once more, and only if it is still gone there (also in the maximum, so a signal
 * that comes and goes in longer bursts is not taken for the receiver's), [RetuneVerdict.GONE].
 */
suspend fun retuneCheck(
    lineHz: Double,
    centreHz: Long,
    rate: Int,
    look: suspend (centreHz: Long, rate: Int) -> RetuneLook?,
    now: () -> Long,
    first: RetuneLook? = null,
    searchHz: Double = retuneToleranceHz(rate),
    secondRate: Int? = null,
    minCentreHz: Long = 0,
    budgetMs: Long = RETUNE_BUDGET_MS,
): RetuneResult {
    val start = now()
    var looks = 0
    fun done(v: RetuneVerdict, hz: Double = lineHz, level: Float = 0f, shift: Long = 0, second: Float? = null) =
        RetuneResult(v, hz, level, shift, second, looks, now() - start)
    suspend fun take(c: Long, r: Int): RetuneLook? {
        currentCoroutineContext().ensureActive()
        val left = budgetMs - (now() - start)
        if (left <= 0) return null
        looks++
        // the budget holds inside a look too: over the network a retune and its skip take seconds
        return withTimeoutOrNull(left) { look(c, r) }
    }
    val tol = retuneToleranceHz(rate)
    val bin = rate.toDouble() / NativeSdr.SEARCH_BINS

    // 1. the line, where it is now
    val l1 = (first ?: take(centreHz, rate)) ?: return done(RetuneVerdict.NOT_MEASURED)
    val line = lineAt(l1.first, l1.second, bin, lineHz - centreHz, max(searchHz, tol))
        ?: return done(RetuneVerdict.NO_LINE)
    val f = centreHz + line.offsetHz
    if (line.levelDb < RETUNE_MIN_DB) return done(RetuneVerdict.NO_LINE, f, line.levelDb)
    if (isBurst(line, noiseBurstDb(l1.first, l1.second, bin))) return done(RetuneVerdict.BURSTY, f, line.levelDb)
    val same = { l: LineLevel? -> l != null && abs(l.levelDb - line.levelDb) <= RETUNE_LEVEL_DB }

    // 2. half a band away
    val c2 = retuneCentre(centreHz, line.offsetHz, rate, minCentreHz) ?: return done(RetuneVerdict.NOT_MEASURED, f, line.levelDb)
    val s = c2 - centreHz
    val l2 = take(c2, rate) ?: return done(RetuneVerdict.NOT_MEASURED, f, line.levelDb, s)
    val at = lineAt(l2.first, l2.second, bin, f - c2, tol)
    // there, but on for only part of this look
    if (at != null && isBurst(at, noiseBurstDb(l2.first, l2.second, bin))) return done(RetuneVerdict.BURSTY, f, line.levelDb, s, at.levelDb)
    if (at != null && !same(at)) return done(RetuneVerdict.LEVEL, f, line.levelDb, s, at.levelDb)
    if (at != null) {
        val r2 = secondRate?.takeIf { it != rate } ?: return done(RetuneVerdict.STAYS, f, line.levelDb, s, at.levelDb)
        // 4. at the second rate, the line where it can be measured there
        val c4 = lineCentre(f, r2, line.offsetHz)
        val l4 = take(c4, r2) ?: return done(RetuneVerdict.NOT_MEASURED, f, line.levelDb, s, at.levelDb)
        val bin4 = r2.toDouble() / NativeSdr.SEARCH_BINS
        if (same(lineAt(l4.first, l4.second, bin4, f - c4, retuneToleranceHz(r2)))) return done(RetuneVerdict.STAYS, f, line.levelDb, s, at.levelDb)
        // 5. gone at the other rate: back at the first, it is tied to the rate; not back, it stopped
        val l5 = take(centreHz, rate) ?: return done(RetuneVerdict.NOT_MEASURED, f, line.levelDb, s, at.levelDb)
        val back = same(lineAt(l5.first, l5.second, bin, line.offsetHz, tol))
        return done(if (back) RetuneVerdict.RATE else RetuneVerdict.ENDED, f, line.levelDb, s, at.levelDb)
    }
    // not in the mean, but in the maximum: on for part of the look
    if (inMax(l2, bin, f - c2, tol)) return done(RetuneVerdict.BURSTY, f, line.levelDb, s)
    // gone from its frequency: where did it go?
    val moved = same(lineAt(l2.first, l2.second, bin, line.offsetHz, tol))
    // 3. back on the first centre: there again, the receiver made it
    val l3 = take(centreHz, rate) ?: return done(RetuneVerdict.NOT_MEASURED, f, line.levelDb, s)
    if (!same(lineAt(l3.first, l3.second, bin, line.offsetHz, tol))) return done(RetuneVerdict.ENDED, f, line.levelDb, s)
    if (moved) return done(RetuneVerdict.MOVED, f, line.levelDb, s)
    // 4. gone without a trace: once more on the second centre, so bursts that happen to fall on
    // the first centre's looks are not taken for the receiver's
    val l4 = take(c2, rate) ?: return done(RetuneVerdict.NOT_MEASURED, f, line.levelDb, s)
    val again = lineAt(l4.first, l4.second, bin, f - c2, tol)
    if (again != null || inMax(l4, bin, f - c2, tol)) return done(RetuneVerdict.BURSTY, f, line.levelDb, s, again?.levelDb)
    return done(RetuneVerdict.GONE, f, line.levelDb, s)
}

/** A found signal this narrow is a line the retune check is for (a carrier measures 1 to 2 kHz at -10 dB). */
const val RETUNE_LINE_MAX_HZ = 3_000.0
/** A search checks at most this many lines per window, strongest first: at most 12 more looks, about 8 s over the network. */
const val RETUNE_LINES_PER_WINDOW = 4

/**
 * For a search, before steady lines of one window are listed: [signals] found ([findSignals]) in
 * the window at [centreHz], whose look is [first]. Each steady narrow line ([RETUNE_LINE_MAX_HZ],
 * not [FoundSignal.peakOnly], at least [RETUNE_MIN_DB]) gets the [retuneCheck], strongest first,
 * at most [maxChecks] and within [budgetMs] for the window; the others are not checked (null).
 * Returns every signal with its result; a search leaves out those whose verdict is an
 * [RetuneVerdict.artefact]. Afterwards the stick is wherever the last look left it.
 */
suspend fun checkWindowLines(
    signals: List<FoundSignal>,
    centreHz: Long,
    rate: Int,
    first: RetuneLook,
    look: suspend (centreHz: Long, rate: Int) -> RetuneLook?,
    now: () -> Long,
    maxChecks: Int = RETUNE_LINES_PER_WINDOW,
    minCentreHz: Long = 0,
    budgetMs: Long = RETUNE_BUDGET_MS,
): List<Pair<FoundSignal, RetuneResult?>> {
    val start = now()
    val lines = signals.filter { it.widthHz <= RETUNE_LINE_MAX_HZ && !it.peakOnly && it.snrDb >= RETUNE_MIN_DB }
        .sortedByDescending { it.snrDb }.take(maxChecks)
    val results = mutableMapOf<FoundSignal, RetuneResult>()
    for (l in lines) {
        val left = budgetMs - (now() - start)
        if (left <= 0) break
        // the window's own look finds each line: no look of its own for the first step
        results[l] = retuneCheck(centreHz + l.centreHz, centreHz, rate, look, now, first = first, minCentreHz = minCentreHz, budgetMs = left)
    }
    return signals.map { it to results[it] }
}

/** For the log: «168.5690 MHz +32 dB: MOVED (centre +960.1 kHz, 3 looks, 1.9 s)». */
fun RetuneResult.describe(): String =
    "%.4f MHz %+.0f dB: %s (centre %+.1f kHz%s, %d looks, %.1f s)".format(
        java.util.Locale.ROOT, lineHz / 1e6, levelDb, verdict, shiftHz / 1e3,
        secondLevelDb?.let { " %+.0f dB there".format(java.util.Locale.ROOT, it) } ?: "", looks, elapsedMs / 1e3,
    )
