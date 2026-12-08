// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.timecode

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.time.Instant
import java.time.LocalDate

/** Second marks of a minute that describes the given time (test-side encoder). */
internal fun dcf77Bits(
    y: Int, mo: Int, d: Int, h: Int, mi: Int, cest: Boolean = false,
    a1: Boolean = false, a2: Boolean = false, call: Boolean = false, weekday: Int? = null, leap: Boolean = false,
): ByteArray {
    val b = ByteArray(if (leap) 60 else 59)
    fun put(from: Int, digit: Int, n: Int) { for (i in 0 until n) b[from + i] = ((digit shr i) and 1).toByte() }
    fun parity(from: Int, to: Int) { b[to] = ((from until to).sumOf { b[it].toInt() } and 1).toByte() }
    b[15] = if (call) 1 else 0
    b[16] = if (a1) 1 else 0
    b[17] = if (cest) 1 else 0
    b[18] = if (cest) 0 else 1
    b[19] = if (a2) 1 else 0
    b[20] = 1
    put(21, mi % 10, 4); put(25, mi / 10, 3); parity(21, 28)
    put(29, h % 10, 4); put(33, h / 10, 2); parity(29, 35)
    put(36, d % 10, 4); put(40, d / 10, 2)
    put(42, weekday ?: LocalDate.of(y, mo, d).dayOfWeek.value, 3)
    put(45, mo % 10, 4); put(49, mo / 10, 1)
    put(50, y % 10, 4); put(54, y / 10 % 10, 4); parity(36, 58)
    return b
}

/**
 * DCF77 time code: the published example, every check of a minute, the "following minute" rule,
 * time zones, leap second, and when a minute counts as confirmed.
 */
class Dcf77CodeTest {
    /**
     * Two minutes as printed in the README of github.com/nmrr/dcf77-decoder (MIT), decoded there as
     * 2022/01/01 (Saturday) 20:38 and 20:39 UTC+1; a source independent of PTB's text.
     */
    private val published2038 = "00101111100000000010100011101000001110000001110000010001000".map { (it - '0').toByte() }.toByteArray()
    private val published2039 = "00111110001111100010110011100000001110000001110000010001000".map { (it - '0').toByte() }.toByteArray()

    private fun decode(b: ByteArray) = Dcf77Code.decode(b, b.size)

    @Test fun publishedExample() {
        assertEquals("2022-01-01 20:38 CET wd6", decode(published2038).toString())
        assertEquals("2022-01-01 20:39 CET wd6", decode(published2039).toString())
        // the test-side encoder agrees with the published bits from 15 on (1-14 are third-party data)
        assertTrue(dcf77Bits(2022, 1, 1, 20, 38).copyOfRange(15, 59).contentEquals(published2038.copyOfRange(15, 59)))
    }

    @Test fun describesTheFollowingMinuteInUtc() {
        // the code received during 20:37 CET names 20:38 CET, which begins at 19:38 UTC
        assertEquals(Instant.parse("2022-01-01T19:38:00Z").toEpochMilli(), decode(published2038)!!.utcMillis())
        val summer = decode(dcf77Bits(2026, 7, 31, 23, 59, cest = true))!!
        assertTrue(summer.cest)
        assertEquals(Instant.parse("2026-07-31T21:59:00Z").toEpochMilli(), summer.utcMillis())
    }

    @Test fun everyProtectedBitIsChecked() {
        for (i in 0 until 59) {
            val b = published2038.copyOf()
            b[i] = (1 - b[i]).toByte()
            val m = decode(b)
            when (i) {
                in 1..14 -> assertEquals("bit $i", "2022-01-01 20:38 CET wd6", m.toString())  // not looked at
                15 -> assertTrue(m!!.callBit)
                16 -> assertTrue(m!!.announceZone)
                19 -> assertTrue(m!!.announceLeap)
                else -> assertNull("bit $i", m)  // start bit, zone pair, start of time, parities
            }
        }
    }

    @Test fun unclearSecondsFromBit15OnReject() {
        for (i in 0 until 59) {
            val b = published2038.copyOf()
            b[i] = Dcf77Code.UNCLEAR
            if (i in 1..14) assertNotNull("bit $i", decode(b)) else assertNull("bit $i", decode(b))
        }
        val b = published2038.copyOf()
        b[30] = Dcf77Code.MARK
        assertNull(decode(b))
    }

    @Test fun calendarChecks() {
        assertEquals("2028-02-29 12:00 CET wd2", decode(dcf77Bits(2028, 2, 29, 12, 0)).toString())
        assertNull(decode(dcf77Bits(2027, 3, 1, 12, 0).also { it.fill(0.toByte(), 36, 59) }))  // empty date
        val feb29in2027 = dcf77Bits(2028, 2, 29, 12, 0).also { b -> for (i in 50..57) b[i] = 0; b[50] = 1; b[51] = 1; b[52] = 1; b[54] = 0; b[55] = 1 }
        feb29in2027[58] = ((36 until 58).sumOf { feb29in2027[it].toInt() } and 1).toByte()
        assertNull(decode(feb29in2027))  // 2027 has no 29 February
        assertNull(decode(dcf77Bits(2026, 4, 30, 12, 0, weekday = 5)))  // 30 April 2026 is a Thursday
        assertEquals("2026-12-31 23:59 CET wd4", decode(dcf77Bits(2026, 12, 31, 23, 59)).toString())
        assertEquals("2027-01-01 00:00 CET wd5", decode(dcf77Bits(2027, 1, 1, 0, 0)).toString())
    }

