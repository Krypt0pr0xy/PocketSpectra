// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Engine record (as built by WmbusRx::record for jni.cpp wmbusPoll) -> counts. */
class WmbusRunnerTest {
    private fun record(recognised: Int, snr: List<String>, synced: String = "183") =
        listOf<Any>(recognised, synced, 171L, 164L, 7L, "0.183", snr[0], snr[1], snr[2]).joinToString("\u001f")

    @Test fun parsesCounts() {
        val r = WmbusRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, listOf("21.4", "9.8", "33.0")))
        val st = r.stats.value
        assertTrue(st.recognised)
        assertEquals(183L, st.synced); assertEquals(171L, st.good)
        assertEquals(164L, st.modeT); assertEquals(7L, st.modeC)
        assertEquals(0.183f, st.perSecond, 1e-5f)
        assertEquals(21.4f, st.snrDb!!, 1e-4f); assertEquals(9.8f, st.minSnrDb!!, 1e-4f); assertEquals(33f, st.maxSnrDb!!, 1e-4f)
        assertEquals(93, st.crcGoodPercent)
    }

    @Test fun noLevelYetAndNoShare() {
        val r = WmbusRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(0, listOf("-", "-", "nan"), synced = "0"))
        assertFalse(r.stats.value.recognised)
        assertNull(r.stats.value.snrDb)
        assertNull(r.stats.value.maxSnrDb)
        assertNull(r.stats.value.crcGoodPercent)
    }

    @Test fun shortRecordKeepsTheLastState() {
        val r = WmbusRunner(CoroutineScope(Dispatchers.Unconfined))
        r.handle(record(1, listOf("20.0", "19.0", "21.0")))
        r.handle("1\u001f5")
        r.handle("")
        assertEquals(171L, r.stats.value.good)
        r.handle(record(1, listOf("20.0", "19.0", "21.0"), synced = "x"))  // a field that is no number counts as 0
        assertEquals(0L, r.stats.value.synced)
    }
}
