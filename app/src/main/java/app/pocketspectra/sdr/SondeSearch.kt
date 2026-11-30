// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod
import kotlin.math.abs
import kotlinx.coroutines.delay

/**
 * Frequency search for radiosondes: the user does not have to know the frequency. The band is
 * small (400-406 MHz, sondes sit on a 10 kHz raster), a sonde sends one frame per second and each
 * frame starts with a fixed header, so the [Scanner] looks at every carrier above the noise and
 * the decoders say whether frame headers arrive there.
 */
object SondeSearch {
    const val FROM = 400_000_000L
    const val TO = 406_000_000L
    const val RASTER = 10_000
    /** channel filter of the sonde receiver (NFM) */
    const val BANDWIDTH = 15_000
    /**
     * A header comes every second, and the first one may pass while the fine tuning still pulls a
     * signal beside the raster into the filter (recordings of real sondes tuned up to 8 kHz off:
     * first header after at most 2.5 s).
     */
    const val VERIFY_MS = 3500
    /** after the first header: time for the fine tuning to settle before the offset is read */
    const val SETTLE_MS = 300L

    /** The raster frequency a signal at [hz] is named by (sondes are set in 10 kHz steps). */
    fun raster(hz: Long): Long = Math.round(hz.toDouble() / RASTER) * RASTER
    /** one lost header does not end "active" */
    const val ACTIVE_MS = 3000

    /**
     * All channels of the band. Channels at and next to [found] are left out ("search on" for a
     * second sonde): the neighbours of a strong sonde are above the threshold too.
     */
    fun channels(found: Collection<Long> = emptyList()): List<ScanChannel> =
        generateSequence(FROM) { it + RASTER }.takeWhile { it <= TO }
            .filter { f -> found.none { abs(it - f) <= BANDWIDTH } }
            .map { ScanChannel(it, Demod.NFM, BANDWIDTH) }.toList()
}

/**
 * Scanner activity check by a counter of frame starts ([syncs], only ever grows): a channel is
 * the wanted kind when the counter moves within [verifyMs] after tuning, and stays active while
 * it moves at least every [activeMs]. Carriers without frame starts are listed as not decoded;
 * the first channel with frame starts ends the search. The signal may sit beside the channel
 * (sonde or stick off frequency): [afcHz] says how far the fine tuning moved the receiver, the
 * hit is listed under the raster frequency next to the real one with the rest as its offset, and
 * [onFound] is told that raster frequency before the scanner hands over.
 */
class SyncActivity(
    private val syncs: () -> Long,
    private val verifyMs: Int,
    private val activeMs: Int,
    private val afcHz: () -> Float = { 0f },
    private val onFound: (Long) -> Unit = {},
    private val clock: () -> Long = System::currentTimeMillis,
    private val wait: suspend (Long) -> Unit = { delay(it) },
) : Scanner.Activity {
    private var lastCount = 0L
    private var lastSeen = 0L

    override val recordUnverified get() = true
    override val stopOnHit get() = true

    override suspend fun verify(): Boolean {
        val start = syncs()
        repeat(verifyMs / STEP_MS) {
            wait(STEP_MS.toLong())
            val c = syncs()
            if (c > start) {
                lastCount = c
                lastSeen = clock()
                wait(SondeSearch.SETTLE_MS)
                return true
            }
        }
        return false
    }

    override fun hit(ch: ScanChannel): Pair<ScanChannel, Int> {
        val real = ch.freq + Math.round(afcHz())
        val name = SondeSearch.raster(real)
        onFound(name)
        return ch.copy(freq = name) to (real - name).toInt()
    }

    override fun active(): Boolean {
        val c = syncs()
        val now = clock()
        if (c != lastCount) {
            lastCount = c
            lastSeen = now
        }
        return now - lastSeen < activeMs
    }

    private companion object {
        const val STEP_MS = 20
    }
}
