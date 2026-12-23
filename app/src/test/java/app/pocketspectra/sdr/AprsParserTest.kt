// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** APRS position formats against the examples of the APRS 1.01 specification. */
class AprsParserTest {
    @Test fun uncompressed() {
        val p = AprsParser.parseLine("APRS: DL1ABC-9>APRS,WIDE1-1,WIDE2-1:!4903.50N/07201.75W-Test 123")!!
        assertEquals("DL1ABC-9", p.name)
        assertEquals("WIDE1-1,WIDE2-1", p.path)
        assertEquals(49.0583, p.lat!!, 1e-3)
        assertEquals(-72.0292, p.lon!!, 1e-3)
        assertEquals('/', p.symbolTable)
        assertEquals('-', p.symbol)
        assertEquals("Test 123", p.comment)
    }

    @Test fun withTimestampCourseSpeedAltitude() {
        val p = AprsParser.parseLine("APRS: DB0XYZ>APRS:@092345z4903.50N/07201.75W>088/036/A=001234 mobil")!!
        assertEquals(49.0583, p.lat!!, 1e-3)
        assertEquals('>', p.symbol)
        assertEquals(88, p.course)
        assertEquals(36 * 1.852, p.speedKmh!!, 0.01)
        assertEquals(376, p.altitudeM)  // 1234 ft
        assertEquals("mobil", p.comment)
    }

    @Test fun compressed() {
        // spec example: 49°30' N, 72°45' W, course 88°, speed 36.2 kn
        val p = AprsParser.parseLine("APRS: DL2XY>APRS:!/5L!!<*e7>7P[")!!
        assertEquals(49.5, p.lat!!, 1e-3)
        assertEquals(-72.75, p.lon!!, 1e-3)
        assertEquals('>', p.symbol)
        assertEquals(88, p.course)
        assertEquals(36.2 * 1.852, p.speedKmh!!, 0.2)
    }

    @Test fun objectReport() {
        val p = AprsParser.parseLine("APRS: DL3ABC>APRS:;LEADER   *092345z4903.50N/07201.75W>Treffpunkt")!!
        assertEquals("LEADER", p.name)
        assertTrue(p.isObject)
        assertEquals(49.0583, p.lat!!, 1e-3)
        assertEquals("Treffpunkt", p.comment)
    }

    /** Objects and items their sender has withdrawn ("_" instead of "*" / "!") are marked. */
    @Test fun killedObjectAndItem() {
        assertEquals(false, AprsParser.parseLine("APRS: DL3ABC>APRS:;LEADER   *092345z4903.50N/07201.75W>Treffpunkt")!!.killed)
        val o = AprsParser.parseLine("APRS: DL3ABC>APRS:;LEADER   _092345z4903.50N/07201.75W>Treffpunkt")!!
        assertEquals("LEADER", o.name)
        assertTrue(o.killed)
        assertEquals(false, AprsParser.parseLine("APRS: DL3ABC>APRS:)AID #2!4903.50N/07201.75WA")!!.killed)
        val i = AprsParser.parseLine("APRS: DL3ABC>APRS:)AID #2_4903.50N/07201.75WA")!!
        assertEquals("AID #2", i.name)
        assertTrue(i.killed)
    }

    /** Mic-E built by the rules of the spec: 48°08.25' N, 11°34.50' E, 50 kn, course 123°, car. */
    @Test fun micE() {
        // latitude digits 4 8 0 8 2 5: T = 4, P = 0 (message bits), X = 8 with the North flag
        // (index 3 in P..Z); index 4 '2' = no longitude offset, index 5 '5' = East
        val destN = "T8PX25"
        val lonDeg = 11 + 28
        val lonMin = 34 + 28
        val lonHun = 50 + 28
        val sp = 5 + 28                 // 50 kn -> SP=5, DC tens=0
        val dc = 0 * 10 + 1 + 28        // course hundreds = 1
        val se = 23 + 28
        val info = "`" + lonDeg.toChar() + lonMin.toChar() + lonHun.toChar() + sp.toChar() + dc.toChar() + se.toChar() + ">/" + "Hallo"
        val p = AprsParser.parse("DO1ABC-7", destN, "WIDE1-1", info)!!
        assertEquals(48 + 8.25 / 60, p.lat!!, 1e-4)
        assertEquals(11 + 34.5 / 60, p.lon!!, 1e-4)
        assertEquals(50 * 1.852, p.speedKmh!!, 0.01)
        assertEquals(123, p.course)
        assertEquals('>', p.symbol)
        assertEquals("Hallo", p.comment)
    }

