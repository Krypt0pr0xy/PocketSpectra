// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.sdr.AutoSquelch.Verdict
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** Scanner's automatic squelch: threshold from the noise, false alarms, carrier learning. */
class AutoSquelchTest {
    @Test
    fun thresholdFollowsTheNoiseWithinLimits() {
        val s = AutoSquelch(true, 10f)
        assertEquals(4f, s.threshold(0f, 0f, 0), 0.01f)           // calm noise: lower limit
        assertEquals(7f, s.threshold(0f, 2f, 0), 0.01f)           // 3 + 2 * spread
        assertEquals(12f, s.threshold(0f, 20f, 0), 0.01f)         // upper limit
        assertEquals(9.5f, s.threshold(2.5f, 2f, 0), 0.01f)       // above the level of empty channels
    }

    @Test
    fun manualThresholdIsFixedButCarriersAreLearnt() {
        val s = AutoSquelch(false, 15f)
        assertEquals(15f, s.threshold(0f, 5f, 0), 0.01f)
        s.onFalseAlarm(0)
        assertEquals(15f, s.threshold(0f, 5f, 0), 0.01f)
        assertEquals(1, s.falseAlarms)
        // an unmodulated carrier (the stick's own clock harmonic) is locked out with a manual threshold too
        assertEquals(Verdict.SKIP_CARRIER, s.onListenEnd(1, 10_000, false))
        assertEquals(Verdict.LOCK_CARRIER, s.onListenEnd(1, 10_000, false))
    }

    @Test
    fun falseAlarmsRaiseTheThresholdAndItDecays() {
        val s = AutoSquelch(true, 10f)
        val base = s.threshold(0f, 2f, 0)
        repeat(3) { s.onFalseAlarm(1_000) }
        assertEquals(base + 3f, s.threshold(0f, 2f, 1_000), 0.01f)
        repeat(20) { s.onFalseAlarm(2_000) }
        assertEquals("at most +6 dB", base + 6f, s.threshold(0f, 2f, 2_000), 0.01f)
        // 0.5 dB per 10 s without false alarms
        var t = 2_000L
        repeat(12) { t += 10_000; s.threshold(0f, 2f, t) }
        assertEquals(base, s.threshold(0f, 2f, t), 0.01f)
    }

    @Test
    fun carrierIsSkippedFirstThenLocked() {
        val s = AutoSquelch(true, 10f)
        val f = 145_500_000L
        assertEquals(Verdict.SKIP_CARRIER, s.onListenEnd(f, 4_500, false))
        assertEquals(Verdict.LOCK_CARRIER, s.onListenEnd(f, 4_500, false))
    }

    @Test
    fun speechClearsTheCarrierSuspicion() {
        val s = AutoSquelch(true, 10f)
        val f = 145_500_000L
        assertEquals(Verdict.SKIP_CARRIER, s.onListenEnd(f, 5_000, false))
        assertEquals(Verdict.NORMAL, s.onListenEnd(f, 5_000, true))   // a call on the channel
        assertEquals(Verdict.SKIP_CARRIER, s.onListenEnd(f, 5_000, false))  // counting starts again
    }

    @Test
    fun shortUnmodulatedPausesAreNoCarrier() {
        val s = AutoSquelch(true, 10f)
        repeat(5) { assertEquals(Verdict.NORMAL, s.onListenEnd(1L, 2_000, false)) }
    }

    @Test
    fun releasedCarrierIsLearntAgain() {
        val s = AutoSquelch(true, 10f)
        s.onListenEnd(7L, 5_000, false)
        assertEquals(Verdict.LOCK_CARRIER, s.onListenEnd(7L, 5_000, false))
        s.forget(7L)
        assertTrue(s.onListenEnd(7L, 5_000, false) == Verdict.SKIP_CARRIER)
    }
}
