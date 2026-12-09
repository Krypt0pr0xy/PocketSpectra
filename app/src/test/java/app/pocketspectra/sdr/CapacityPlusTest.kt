// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.ui.capacityPlusLines
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Engine record C|… (jni.cpp digitalVoicePoll) -> Capacity Plus state and its lines; forgotten on another channel or after 30 s. */
class CapacityPlusTest {
    private var clock = 0L
    private fun runner() = DigitalVoiceRunner(CoroutineScope(Dispatchers.Unconfined)).apply {
        clock = { this@CapacityPlusTest.clock }
        freq = 460_000_000
    }

    @Test fun singleSiteRestChannel() {
        val r = runner()
        r.handle("C|4|0|7|0|", now = 1000)
        val c = r.capacityPlus.value!!
        assertFalse(c.linked)
        assertEquals(4, c.colorCode)
        assertEquals(7, c.rest)
        assertEquals(4 to 1, c.restRepeater)
        assertEquals(listOf("Ruhekanal LSN 7: Relais 4, Zeitschlitz 1"), capacityPlusLines(c))
        // the call log is not touched
        assertTrue(r.calls.value.isEmpty())
    }

    @Test fun linkedWithSiteAndNeighbours() {
        val r = runner()
        r.handle("C|2|1|4|9|4:1,11:0", now = 1000)
        val c = r.capacityPlus.value!!
        assertTrue(c.linked)
        assertEquals(9, c.site)
        assertEquals(listOf(4 to 1, 11 to 0), c.neighbours)
        assertEquals(2 to 2, c.restRepeater)
        assertEquals(
            listOf("Ruhekanal LSN 4: Relais 2, Zeitschlitz 2", "Standort 9", "Nachbarstandorte: 4 (LSN 1), 11"),
            capacityPlusLines(c),
        )
    }

    @Test fun restUnknownShowsNoRestLine() {
        val r = runner()
        r.handle("C|1|0|0|3|", now = 1000)
        assertEquals(listOf("Standort 3"), capacityPlusLines(r.capacityPlus.value!!))
    }

    @Test fun badRecordsAreIgnored() {
        val r = runner()
        for (bad in listOf("C|4|0|17|0|", "C|16|0|1|0|", "C|4|0|1|16|", "C|4|1|1|2|0:3", "C|4|1|1|2|3:16", "C|4|0|x|0|", "C|4|0|1")) {
            r.handle(bad, now = 1000)
            assertNull(bad, r.capacityPlus.value)
        }
    }

    @Test fun forgottenOnAnotherChannelAfter30sAndOnStop() {
        val r = runner()
        r.handle("C|4|0|7|0|", now = 1000)
        r.freq = 460_000_000  // same channel: kept
        assertEquals(7, r.capacityPlus.value?.rest)
        r.freq = 460_012_500
        assertNull(r.capacityPlus.value)

        r.handle("C|4|0|7|0|", now = 1000)
        r.expire(now = 1000 + CapacityPlus.AGE_MS)
        assertEquals(7, r.capacityPlus.value?.rest)
        r.handle("C|4|0|8|0|", now = 20_000)  // a newer status: the rest channel moved
        r.expire(now = 1000 + CapacityPlus.AGE_MS + 1)
        assertEquals(8, r.capacityPlus.value?.rest)
        r.expire(now = 20_000 + CapacityPlus.AGE_MS + 1)
        assertNull(r.capacityPlus.value)

        r.handle("C|4|0|7|0|", now = 1000)
        r.stop()
        assertNull(r.capacityPlus.value)
    }

    @Test fun recordsOfTheOldChannelAreDropped() {
        val r = runner()
        clock = 10_000
        r.freq = 460_025_000
        // polled before the change, handled after it
        r.handle("C|4|0|7|0|", now = 10_005, polledAt = 9_990)
        assertNull(r.capacityPlus.value)
        // polled after the change, but before the engine may have retuned
        r.handle("C|4|0|7|0|", now = 10_105, polledAt = 10_100)
        assertNull(r.capacityPlus.value)
        // polled once the new channel has settled
        r.handle("C|4|0|9|0|", now = 10_605, polledAt = 10_600)
        assertEquals(9, r.capacityPlus.value?.rest)
        // the same frequency again changes nothing
        clock = 11_000
        r.freq = 460_025_000
        r.handle("C|4|0|9|0|", now = 11_005, polledAt = 11_000)
        assertEquals(11_005L, r.capacityPlus.value?.seen)
    }
}
