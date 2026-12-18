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
 * Counts of the Iridium recogniser (iridium.h). It looks at the timing and the shape of the bursts
 * only: nothing is demodulated, no message, no position.
 */
data class IridiumStats(
    /** At least three bursts on the 90 ms frame grid in the last 30 s, and at least half of them. */
    val recognised: Boolean = false,
    /** Iridium-shaped bursts (length, width, carrier at the start) since the start. */
    val bursts: Long = 0,
    /** Of them on the 90 ms frame grid. */
    val onGrid: Long = 0,
    /** Bursts of another length or width or without the carrier. */
    val other: Long = 0,
    /** Iridium-shaped bursts per second over the last 30 s. */
    val perSecond: Float = 0f,
    /** Raster positions (41.667 kHz) with a burst in the last 30 s. */
    val channels: Int = 0,
    /** Share of the last 30 s's bursts on the frame grid, 0..1. */
    val gridFit: Float? = null,
    /**
     * Share of their centres on the 41.667 kHz raster, 0..1, shifted by one of up to two offsets: each
     * satellite has its own Doppler. [rasterOffsetHz] of the largest group, [rasterOffset2Hz] of a second.
     */
    val rasterFit: Float? = null,
    val rasterOffsetHz: Float? = null,
    val rasterOffset2Hz: Float? = null,
    val lastLengthMs: Float? = null,
    val lastWidthHz: Float? = null,
    /** SNR in 41.667 kHz: last, lowest, highest. */
    val snrDb: Float? = null,
    val minSnrDb: Float? = null,
    val maxSnrDb: Float? = null,
)

/** Polls the native Iridium recogniser while the function runs. Nothing is stored. */
class IridiumRunner(private val scope: CoroutineScope) {
    private val _stats = MutableStateFlow(IridiumStats())
    val stats: StateFlow<IridiumStats> = _stats
    private var job: Job? = null

    /** Starts polling with fresh counts (the engine mode starts the recogniser anew). */
    fun start() {
        stop()
        _stats.value = IridiumStats()
        job = scope.launch {
            while (isActive) {
                pollRound("IRIDIUM") { handle(String(Engine.iridiumPoll(), Charsets.ISO_8859_1)) }
                delay(500)
            }
        }
    }

    /** Stops polling; the counts stay on the screen. */
    fun stop() {
        job?.cancel()
        job = null
    }

    /** One state record from jni.cpp iridiumPoll (fields separated by 0x1F). */
    internal fun handle(raw: String) {
        val f = raw.split('\u001f')
        if (f.size < 15) return
        fun l(k: Int) = f[k].toLongOrNull() ?: 0L
        fun x(k: Int) = f[k].toFloatOrNull()?.takeIf { it.isFinite() }
        _stats.value = IridiumStats(
            recognised = f[0] == "1",
            bursts = l(1),
            onGrid = l(2),
            other = l(3),
            perSecond = x(4) ?: 0f,
            channels = f[5].toIntOrNull() ?: 0,
            gridFit = x(6),
            rasterFit = x(7),
            rasterOffsetHz = x(8),
            rasterOffset2Hz = x(9),
            lastLengthMs = x(10),
            lastWidthHz = x(11),
            snrDb = x(12),
            minSnrDb = x(13),
            maxSnrDb = x(14),
        )
    }
}
