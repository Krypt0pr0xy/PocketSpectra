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

    /** Hour 24 and minute 60 are "not available": the day is shown without a time, not "24:60". */
    @Test fun etaWithoutTime() {
        val bytes = armour("55?MbV02;H;s<HtKR20EHE:0@T4@Dn2222222216L961O5Gf0NSQEp6ClRp888888888880", 2)
        fun put(start: Int, len: Int, v: Int) {
            for (i in 0 until len) {
                val bit = (v shr (len - 1 - i)) and 1
                val at = start + i
                bytes[at / 8] = ((bytes[at / 8].toInt() and (1 shl (7 - at % 8)).inv()) or (bit shl (7 - at % 8))).toByte()
            }
        }
        put(283, 5, 24); put(288, 6, 60)
        assertEquals("15.05.", AisParser.parse(bytes)!!.eta)
        put(274, 4, 0)  // no month: no ETA at all
        assertEquals(null, AisParser.parse(bytes)!!.eta)
    }

    /** Type 9, search-and-rescue aircraft (the example of the gpsd AIVDM documentation): speed in whole knots. */
    @Test fun type9() {
        val m = AisParser.parse(armour("91b55wi;hbOS@OdQAC062Ch2089h", 0))!!
        assertEquals(9, m.type)
        assertEquals(111232511, m.mmsi)
        assertEquals(42.0, m.sogKn!!, 1e-9)
        assertEquals(-6.27884, m.lon!!, 1e-5)
        assertEquals(58.144, m.lat!!, 1e-5)
        assertEquals(154.5, m.cogDeg!!, 1e-9)
    }

    /** The flag from the MMSI: 338 and 366-369 are the USA, the numbers between belong to others. */
    @Test fun flagOfTheAmericas() {
        assertEquals("USA", AisParser.country(338087471))
        assertEquals("USA", AisParser.country(366123456))
        assertEquals("USA", AisParser.country(369123456))
        assertEquals("Panama", AisParser.country(351759000))
        assertEquals("Mexico is not the USA", null, AisParser.country(345123456))
        assertEquals("Jamaica is not the USA", null, AisParser.country(339123456))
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
