// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import app.pocketspectra.sdr.AcarsParser
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Field layout after SOH: mode, address (7), ack, label (2), block id, STX, text. */
class AcarsParserTest {
    private fun bytes(s: String) = s.toByteArray(Charsets.ISO_8859_1)

    @Test fun downlinkWithFlight() {
        val m = AcarsParser.parse(bytes("2.D-AICI\u0015H11\u0002M01ACFG5XU#CFBTEST SIGNAL"), 131_525_000, -30, false, 0)!!
        assertEquals('2', m.mode)
        assertEquals("D-AICI", m.registration)
        assertNull(m.ack)
        assertEquals("H1", m.label)
        assertEquals('1', m.blockId)
        assertTrue(m.downlink)
        assertEquals("M01A", m.msgNo)
        assertEquals("CFG5XU", m.flight)
        assertEquals("#CFBTEST SIGNAL", m.text)
    }

    @Test fun linkTestWithoutText() {
        val b = bytes("2.HB-JVC\u0015_\u007f3")
        val m = AcarsParser.parse(b, 131_725_000, -40, false, 0)!!
        assertEquals("HB-JVC", m.registration)
        assertEquals("_d", m.label)
        assertEquals("", m.text)
        assertEquals("Leermeldung (Verbindung halten)", AcarsParser.labelName(m.label))
    }

    @Test fun uplinkHasNoFlightField() {
        val m = AcarsParser.parse(bytes("2.D-ABYT" + "A" + "C1" + "B" + "\u0002" + "PLEASE CALL OPS\r\nTHANKS"), 131_525_000, -30, false, 0)!!
        assertEquals('A', m.ack)
        assertEquals(false, m.downlink)
        assertNull(m.flight)
        assertEquals("PLEASE CALL OPS\nTHANKS", m.text)
    }
}