    /** The exact line multimon-ng printed in the host test (tests/run_all.sh aprs). */
    @Test fun micEFromMultimon() {
        val p = AprsParser.parseLine("APRS: DO1ABC-7>T8PX25,WIDE1-1:`'>N!O3>/Hallo")!!
        assertEquals(48 + 8.25 / 60, p.lat!!, 1e-4)
        assertEquals(11 + 34.5 / 60, p.lon!!, 1e-4)
        assertEquals(55 * 1.852, p.speedKmh!!, 0.01)
        assertEquals(123, p.course)
        assertEquals("Hallo", p.comment)
    }

    @Test fun statusAndGarbage() {
        assertEquals("Bin QRV", AprsParser.parseLine("APRS: DL1ABC>APRS:>Bin QRV")!!.comment)
        assertNull(AprsParser.parseLine("APRS: kaputt"))
        assertNull(AprsParser.lineOrNull("AFSK1200: fm X"))
    }

    // Review 1.8.2 C7: damaged or crafted packets must not put a station at NaN or out of range
    @Test fun outOfRangePositionsAreDropped() {
        val tooFar = AprsParser.parseLine("APRS: X1>APRS:!9959.99N/07201.75W-zu weit")!!
        assertNull(tooFar.lat); assertNull(tooFar.lon)
        val nan = AprsParser.parseLine("APRS: X2>APRS:!49NaN.0N/07201.75W-nan")
        assertTrue(nan == null || (nan.lat == null && nan.lon == null))
        val lonTooFar = AprsParser.parseLine("APRS: X3>APRS:!4903.50N/19901.75W-lon")!!
        assertNull(lonTooFar.lat); assertNull(lonTooFar.lon)
    }

    @Test fun plausibleKeepsGoodAndDropsBadValues() {
        val p = AprsPacket("A", "A", "", 48.0, 9.0, '/', '>', "", speedKmh = Double.POSITIVE_INFINITY, course = 999, altitudeM = 1_000_000)
        val q = AprsParser.plausible(p)
        assertEquals(48.0, q.lat!!, 0.0)
        assertNull(q.speedKmh); assertNull(q.course); assertNull(q.altitudeM)
        assertNull(AprsParser.plausible(p.copy(lat = Double.NaN)).lon)
    }

    /** A Peet Bros weather frame ("!!") and other text after "!" are no compressed positions. */
    @Test fun weatherFrameIsNoPosition() {
        val p = AprsParser.parseLine("APRS: DL3WX>APRS:!!006B0058027D00F203E8----0000005800000000")
        assertEquals(null, p?.lat)
        assertEquals(null, AprsParser.parseLine("APRS: DL3WX>APRS:=Hallo Welt, kein Ort hier")?.lat)
    }

    /** Names and comments from the air lose control and direction characters. */
    @Test fun nameAndCommentAreCleaned() {
        val p = AprsParser.parseLine("APRS: DL1ABC-9>APRS:!4903.50N/07201.75W-Test\u202E evil\u0007 end")!!
        assertEquals("Test evil end", p.comment)
        val o = AprsParser.parseLine("APRS: DL1ABC>APRS:;OBJ\u200Bx   *092345z4903.50N/07201.75W-x")!!
        assertEquals(false, o.name.contains('\u200B'))
    }
}

