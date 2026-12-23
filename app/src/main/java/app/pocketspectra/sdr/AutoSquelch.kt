// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlin.math.max
import kotlin.math.min

/**
 * Decisions of the scanner's automatic squelch (pure logic, tested in AutoSquelchTest):
 *  - threshold: how far a channel must be above the noise floor to be looked at. It follows the
 *    spread of the noise in the spectrum and rises a little after false alarms (channels the
 *    signal detector rejected as noise), and slowly falls back while there are none.
 *  - carriers: a channel that stays strong without any modulation (stick spur, power supply,
 *    idle repeater) is skipped; on its second such visit it is locked out as "Störträger". This
 *    is learnt with a manual threshold too (the detector judges modulation either way).
 * With [auto] = false the fixed [manualDb] is used and the threshold learns nothing.
 * Any thread: the scan asks and learns on its own thread, the user releases carriers on the main one.
 */
class AutoSquelch(val auto: Boolean, private val manualDb: Float) {
    private var penalty = 0f
    private var lastAdjust = 0L
    private val carrierVisits = HashMap<Long, Int>()
    @get:Synchronized var falseAlarms = 0
        private set

    /**
     * Threshold in dB above the noise floor. [levelDb] and [spreadDb] describe empty channels:
     * the median channel level and median minus 10 % quantile, measured over channel-wide groups.
     */
    @Synchronized fun threshold(levelDb: Float, spreadDb: Float, now: Long): Float {
        if (!auto) return manualDb
        // without false alarms the penalty decays by 0.5 dB every 10 s
        if (penalty > 0 && now - lastAdjust >= DECAY_MS) {
            penalty = max(0f, penalty - 0.5f)
            lastAdjust = now
        }
        return levelDb + (BASE_DB + SPREAD_K * spreadDb).coerceIn(MIN_DB, MAX_DB) + penalty
    }

    /** Power said "busy", the detector said "noise". */
    @Synchronized fun onFalseAlarm(now: Long) {
        falseAlarms++
        if (!auto) return
        penalty = min(MAX_PENALTY, penalty + 1f)
        lastAdjust = now
    }

    /** How a listen ended, for the carrier learning. */
    enum class Verdict { NORMAL, SKIP_CARRIER, LOCK_CARRIER }

    /**
     * End of a listen on [freq]: [unmodulatedMs] = how long it was strong and unmodulated in a row,
     * [modulated] = whether modulation was seen at all.
     */
    @Synchronized fun onListenEnd(freq: Long, unmodulatedMs: Long, modulated: Boolean): Verdict {
        if (modulated) {
            carrierVisits.remove(freq)
            return Verdict.NORMAL
        }
        if (unmodulatedMs < CARRIER_MS) return Verdict.NORMAL
        val n = (carrierVisits[freq] ?: 0) + 1
        carrierVisits[freq] = n
        return if (n >= CARRIER_VISITS) Verdict.LOCK_CARRIER else Verdict.SKIP_CARRIER
    }

    /** The user released a locked carrier: learn it from scratch. */
    @Synchronized fun forget(freq: Long) { carrierVisits.remove(freq) }

    companion object {
        const val BASE_DB = 3f
        const val SPREAD_K = 2f
        const val MIN_DB = 4f
        const val MAX_DB = 12f
        const val MAX_PENALTY = 6f
        const val DECAY_MS = 10_000L
        /** strong and unmodulated this long in one listen = looks like a carrier */
        const val CARRIER_MS = 4_000L
        const val CARRIER_VISITS = 2
    }
}
