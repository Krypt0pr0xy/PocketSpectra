// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import app.pocketspectra.sdr.AisParser
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Test

/** AIS payloads from the gpsd AIVDM documentation with their published field values. */
class AisParserTest {
    private fun armour(p: String, fill: Int): ByteArray {
        val bits = ArrayList<Int>()
        for (ch in p) {
            var v = ch.code - 48
            if (v > 40) v -= 8
            for (i in 5 downTo 0) bits.add((v shr i) and 1)
        }
        repeat(fill) { bits.removeAt(bits.size - 1) }
        val out = ByteArray((bits.size + 7) / 8)
        bits.forEachIndexed { i, b -> out[i / 8] = (out[i / 8].toInt() or (b shl (7 - i % 8))).toByte() }
        return out
    }

    @Test fun type1() {
        val m = AisParser.parse(armour("177KQJ5000G?tO`K>RA1wUbN0TKH", 0))!!
        assertEquals(1, m.type)
        assertEquals(477553000, m.mmsi)
        assertEquals(5, m.status)
        assertEquals(0.0, m.sogKn!!, 1e-9)
        assertEquals(-122.345832, m.lon!!, 1e-5)
        assertEquals(47.582833, m.lat!!, 1e-5)
        assertEquals(51.0, m.cogDeg!!, 1e-9)
        assertEquals(181, m.headingDeg)
        assertEquals("Hongkong", AisParser.country(m.mmsi))
    }

    @Test fun type5() {
        val m = AisParser.parse(armour("55?MbV02;H;s<HtKR20EHE:0@T4@Dn2222222216L961O5Gf0NSQEp6ClRp888888888880", 2))!!
        assertEquals(5, m.type)
        assertEquals(351759000, m.mmsi)
        assertEquals(9134270, m.imo)
        assertEquals("3FOF8", m.callsign)
        assertEquals("EVER DIADEM", m.name)
        assertEquals(70, m.shipType)
        assertEquals(295, m.lengthM)  // to_bow 225 + to_stern 70
        assertEquals(32, m.widthM)
        assertEquals(12.2, m.draughtM!!, 1e-9)
        assertEquals("NEW YORK", m.destination)
        assertEquals("15.05. 14:00", m.eta)
        assertEquals("Frachtschiff", AisParser.shipTypeName(m.shipType))
    }

    @Test fun type18() {
        val m = AisParser.parse(armour("B52K>;h00Fc>jpUlNV@ikwpUoP06", 0))!!
        assertEquals(18, m.type)
        assertEquals(338087471, m.mmsi)
        assertEquals(0.1, m.sogKn!!, 1e-9)
        assertEquals(-74.072132, m.lon!!, 1e-5)
        assertEquals(40.684540, m.lat!!, 1e-5)
        assertEquals(79.6, m.cogDeg!!, 1e-9)
        assertNotNull(m)
    }
}
