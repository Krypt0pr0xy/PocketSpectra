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
 * Counts of the Wireless M-Bus recogniser (wmbus.h). Meter identities, manufacturer codes and
 * readings are personal data and never leave the native recogniser: only how many telegrams were
 * synchronised, how many had a right CRC, in which mode, how often and how strong.
 */
data class WmbusStats(
    /** A good telegram in the last 60 s. */
    val recognised: Boolean = false,
    /** Telegrams with a sync word and a plausible length field. */
    val synced: Long = 0,
    /** Of them with a right CRC of the first block. */
    val good: Long = 0,
    val modeT: Long = 0,
    val modeC: Long = 0,
    /** Good telegrams per second over the last 60 s. */
    val perSecond: Float = 0f,
    /** SNR in 200 kHz of the good telegrams: last, lowest, highest. */
    val snrDb: Float? = null,
    val minSnrDb: Float? = null,
    val maxSnrDb: Float? = null,
) {
    /** Share of the synchronised telegrams with a right CRC, percent; null before the first. */
    val crcGoodPercent: Int? get() = if (synced > 0) (100 * good / synced).toInt() else null
}

/** Polls the native Wireless M-Bus recogniser while the function runs. Nothing is stored. */
class WmbusRunner(private val scope: CoroutineScope) {
    private val _stats = MutableStateFlow(WmbusStats())
    val stats: StateFlow<WmbusStats> = _stats
    private var job: Job? = null

    /** Starts polling with fresh counts (the engine mode starts the recogniser anew). */
    fun start() {
        stop()
        _stats.value = WmbusStats()
        job = scope.launch {
            while (isActive) {
                pollRound("WMBUS") { handle(String(Engine.wmbusPoll(), Charsets.ISO_8859_1)) }
                delay(500)
            }
        }
    }

    /** Stops polling; the counts stay on the screen. */
    fun stop() {
        job?.cancel()
        job = null
    }

    /** One state record from jni.cpp wmbusPoll (fields separated by 0x1F). */
    internal fun handle(raw: String) {
        val f = raw.split('\u001f')
        if (f.size < 9) return
        fun l(k: Int) = f[k].toLongOrNull() ?: 0L
        fun x(k: Int) = f[k].toFloatOrNull()?.takeIf { it.isFinite() }
        _stats.value = WmbusStats(
            recognised = f[0] == "1",
            synced = l(1),
            good = l(2),
            modeT = l(3),
            modeC = l(4),
            perSecond = x(5) ?: 0f,
            snrDb = x(6),
            minSnrDb = x(7),
            maxSnrDb = x(8),
        )
    }
}
