// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Engine events -> call log (header IDs carried into the call, end time, dPMR IDs). */
class DigitalVoiceRunnerTest {
    @Test fun dmrCallWithHeader() {
        val r = DigitalVoiceRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle("D|H|1|5|2621234|262|1", now = 1000)
        r.handle("D|V|1|0|0|0|1", now = 1100)
        assertTrue(r.calls.value.single().running)
        assertEquals("262", r.calls.value[0].target)
        assertEquals("2621234", r.calls.value[0].source)
        assertEquals(5, r.calls.value[0].colorCode)
        r.handle("D|E|1|5|2621234|262|1", now = 4100)
        val c = r.calls.value.single()
        assertFalse(c.running)
        assertEquals(3, c.seconds)
    }

    @Test fun dmrSlotsSeparate() {
        val r = DigitalVoiceRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle("D|V|1|0|0|0|1", now = 1000)
        r.handle("D|V|2|0|0|0|1", now = 1000)
        assertEquals(2, r.calls.value.count { it.running })
        r.handle("D|E|2|0|0|0|1", now = 2000)
        assertEquals(1, r.calls.value.count { it.running && it.slot == 1 })
    }

    @Test fun dpmrIdsLater() {
        val r = DigitalVoiceRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle("P|V|||", now = 1000)
        r.handle("P|I|1234567|", now = 1200)
        r.handle("P|E|1234567|7654321", now = 3000)
        val c = r.calls.value.single()
        assertEquals("1234567", c.target)
        assertEquals("7654321", c.source)
        assertEquals(VoiceMode.DPMR, c.mode)
    }
}