    @Test fun bcdDigitsOutOfRange() {
        val b = dcf77Bits(2026, 1, 15, 12, 30)
        // minute units 10 (1010) instead of 0, parity kept even
        b[22] = 1; b[24] = 1
        assertNull(decode(b))
    }

    @Test fun leapSecondMinute() {
        val leap = dcf77Bits(2017, 1, 1, 1, 0, a2 = true, leap = true)  // 60 marks, mark 59 sent as 0
        val m = decode(leap)!!
        assertTrue(m.leapSecond && m.announceLeap)
        assertNull(decode(dcf77Bits(2017, 1, 1, 1, 0, leap = true)))  // not announced
        assertNull(decode(dcf77Bits(2017, 1, 1, 1, 1, a2 = true, leap = true)))  // not at the end of an hour
        assertNull(decode(leap.copyOf().also { it[59] = 1 }))
    }

    @Test fun confirmationRule() {
        val c = Dcf77Code.Chain()
        val m38 = decode(published2038)!!
        val m39 = decode(published2039)!!
        assertFalse(c.add(m38, 60, 59))           // first minute: nothing to compare with
        assertTrue(c.add(m39, 120, 59))           // next marker 60 s later, one minute on
        assertFalse(c.add(m39, 180, 59))          // same time again
        val c2 = Dcf77Code.Chain()
        c2.add(m38, 60, 59)
        assertFalse(c2.add(m39, 180, 59))         // a minute was missed in between
        val c3 = Dcf77Code.Chain()
        c3.add(m38, 60, 59)
        c3.fail()                                 // the minute in between did not decode
        assertFalse(c3.add(m39, 120, 59))
        // CET -> CEST: 01:59 CET is followed by 03:00 CEST
        val c4 = Dcf77Code.Chain()
        c4.add(decode(dcf77Bits(2026, 3, 29, 1, 59, a1 = true))!!, 60, 59)
        assertTrue(c4.add(decode(dcf77Bits(2026, 3, 29, 3, 0, cest = true, a1 = true))!!, 120, 59))
        // CEST -> CET: 02:59 CEST is followed by 02:00 CET
        val c5 = Dcf77Code.Chain()
        c5.add(decode(dcf77Bits(2026, 10, 25, 2, 59, cest = true, a1 = true))!!, 60, 59)
        assertTrue(c5.add(decode(dcf77Bits(2026, 10, 25, 2, 0, a1 = true))!!, 120, 59))
        // the minute with a leap second has 61 seconds between the markers
        val c6 = Dcf77Code.Chain()
        c6.add(decode(dcf77Bits(2017, 1, 1, 0, 59, a2 = true))!!, 60, 59)
        assertTrue(c6.add(decode(dcf77Bits(2017, 1, 1, 1, 0, a2 = true, leap = true))!!, 121, 60))
    }

    /** A confirmed time that is running is not replaced by a pair of minutes with the same two bit errors. */
    @Test fun runningTimeIsReplacedOnlyAfterThreeMinutes() {
        fun min(h: Int, mi: Int, cest: Boolean = false) = Dcf77Code.decode(dcf77Bits(2026, 12, 7, h, mi, cest), 59)!!
        val running = min(14, 20)
        // ten minutes later the clock says 14:30; two minutes with the minute tens flipped say 14:20
        assertTrue(Dcf77Code.accept(running, 1_000, min(14, 30), 1_000 + 600, 2))
        assertFalse(Dcf77Code.accept(running, 1_000, min(14, 20), 1_000 + 600, 2))
        // Z1/Z2 swapped: one hour off
        assertFalse(Dcf77Code.accept(running, 1_000, min(14, 30, cest = true), 1_000 + 600, 2))
        // the real change to summer time keeps the same UTC and is taken
        assertTrue(Dcf77Code.accept(running, 1_000, min(15, 30, cest = true), 1_000 + 600, 2))
        // three minutes in a row that agree with each other win (the clock really jumped)
        assertTrue(Dcf77Code.accept(running, 1_000, min(14, 20), 1_000 + 600, Dcf77Code.REPLACE_RUN))
        // nothing running yet: the first confirmation is taken
        assertTrue(Dcf77Code.accept(null, -1, min(14, 20), 1_000, 2))
    }

    @Test fun chainCountsMinutesInARow() {
        val c = Dcf77Code.Chain()
        fun min(mi: Int) = Dcf77Code.decode(dcf77Bits(2026, 12, 7, 14, mi), 59)!!
        assertEquals(0, c.run())
        c.add(min(1), 60, 59); assertEquals(1, c.run())
        c.add(min(2), 120, 59); assertEquals(2, c.run())
        c.add(min(3), 180, 59); assertEquals(3, c.run())
        c.fail(); assertEquals(0, c.run())
    }
}
