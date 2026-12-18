// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Engine record (as built by IridiumRx::record for jni.cpp iridiumPoll) -> counts. */
class IridiumRunnerTest {
    private fun record(recognised: Int, bursts: String = "412", rest: List<String> = listOf("0.960", "0.930", "12400", "-20100", "20.32", "32813", "9.6", "4.8", "18.2")) =
        (listOf<Any>(recognised, bursts, 396L, 23L, "1.370", 4) + rest).joinToString("\u001f")

    @Test fun parsesCounts() {
        val r = IridiumRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1))
        val st = r.stats.value
        assertTrue(st.recognised)
        assertEquals(412L, st.bursts); assertEquals(396L, st.onGrid); assertEquals(23L, st.other)
        assertEquals(1.37f, st.perSecond, 1e-5f)
        assertEquals(4, st.channels)
        assertEquals(0.96f, st.gridFit!!, 1e-5f); assertEquals(0.93f, st.rasterFit!!, 1e-5f); assertEquals(12_400f, st.rasterOffsetHz!!, 1e-2f); assertEquals(-20_100f, st.rasterOffset2Hz!!, 1e-2f)
        assertEquals(20.32f, st.lastLengthMs!!, 1e-4f); assertEquals(32_813f, st.lastWidthHz!!, 1e-2f)
        assertEquals(9.6f, st.snrDb!!, 1e-4f); assertEquals(4.8f, st.minSnrDb!!, 1e-4f); assertEquals(18.2f, st.maxSnrDb!!, 1e-4f)
    }

    @Test fun valuesNotKnownYet() {
        val r = IridiumRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(0, "0", List(9) { "-" }))
        val st = r.stats.value
        assertFalse(st.recognised)
        assertNull(st.gridFit); assertNull(st.rasterFit); assertNull(st.rasterOffsetHz); assertNull(st.rasterOffset2Hz)
        assertNull(st.lastLengthMs); assertNull(st.snrDb); assertNull(st.maxSnrDb)
    }

    @Test fun shortRecordKeepsTheLastState() {
        val r = IridiumRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1))
        r.handle("1\u001f5")
        r.handle("")
        assertEquals(412L, r.stats.value.bursts)
        r.handle(record(1, bursts = "x"))  // a field that is no number counts as 0
        assertEquals(0L, r.stats.value.bursts)
    }
}
