// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Engine record (as built by jni.cpp p25Poll) -> site, statistics and the list of seen sites. */
class P25RunnerTest {
    private fun record(valid: Int, nac: Int, nsb: Int = 1, rfss: Int = 1, ssb: Int = 1, ldu: Long = 0, tsdu: Long = 60, extra: String = "") =
        listOf(
            valid, nac, nsb, 0xBEE07, 0x3A1, 0x12, 0x1123, 0x70, rfss, 4, 17, 0x3A1, 0x12, 0x1123, 0x70, 1, ssb, 0x0C6C00, 0x0C7C00, 1, 852_825_000L,
            62L, 60L, 0L, 0L, ldu, tsdu, 0L, 0L, 180L, 2L, 120L, 50L, 6L, 4L, 1, 0, "-29",
        ).joinToString("\u001f") + extra

    private val plan = "\u001eI\u001f1\u001f61\u001f851006250\u001f-45000000\u001f6250\u001f12500\u001f1\u001f0" +
        "\u001eI\u001f3\u001f51\u001f406000000\u001f9000000\u001f6250\u001f12500\u001f2\u001f1" +
        "\u001eA\u001f929\u001f4\u001f21\u001f18\u001f8533\u001f112\u001f3\u001f853000000"

    @Test fun parsesSiteStatsPlanAndNeighbours() {
        val r = P25Runner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, 0x293, extra = plan), 1000)
        val s = r.site.value
        assertTrue(s.valid)
        assertEquals(0x293, s.nac); assertEquals(0xBEE07, s.wacn); assertEquals(0x3A1, s.sysid)
        assertEquals(4, s.rfss); assertEquals(17, s.site); assertEquals(0x1123, s.channel)
        assertTrue(s.netActive)
        assertEquals(852_825_000L, s.ccHz)
        assertEquals(2, s.plan.size)
        assertTrue(s.hasTdma)
        assertEquals(-45_000_000L, s.plan[0].offsetHz)
        assertEquals(2, s.plan[1].slots)
        assertEquals(1, s.neighbours.size)
        assertEquals(21, s.neighbours[0].site); assertEquals(853_000_000L, s.neighbours[0].freqHz)
        val st = r.stats.value
        assertTrue(st.controlChannel && !st.voice && !st.data && st.locked && !st.inverted)
        assertEquals(listOf(50L, 6L, 4L), st.dropped)
        assertEquals(120L, st.parsed); assertEquals(-29, st.freqErrHz)
    }

    @Test fun fieldsNotConfirmedStayEmpty() {
        val r = P25Runner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(0, 0x2A5, nsb = 0, rfss = 0, ssb = 0, ldu = 30, tsdu = 0), 1000)
        val s = r.site.value
        assertFalse(s.valid)
        assertEquals(0x2A5, s.nac)
        assertNull(s.wacn); assertNull(s.sysid); assertNull(s.rfss); assertNull(s.svcAvail)
        assertTrue(r.stats.value.voice && !r.stats.value.controlChannel)
        assertTrue(r.seen.value.isEmpty())
    }

    @Test fun keepsOneEntryPerNacAndAgesOut() {
        val r = P25Runner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, 0x293, rfss = 0), 1000)            // network status first: no RFSS yet
        r.handle(record(1, 0x293), 2000)                      // then the RFSS status: same entry
        assertEquals(1, r.seen.value.size)
        assertEquals(17, r.seen.value[0].site)
        assertEquals(2000L, r.seen.value[0].last)
        r.handle(record(1, 0x1F0), 3000)
        assertEquals(2, r.seen.value.size)
        assertEquals(0x1F0, r.seen.value[0].nac)
        r.handle(record(0, 0x1F0), 2000 + P25Runner.KEEP_MS)
        assertEquals(1, r.seen.value.size)
        r.clear()
        assertTrue(r.seen.value.isEmpty())
    }

    @Test fun ignoresShortRecords() {
        val r = P25Runner(CoroutineScope(Dispatchers.Unconfined))
        r.handle("1\u001f659", 1000)
        assertFalse(r.site.value.valid)
    }

    /**
     * The spectrum search starts the decoder on one carrier after the other. A read of the carrier
     * before that is still in the engine when the next start resets the state must not land in it
     * (it would give the next carrier the neighbour's site).
     */
    @Test fun lateRecordOfTheCarrierBeforeIsDropped() {
        val fake = FakeEngine()
        val engineBefore = Engine.impl
        val inRead = java.util.concurrent.CountDownLatch(1)
        val release = java.util.concurrent.CountDownLatch(1)
        val first = java.util.concurrent.atomic.AtomicBoolean(true)
        fake.answers["p25Poll"] = { _ ->
            if (first.getAndSet(false)) {
                inRead.countDown()
                release.await(2, java.util.concurrent.TimeUnit.SECONDS)
                record(1, 0x293).toByteArray(Charsets.ISO_8859_1)
            } else {
                ByteArray(0)
            }
        }
        Engine.impl = fake.api
        try {
            val r = P25Runner(CoroutineScope(Dispatchers.Default))
            r.start(851_312_500, 20)
            assertTrue("first read not started", inRead.await(2, java.util.concurrent.TimeUnit.SECONDS))
            r.start(851_325_000, 20)  // the next carrier, the first one's read still running
            release.countDown()
            Thread.sleep(300)
            assertFalse("the carrier before's site", r.site.value.valid)
            assertFalse(r.stats.value.locked)
            assertTrue(r.seen.value.isEmpty())
            r.stop()
        } finally {
            Engine.impl = engineBefore
        }
    }

    /**
     * The search confirms a site at the carrier's measured centre and then tunes its listed
     * frequency a few hundred Hz away: one entry, at the frequency tuned last. The same NAC on
     * another channel (12.5 kHz away) is another entry.
     */
    @Test fun oneEntryPerNacAndChannel() {
        val fake = FakeEngine()
        val engineBefore = Engine.impl
        Engine.impl = fake.api  // its polls return nothing; the records come from handle()
        try {
            val r = P25Runner(CoroutineScope(Dispatchers.Unconfined))
            r.start(851_313_100, 60_000)
            r.handle(record(1, 0x293), 1000)
            r.start(851_312_500, 60_000)
            r.handle(record(1, 0x293), 2000)
            assertEquals(listOf(851_312_500L), r.seen.value.map { it.tunedHz })
            assertEquals(1000L, r.seen.value.single().first)
            r.start(851_325_000, 60_000)
            r.handle(record(1, 0x293), 3000)
            assertEquals(listOf(851_325_000L, 851_312_500L), r.seen.value.map { it.tunedHz })
            r.stop()
        } finally {
            Engine.impl = engineBefore
        }
    }
}
