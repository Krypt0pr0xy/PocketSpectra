// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Engine record (as built by jni.cpp hdlc4800Poll) -> counts. */
class Hdlc4800RunnerTest {
    private fun record(recognised: Int, modulation: Int, grid: String, snr: List<String>, lengths: Map<Int, Long> = mapOf(7 to 11L, 10 to 1755L, 17 to 78L, 34 to 74L)) =
        (listOf<Any>(recognised, modulation, 1918L, "16.05", 7, 34, grid) + snr + List(Hdlc4800Stats.LENGTH_BINS) { lengths[it] ?: 0L }).joinToString("\u001f")

    @Test fun parsesCountsLengthsAndGrid() {
        val r = Hdlc4800Runner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, 1, "60.00", listOf("31.2", "27.0", "35.6")))
        val st = r.stats.value
        assertTrue(st.recognised)
        assertFalse(st.sparse)
        assertEquals(Hdlc4800Modulation.PHASE, st.modulation)
        assertEquals(1918L, st.frames)
        assertEquals(16.05f, st.perSecond, 1e-4f)
        assertEquals(7, st.minOctets); assertEquals(34, st.maxOctets)
        assertEquals(60f, st.gridMs!!, 1e-4f)
        assertEquals(31.2f, st.snrDb!!, 1e-4f); assertEquals(27f, st.minSnrDb!!, 1e-4f); assertEquals(35.6f, st.maxSnrDb!!, 1e-4f)
        assertEquals(listOf(10 to 1755L, 17 to 78L, 34 to 74L), st.commonLengths())
    }

    @Test fun noGridNoSnrAndFrequencyModulation() {
        val r = Hdlc4800Runner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(0, 2, "0.00", listOf("-", "-", "-")))
        assertFalse(r.stats.value.recognised)
        assertEquals(Hdlc4800Modulation.FREQUENCY, r.stats.value.modulation)
        assertNull(r.stats.value.gridMs)
        assertNull(r.stats.value.snrDb)
        r.handle(record(0, 9, "nan", listOf("nan", "-", "-")))  // out of range: none
        assertEquals(Hdlc4800Modulation.NONE, r.stats.value.modulation)
        assertNull(r.stats.value.gridMs)
        assertNull(r.stats.value.snrDb)
    }

    @Test fun sparseLink() {
        val r = Hdlc4800Runner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(2, 1, "0.00", listOf("15.0", "9.9", "23.8")))
        assertFalse(r.stats.value.recognised)
        assertTrue(r.stats.value.sparse)
        r.handle(record(0, 1, "0.00", listOf("15.0", "9.9", "23.8")))
        assertFalse(r.stats.value.sparse)
    }

    @Test fun shortOrBrokenRecordKeepsTheLastState() {
        val r = Hdlc4800Runner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, 1, "60.00", listOf("20.0", "19.0", "21.0")))
        r.handle("1\u001f1\u001f5")
        r.handle("")
        assertEquals(1918L, r.stats.value.frames)
        r.handle(record(1, 1, "60.00", listOf("20.0", "19.0", "21.0")).replace("1918", "x"))  // a field that is no number counts as 0
        assertEquals(0L, r.stats.value.frames)
    }
}
