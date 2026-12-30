// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlin.math.abs
import kotlin.math.roundToLong

/*
 * Search for the continuous carriers of a trunked network (Tetrapol, TETRA and P25, each with its
 * own profile and decoder check): instead of tuning every raster step and
 * waiting for the decoder, the range is swept in gap-free stick windows ([planSearchWindows]),
 * each looked at once with the searches' spectrum, and every carrier of the profile's width
 * ([findSignals]) is checked once by the decoder at its own centre. The result is a list of all
 * carriers found, not only the first.
 */

/** What the decoder made of a carrier. */
enum class CarrierState {
    /** No frame synchronisation within the check: not this system, or too weak. */
    NO_SYNC,
    /** Frames in sync, no broadcast (system information) within the check: a traffic channel, or a control channel not read. */
    IN_SYNC,
    /** Frames in sync and a broadcast read: a control channel. */
    CONTROL,
}

/**
 * One carrier of the list: [freqHz] as listed (raster position or 100 Hz, see
 * [SearchProfile.name]; corrected by the decoder's frequency error after a check in sync),
 * [measuredHz] the centre the spectrum showed (where it was checked), [levelDb] over the noise
 * floor, [info] what the broadcast said (null if none was read or not confirmed).
 */
data class FoundCarrier<C>(val freqHz: Long, val measuredHz: Long, val levelDb: Float, val state: CarrierState, val info: C? = null)

/** The decoder's verdict on one carrier; [freqErrHz] its measured offset of the carrier from where it was tuned (null: none). */
data class CarrierCheck<C>(val state: CarrierState, val info: C? = null, val freqErrHz: Int? = null)

/** A carrier of one window, before its check: absolute frequency and level over the floor. */
data class CarrierCandidate(val hz: Long, val levelDb: Float)

/**
 * Where a search is: window [window] of [windows] (1-based, 0 before the first), the carrier being
 * checked or null; [skipped] windows so far that could not be measured (nothing found there).
 */
data class CarrierSearchProgress(val window: Int, val windows: Int, val checkingHz: Long? = null, val done: Boolean = false, val elapsedMs: Long = 0, val skipped: Int = 0)

/** The spectrum search needs windows that reach past the DC hole: below this rate a search goes step by step. */
const val MIN_SEARCH_RATE = 1_000_000

/** Two carriers closer than this are one (Tetrapol channels are 10 or 12.5 kHz apart, P25 6.25 or 12.5, TETRA 25; findSignals joins runs within 3 kHz). */
const val CARRIER_MERGE_HZ = 3_000L

/** The decoder's frequency error is taken for the listed frequency only up to this (beyond, the check found something else). */
const val CARRIER_CORRECT_MAX_HZ = 2_500

/**
 * How far beyond the ends of the range a measured centre may lie and still be checked: half a
 * channel of the profile's raster (12.5 kHz without one). A carrier on the end frequency itself
 * measures a few hundred Hz to either side (the stick's frequency error, the estimate).
 */
fun rangeToleranceHz(profile: SearchProfile): Long = (if (profile.rasterHz > 0) profile.rasterHz else 12_500) / 2L

/**
 * The carriers of one window worth a check: signals the profile calls candidates, as absolute
 * frequencies ([centerHz] + offset) inside [fromHz]..[toHz] (with [rangeToleranceHz] at the ends), not within [CARRIER_MERGE_HZ] of one
 * already listed ([known], found from an overlapping window) or of a stronger one of this window;
 * strongest first.
 */
fun windowCandidates(signals: List<FoundSignal>, centerHz: Long, profile: SearchProfile, fromHz: Long, toHz: Long, known: List<FoundCarrier<*>> = emptyList()): List<CarrierCandidate> {
    val out = mutableListOf<CarrierCandidate>()
    signals.filter { profile.classify(it) == SignalKind.CANDIDATE }
        .map { CarrierCandidate(centerHz + it.centreHz.roundToLong(), it.snrDb) }
        .filter { it.hz in (fromHz - rangeToleranceHz(profile))..(toHz + rangeToleranceHz(profile)) }
        .sortedByDescending { it.levelDb }
        .forEach { c ->
            if (known.none { abs(it.measuredHz - c.hz) <= CARRIER_MERGE_HZ } && out.none { abs(it.hz - c.hz) <= CARRIER_MERGE_HZ }) out += c
        }
    return out
}

