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

    @Test fun dmrLateEntryAndEncrypted() {
        val r = DigitalVoiceRunner(CoroutineScope(Dispatchers.Unconfined))
        // joined after the header: voice first, then the colour code, then the IDs of the embedded LC
        r.handle("D|V|1|-1|0|0|1|0", now = 1000)
        assertEquals("", r.calls.value.single().source)
        r.handle("D|H|1|5|0|0|1|0", now = 1060)
        assertEquals(5, r.calls.value.single().colorCode)
        assertFalse(r.calls.value.single().encrypted)
        r.handle("D|H|1|5|2621234|262|1|1", now = 1240)
        val c = r.calls.value.single()
        assertEquals("262", c.target)
        assertEquals("2621234", c.source)
        assertTrue(c.encrypted)
        r.handle("D|E|1|0|0|0|1|0", now = 3000)
        assertTrue(r.calls.value.single().encrypted)
        // a header that says encrypted before the voice starts
        r.handle("D|H|2|5|2635678|9|1|1", now = 4000)
        r.handle("D|V|2|0|0|0|1|0", now = 4100)
        assertTrue(r.calls.value.first { it.running }.encrypted)
    }

    @Test fun dmrAliasAndPosition() {
        val r = DigitalVoiceRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle("D|H|1|5|2621234|262|1|0|||", now = 1000)
        r.handle("D|V|1|0|0|0|1|0|||", now = 1100)
        assertEquals("", r.calls.value.single().alias)
        r.handle("D|H|1|5|2621234|262|1|0|||DL1ABC Erika", now = 1900)
        r.handle("D|H|1|5|2621234|262|1|0|52.52000|13.40500|DL1ABC Erika", now = 2300)
        r.handle("D|E|1|5|2621234|262|1|0|||", now = 3000)
        val c = r.calls.value.single()
        assertEquals("DL1ABC Erika", c.alias)
        assertEquals("52.52000, 13.40500", c.position)
        assertEquals("2621234", c.source)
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
