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
    /** a header comes every second: time for two, plus the settling after tuning */
    const val VERIFY_MS = 2500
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
 * the first channel with frame starts ends the search ([onFound] is told before the scanner
 * hands over).
 */
class SyncActivity(
    private val syncs: () -> Long,
    private val verifyMs: Int,
    private val activeMs: Int,
    private val onFound: () -> Unit = {},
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
                onFound()
                return true
            }
        }
        return false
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