/**
 * [list] with the checked [candidate] added, sorted by frequency. A check in sync with a plausible
 * frequency error lists the carrier where the decoder found it; the name follows the profile's
 * raster rule.
 */
fun <C> addCarrier(list: List<FoundCarrier<C>>, candidate: CarrierCandidate, check: CarrierCheck<C>, profile: SearchProfile): List<FoundCarrier<C>> {
    val err = check.freqErrHz?.takeIf { check.state != CarrierState.NO_SYNC && abs(it) <= CARRIER_CORRECT_MAX_HZ } ?: 0
    val hz = profile.name((candidate.hz + err).toDouble())
    return (list + FoundCarrier(hz, candidate.hz, candidate.levelDb, check.state, check.info)).sortedBy { it.freqHz }
}

/**
 * The carrier to stay on after a search: the strongest control channel with its broadcast read,
 * else the strongest control channel, else (with [inSync]) the strongest carrier in sync; null if
 * there is none. TETRA and P25 leave [inSync] off: there a carrier in sync without a control
 * channel can be one that carries calls, and the search does not go there by itself.
 */
fun <C> bestCarrier(list: List<FoundCarrier<C>>, inSync: Boolean = true): FoundCarrier<C>? =
    list.filter { it.state == CarrierState.CONTROL && it.info != null }.maxByOrNull { it.levelDb }
        ?: list.filter { it.state == CarrierState.CONTROL }.maxByOrNull { it.levelDb }
        ?: list.filter { inSync && it.state == CarrierState.IN_SYNC }.maxByOrNull { it.levelDb }

/**
 * One pass over a range. The [Host] owns the stick and the decoder; this class only decides what
 * to look at and what to check, so it runs the same against a fake host in the tests.
 */
class CarrierSearch<C>(private val profile: SearchProfile, private val host: Host<C>) {
    interface Host<C> {
        /**
         * Retunes the stick to [centerHz] and returns the searches' spectrum over [dwellMs]
         * (mean, max: dB, DC in the middle), or null if the window could not be measured
         * (dropped, timed out). Throws CancellationException when the search must end.
         */
        suspend fun look(centerHz: Long, dwellMs: Int): Pair<FloatArray, FloatArray>?

        /** Tunes the decoder to [hz] (inside the window just looked at) and checks it. Throws CancellationException when the search must end. */
        suspend fun check(hz: Long): CarrierCheck<C>

        /** Progress and the list so far, after every step. */
        fun update(progress: CarrierSearchProgress, carriers: List<FoundCarrier<C>>)

        /** Milliseconds of a clock, for the pass time. */
        fun now(): Long
    }

    /** Sweeps [fromHz]..[toHz] once at [rate] ([ppm]: the stick's correction, for its own lines) and returns every carrier found. */
    suspend fun run(fromHz: Long, toHz: Long, rate: Int, ppm: Int = 0): List<FoundCarrier<C>> {
        val windows = planSearchWindows(fromHz, toHz, rate)
        val start = host.now()
        var list = emptyList<FoundCarrier<C>>()
        var skipped = 0
        host.update(CarrierSearchProgress(0, windows.size), list)
        for ((i, centre) in windows.withIndex()) {
            currentCoroutineContext().ensureActive()
            host.update(CarrierSearchProgress(i + 1, windows.size, elapsedMs = host.now() - start, skipped = skipped), list)
            val look = host.look(centre, profile.dwellMs(centre))
            if (look == null) { skipped++; continue }
            val (mean, max) = look
            val signals = findSignals(mean, max, rate.toDouble() / mean.size, profile, stickLines(centre, rate / 2L, ppm))
            for (c in windowCandidates(signals, centre, profile, fromHz, toHz, list)) {
                currentCoroutineContext().ensureActive()
                host.update(CarrierSearchProgress(i + 1, windows.size, c.hz, elapsedMs = host.now() - start, skipped = skipped), list)
                list = addCarrier(list, c, host.check(c.hz), profile)
            }
        }
        host.update(CarrierSearchProgress(windows.size, windows.size, done = true, elapsedMs = host.now() - start, skipped = skipped), list)
        return list
    }
}
