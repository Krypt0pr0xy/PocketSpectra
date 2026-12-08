// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Engine record (as built by jni.cpp tetrapolPoll) -> cell, statistics and the list of seen cells. */
class TetrapolRunnerTest {
    private fun record(valid: Int, country: Int, network: Int, rsw: Int, bs: Int, mode: Int = 0, laMode: Int = 2, locId: Int = 21) =
        listOf(
            valid, mode, 0, 1, 0, country, network, 1, laMode, locId, 7, 0, rsw, bs, 0x7A3, 0, 0, 6, 3, 200, 2, 1, 1234, 0, 1, 0, -1, -1, 67,
            1500L, 1498L, 6L, 1L, 9L, 30L, 60L, 1380L, 0L, 24L, 1, 1, "-180",
        ).joinToString("\u001f")

    @Test fun parsesCellAndStats() {
        val r = TetrapolRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, 18, 3, 5, 33), 1000)
        val c = r.cell.value
        assertTrue(c.valid && !c.isolated && c.homeOnly && c.simulcast)
        assertEquals(18, c.countryCode); assertEquals(3, c.network); assertEquals(7, c.bnId)
        assertEquals(5, c.rswId); assertEquals(33, c.bsId)
        assertEquals("21", c.locationArea)
        assertEquals("7A3", c.cellBnText)
        assertEquals(-80, c.rxlevAccessDbm)           // code 3: -92 + 3 x 4
        assertEquals(-52, c.pwrTxAdjustDbm)           // code 6: -76 + 6 x 4
        assertEquals(1234 * 4, c.uptimeSeconds)
        assertEquals(67, c.scr)
        val st = r.stats.value
        assertEquals(1500L, st.frames); assertEquals(6L, st.sysinfos); assertEquals(24L, st.decodedFrames)
        assertEquals(listOf(9L, 30L, 60L, 1380L, 0L), st.dropped)
        assertEquals(-180, st.freqErrHz)
        assertTrue(st.locked && st.superframe)
    }

    @Test fun locationAreaByMode() {
        assertEquals("5-33", TetrapolCell(laMode = 0, rswId = 5, bsId = 33).locationArea)
        assertEquals("33", TetrapolCell(laMode = 1, rswId = 5, bsId = 33).locationArea)
        assertNull(TetrapolCell(laMode = 3).locationArea)
        assertNull(TetrapolCell().cellBnText)
    }

    @Test fun keepsOneEntryPerCellAndAgesOut() {
        val r = TetrapolRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(0, 18, 3, 5, 33), 1000)              // not confirmed yet: not listed
        assertTrue(r.seen.value.isEmpty())
        r.handle(record(1, 18, 3, 5, 33), 2000)
        r.handle(record(1, 18, 3, 5, 33, locId = 22), 5000)
        assertEquals(1, r.seen.value.size)
        assertEquals(5000L, r.seen.value[0].last)
        assertEquals("22", r.seen.value[0].la)
        r.handle(record(1, 18, 3, 4, 12), 6000)              // another cell: new entry first
        assertEquals(2, r.seen.value.size)
        assertEquals(4, r.seen.value[0].rswId)
        r.handle(record(0, 0, 0, 0, 0), 6000 + TetrapolRunner.KEEP_MS - 1)
        assertEquals(1, r.seen.value.size)                    // the first cell, last heard at 5000, is gone
        r.handle(record(0, 0, 0, 0, 0), 6000 + TetrapolRunner.KEEP_MS)
        assertTrue(r.seen.value.isEmpty())
        r.handle(record(1, -1, -1, 2, 9, mode = 4, laMode = -1), 7000 + TetrapolRunner.KEEP_MS)
        assertTrue(r.cell.value.isolated)
        assertNull(r.cell.value.locationArea)
        r.clear()
        assertTrue(r.seen.value.isEmpty())
    }

    @Test fun ignoresShortRecords() {
        val r = TetrapolRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle("1\u001f0\u001f0", 1000)
        assertFalse(r.cell.value.valid)
    }
}
