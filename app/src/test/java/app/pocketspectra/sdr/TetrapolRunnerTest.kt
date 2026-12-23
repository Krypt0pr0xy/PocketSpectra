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
        assertEquals(1234, c.superframeCpt)
        assertEquals(67, c.scr)
        val st = r.stats.value
        assertEquals(1500L, st.frames); assertEquals(6L, st.sysinfos); assertEquals(24L, st.decodedFrames)
        assertEquals(listOf(9L, 30L, 60L, 1380L, 0L), st.dropped)
        assertEquals(-180, st.freqErrHz)
        assertTrue(st.locked && st.superframe)
    }

    /**
     * The spectrum search starts the decoder on one carrier after the other. A read of the carrier
     * before that is still in the engine when the next start resets the state must not land in it
     * (it would give the next carrier the neighbour's cell).
     */
    @Test fun lateRecordOfTheCarrierBeforeIsDropped() {
        val fake = FakeEngine()
        val engineBefore = Engine.impl
        val inRead = java.util.concurrent.CountDownLatch(1)
        val release = java.util.concurrent.CountDownLatch(1)
        val first = java.util.concurrent.atomic.AtomicBoolean(true)
        fake.answers["tetrapolPoll"] = { _ ->
            if (first.getAndSet(false)) {
                inRead.countDown()
                release.await(2, java.util.concurrent.TimeUnit.SECONDS)
                record(1, 18, 3, 5, 33).toByteArray(Charsets.ISO_8859_1)
            } else {
                ByteArray(0)
            }
        }
        Engine.impl = fake.api
        try {
            val r = TetrapolRunner(CoroutineScope(Dispatchers.Default))
            r.start(380_000_000, 20)
            assertTrue("first read not started", inRead.await(2, java.util.concurrent.TimeUnit.SECONDS))
            r.start(380_012_500, 20)  // the next carrier, the first one's read still running
            release.countDown()
            Thread.sleep(300)
            assertFalse("the carrier before's cell", r.cell.value.valid)
            assertFalse(r.stats.value.locked)
            assertTrue(r.seen.value.isEmpty())
            r.stop()
        } finally {
            Engine.impl = engineBefore
        }
    }

    /**
     * The search confirms a cell at the carrier's measured centre and then tunes its listed
     * frequency a few hundred Hz away: one entry, at the frequency tuned last. The same identity
     * on another channel (12.5 kHz away) is another entry.
     */
    @Test fun oneEntryPerCellAndChannel() {
        val fake = FakeEngine()
        val engineBefore = Engine.impl
        Engine.impl = fake.api  // its polls return nothing; the records come from handle()
        try {
            val r = TetrapolRunner(CoroutineScope(Dispatchers.Unconfined))
            r.start(420_233_830, 60_000)
            r.handle(record(1, 18, 3, 5, 33), 1000)
            r.start(420_233_700, 60_000)
            r.handle(record(1, 18, 3, 5, 33), 2000)
            assertEquals(listOf(420_233_700L), r.seen.value.map { it.tunedHz })
            assertEquals(2000L, r.seen.value.single().last)
            r.start(420_246_200, 60_000)
            r.handle(record(1, 18, 3, 5, 33), 3000)
            assertEquals(listOf(420_246_200L, 420_233_700L), r.seen.value.map { it.tunedHz })
            r.stop()
        } finally {
            Engine.impl = engineBefore
        }
    }

    /**
     * Entries of one identity never end on the same frequency (the screen's list key holds identity
     * and frequency): two entries 5 kHz apart, then tuned between them and on the first again, are one.
     */
    @Test fun entriesOfOneIdentityNeverShareAFrequency() {
        val fake = FakeEngine()
        val engineBefore = Engine.impl
        Engine.impl = fake.api
        try {
            val r = TetrapolRunner(CoroutineScope(Dispatchers.Unconfined))
            for ((i, hz) in listOf(420_230_000L, 420_235_000L, 420_232_500L, 420_230_000L).withIndex()) {
                r.start(hz, 60_000)
                r.handle(record(1, 18, 3, 5, 33), 1000L * (i + 1))
                val tuned = r.seen.value.map { it.tunedHz }
                assertEquals("after tuning $hz: $tuned", tuned.distinct(), tuned)
            }
            assertEquals(1000L, r.seen.value.minOf { it.first })
            r.stop()
        } finally {
            Engine.impl = engineBefore
        }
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
