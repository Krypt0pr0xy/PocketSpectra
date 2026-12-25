// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/**
 * One DECT carrier (dect.h): how busy it is, from the energy of its bursts. Nothing of a burst is
 * read. [slotsPerFrame], [busyShare] and [levelDbfs] are those of its last window (the last sweep,
 * about a second), [busyShareAll] since the start; null before the carrier was watched.
 */
data class DectCarrier(
    /** c = 0..9 of ETSI EN 300 175-2: centre 1897.344 - c x 1.728 MHz. */
    val index: Int,
    val frames: Long = 0,
    /** Busy slots per 10 ms frame (0..24). */
    val slotsPerFrame: Float? = null,
    /** The most busy slots counted in one frame since the start. */
    val maxSlots: Int = 0,
    /** Share of the time with energy over the floor, 0..1. */
    val busyShare: Float? = null,
    val busyShareAll: Float? = null,
    /** Mean power of the bursts (dBFS); null without a burst in the last window. */
    val levelDbfs: Float? = null,
    /** The noise floor (dBFS per 9.26 us bin). */
    val floorDbfs: Float? = null,
) {
    val hz: Long get() = DectRunner.carrierHz(index)
}

data class DectStats(
    val carriers: List<DectCarrier> = List(DectRunner.CARRIERS) { DectCarrier(it) },
    /** Complete sweeps over the five windows. */
    val sweeps: Int = 0,
    /** Busy slots per frame over the whole band in each of the last sweeps (oldest first). */
    val history: List<Float> = emptyList(),
) {
    /** Busy slots per frame over the whole band (0..240), from each carrier's last window; null before a sweep. */
    val bandSlots: Float? get() = if (carriers.any { it.slotsPerFrame == null }) null else carriers.sumOf { it.slotsPerFrame!!.toDouble() }.toFloat()
}

/**
 * The DECT band occupancy while the function runs (engine mode DECT, 3.456 MS/s, only on a HackRF
 * One or rad1o). It tunes the five windows of two carriers in turn, [DWELL_MS] each, and reads the
 * counters of the native view after each. Energy only: nothing is demodulated, decoded or recorded,
 * and nothing is stored beyond these counters, which end with the function.
 */
class DectRunner(private val scope: CoroutineScope) {
    private val _stats = MutableStateFlow(DectStats())
    val stats: StateFlow<DectStats> = _stats
    private var job: Job? = null
    private var last: List<Raw>? = null

    /** One carrier of a record from jni.cpp dectPoll. */
    internal data class Raw(val frames: Long, val bins: Long, val busy: Long, val slots: Long, val bursts: Long, val maxSlots: Int, val power: Double, val floor: Float?)

    /** Starts the sweeps with fresh counts (the engine mode starts the view anew). */
    fun start() {
        stop()
        _stats.value = DectStats()
        last = null
        job = scope.launch {
            var w = 0
            while (isActive) {
                Engine.setHwFrequency(windowHz(w))
                delay(DWELL_MS)
                pollRound("DECT") { handle(String(Engine.dectPoll(), Charsets.ISO_8859_1), sweepDone = w == WINDOWS - 1) }
                w = (w + 1) % WINDOWS
            }
        }
    }

    /** Stops the sweeps; the counts stay on the screen until the next start. */
    fun stop() {
        job?.cancel()
        job = null
    }

    /** One record (fields 0x1F, carriers 0x1E, see DectRx::record); [sweepDone]: the last window of a sweep was read. */
    internal fun handle(raw: String, sweepDone: Boolean) {
        val parts = raw.split('\u001e')
        if (parts.size != CARRIERS + 1) return
        val now = parts.drop(1).map { p ->
            val f = p.split('\u001f')
            if (f.size < 8) return
            fun l(k: Int) = f[k].toLongOrNull() ?: 0L
            Raw(l(0), l(1), l(2), l(3), l(4), f[5].toIntOrNull() ?: 0, f[6].toDoubleOrNull() ?: 0.0, f[7].toFloatOrNull()?.takeIf { it.isFinite() })
        }
        val before = last ?: List(CARRIERS) { Raw(0, 0, 0, 0, 0, 0, 0.0, null) }
        last = now
        val old = _stats.value
        val carriers = now.mapIndexed { i, n ->
            val b = before[i]
            val o = old.carriers[i]
            val frames = n.frames - b.frames
            val bins = n.bins - b.bins
            val busy = n.busy - b.busy
            if (frames <= 0) {
                // not watched since the last poll: its last window's values stay
                o.copy(frames = n.frames, maxSlots = n.maxSlots, floorDbfs = n.floor ?: o.floorDbfs)
            } else {
                DectCarrier(
                    index = i,
                    frames = n.frames,
                    slotsPerFrame = (n.slots - b.slots).toFloat() / frames,
                    maxSlots = n.maxSlots,
                    busyShare = if (bins > 0) busy.toFloat() / bins else null,
                    busyShareAll = if (n.bins > 0) n.busy.toFloat() / n.bins else null,
                    levelDbfs = if (busy > 0) (10 * Math.log10((n.power - b.power) / busy)).toFloat() else null,
                    floorDbfs = n.floor,
                )
            }
        }
        var next = old.copy(carriers = carriers)
        if (sweepDone) {
            val band = next.bandSlots
            next = next.copy(sweeps = old.sweeps + 1, history = if (band == null) old.history else (old.history + band).takeLast(HISTORY))
        }
        _stats.value = next
    }

    companion object {
        const val CARRIERS = 10
        const val WINDOWS = 5
        const val SLOTS = 24
        /** Each window this long (the retune and the skipped samples included: about 60 ms of it). */
        const val DWELL_MS = 250L
        /** Sweeps kept for the history (about a minute). */
        const val HISTORY = 48
        private const val F0_HZ = 1_897_344_000L
        /** Between carriers 4 and 5: the middle of the ten (shown above the view). */
        const val BAND_CENTER_HZ = 1_889_568_000L
        private const val SPACING_HZ = 1_728_000L

        /** Carrier c (0..9): 1897.344 MHz down to 1881.792 MHz (ETSI EN 300 175-2, 4.1.1). */
        fun carrierHz(c: Int): Long = F0_HZ - c * SPACING_HZ

        /** Window w (0..4) between carriers 2w and 2w+1, 864 kHz from each (DectRx::windowHz). */
        fun windowHz(w: Int): Long = F0_HZ - 2 * w * SPACING_HZ - SPACING_HZ / 2
    }
}
