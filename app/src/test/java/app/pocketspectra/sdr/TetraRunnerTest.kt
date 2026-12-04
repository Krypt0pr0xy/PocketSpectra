// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Engine record (as built by jni.cpp tetraPoll) -> cell, statistics and the list of seen cells. */
class TetraRunnerTest {
    private fun record(valid: Int, mcc: Int, mnc: Int, cc: Int, sysinfo: Int, bs: Int, la: Int = 4711) =
        listOf(valid, mcc, mnc, cc, 3, 0, 2, 2, 1, 1, 18, 42, sysinfo, 392_512_500L, la, bs, 2, 5, 0, 4660, 7, 120, 3, 2000, 1, "-412", "0.93", "BTTT")
            .joinToString("\u001f")

    @Test fun parsesCellAndStats() {
        val r = TetraRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, 262, 1001, 17, 1, 0xEE2), 1000)
        val c = r.cell.value
        assertTrue(c.valid && c.sysinfo)
        assertEquals(262, c.mcc); assertEquals(1001, c.mnc); assertEquals(17, c.colour); assertEquals(4711, c.la)
        assertEquals(392_512_500L, c.dlHz)
        assertTrue(c.encrypted)                       // bit 1 of 0xEE2
        assertTrue(c.service(TetraService.REGISTRATION.bit) && c.service(TetraService.VOICE.bit) && c.service(TetraService.SYSTEM_WIDE.bit))
        assertFalse(c.service(TetraService.PACKET_DATA.bit))
        assertFalse(c.service(TetraService.ADVANCED_LINK.bit))
        assertEquals(-115, c.rxlevMinDbm)             // code 2: -125 + 2 x 5
        assertEquals(35, c.txMaxDbm)                  // code 5: 35 dBm
        val st = r.stats.value
        assertEquals(7L, st.syncs); assertEquals(120L, st.sysinfos); assertEquals(3L, st.crcErrors)
        assertEquals(-412, st.freqErrHz); assertEquals("BTTT", st.slots)
        assertTrue(st.locked)
    }

    @Test fun keepsOneEntryPerCellAndFrequency() {
        val r = TetraRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, 262, 1001, 17, 0, 0), 1000)           // SYNC only: not listed yet
        assertTrue(r.seen.value.isEmpty())
        r.handle(record(1, 262, 1001, 17, 1, 0x002), 2000)
        r.handle(record(1, 262, 1001, 17, 1, 0x002, la = 4712), 5000)
        assertEquals(1, r.seen.value.size)
        assertEquals(5000L, r.seen.value[0].last)
        assertEquals(4712, r.seen.value[0].la)
        r.handle(record(1, 232, 5, 42, 1, 0), 6000)                // another network: new entry first
        assertEquals(2, r.seen.value.size)
        assertEquals(232, r.seen.value[0].mcc)
        assertFalse(r.seen.value[0].encrypted)
        r.clear()
        assertTrue(r.seen.value.isEmpty())
    }

    @Test fun ignoresShortRecords() {
        val r = TetraRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle("1\u001f262", 1000)
        assertFalse(r.cell.value.valid)
        assertNull(TetraCell(txMax = 0).txMaxDbm)
    }
}
