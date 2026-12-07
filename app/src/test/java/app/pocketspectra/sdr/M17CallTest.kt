// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.ui.m17Details
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** M17 records of the engine -> call list: start, late entry, repeated streams, packets, text from the air. */
class M17CallTest {
    private fun runner() = DigitalVoiceRunner(CoroutineScope(Dispatchers.Unconfined)).also { it.freq = 433_475_000 }

    @Test fun voiceCallFromLsf() {
        val r = runner()
        r.handle("M|V|N0CALL|@ALL|V|3|0|0|||||", now = 1000)
        r.handle("M|H|N0CALL|@ALL|V|3|0|0|47.37690|8.54170|||Hallo Welt", now = 1600)
        assertTrue(r.calls.value.single().running)
        r.handle("M|E|N0CALL|@ALL|V|3|0|0|47.37690|8.54170|||Hallo Welt", now = 6000)
        val c = r.calls.value.single()
        assertFalse(c.running)
        assertEquals(VoiceMode.M17, c.mode)
        assertEquals("N0CALL", c.source)
        assertEquals("@ALL", c.target)
        assertEquals('V', c.streamType)
        assertEquals(3, c.can)
        assertEquals("47.37690, 8.54170", c.position)
        assertEquals("Hallo Welt", c.text)
        assertEquals(5, c.seconds)
        assertEquals(433_475_000, c.freq)
        assertEquals(listOf("Sprache 3200", "CAN 3"), m17Details(c))
    }

    @Test fun lateEntryFillsIn() {
        val r = runner()
        // joined in the middle: nothing known, then the LSF from the LICH chunks
        r.handle("M|V|||||-1|0|0|||||", now = 1000)
        assertEquals("", r.calls.value.single().source)
        assertEquals(' ', r.calls.value.single().streamType)
        assertEquals(-1, r.calls.value.single().can)
        r.handle("M|H|DL9XYZ/P|#BLN|W|0|0|1|||||", now = 1300)
        val c = r.calls.value.single()
        assertEquals("DL9XYZ/P", c.source)
        assertEquals("#BLN", c.target)
        assertEquals(1000, c.start)
        assertTrue(c.signed)
        assertEquals(listOf("Sprache + Daten 1600", "CAN 0", "signiert"), m17Details(c))
    }

    @Test fun repeatedStreamNamesTheTalker() {
        val r = runner()
        r.handle("M|V|DB0XYZ|M17-M17 C|V|0|0|0|||DL1ABC|M17-M17|", now = 1000)
        val c = r.calls.value.single()
        assertEquals("DL1ABC", c.source)
        assertEquals(listOf("DB0XYZ", "M17-M17"), c.via)
        assertEquals(listOf("Sprache 3200", "CAN 0", "über DB0XYZ", "Reflektor M17-M17"), m17Details(c))
    }

    @Test fun packetEncryptedAndMissedEnd() {
        val r = runner()
        r.handle("M|V|N0CALL|DL9XYZ|P|0|0|0|||||", now = 1000)
        r.handle("M|E|N0CALL|DL9XYZ|P|0|0|0|||||", now = 1000)
        assertEquals('P', r.calls.value.single().streamType)
        r.handle("M|V|N0CALL|@ALL|V|0|1|0|||||", now = 2000)
        assertTrue(r.calls.value.first().encrypted)
        // a new transmission while one runs (its end was not heard): the old one ends
        r.handle("M|V|HB9ABC|@ALL|V|0|0|0|||||", now = 5000)
        assertEquals(1, r.calls.value.count { it.running })
        assertEquals(5000, r.calls.value.first { it.source == "N0CALL" && it.encrypted }.end)
    }

    @Test fun badPositionAndShortRecordsIgnored() {
        val r = runner()
        r.handle("M|V|N0CALL|@ALL|V|0|0|0|95.0|8.5|||", now = 1000)
        assertEquals("", r.calls.value.single().position)
        r.handle("M|H|N0CALL", now = 1100)
        r.handle("M|H|N0CALL|@ALL|X|99|0|0|||||", now = 1200)
        assertEquals(' ', r.calls.value.single().streamType)
        assertEquals(-1, r.calls.value.single().can)
    }

    @Test fun textFromTheAirIsSanitised() {
        assertEquals("Grüße aus Zürich 73", airUtf8("  Grüße\taus\nZürich\u0000 73 ", 52))
        // direction override, zero-width and control characters do not reach the screen
        assertEquals("abc def", airUtf8("abc‮def​", 52))
        assertEquals("abc def", airUtf8("abc\u0007\u0085def", 52))
        assertEquals("12345", airUtf8("1234567890", 5))
        assertEquals("", airUtf8("\u0001\u0002", 52))
        val r = runner()
        r.handle("M|V|N0‮CALL|@ALL|V|0|0|0|||||Test Text", now = 1000)
        assertEquals("N0 CALL", r.calls.value.single().source)
        assertEquals("Test Text", r.calls.value.single().text)
    }

    /** Two M17 calls started within one poll (the second ends the first) get different list keys. */
    @Test fun twoCallsInOnePollHaveDifferentKeys() {
        val r = DigitalVoiceRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle("M|V|N0CALL|@ALL|V|3|0|0|||||", now = 1000)
        r.handle("M|V|N1CALL|@ALL|V|3|0|0|||||", now = 1000)
        r.handle("M|E|N1CALL|@ALL|V|3|0|0|||||", now = 1000)
        val ended = r.calls.value.filter { !it.running }
        assertEquals(2, ended.size)
        val keys = app.pocketspectra.ui.callKeys(ended)
        assertEquals(keys.size, keys.toSet().size)
    }
}

