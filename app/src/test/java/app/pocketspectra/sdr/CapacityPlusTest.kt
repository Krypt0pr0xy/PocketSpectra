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
        assertEquals(listOf("Ruhekanal LSN 7: Relais 4, Zeitschlitz 1", "Belegte Kanäle: nicht bekannt"), capacityPlusLines(c))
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
            listOf("Ruhekanal LSN 4: Relais 2, Zeitschlitz 2", "Belegte Kanäle: nicht bekannt", "Standort 9", "Nachbarstandorte: 4 (LSN 1), 11"),
            capacityPlusLines(c),
        )
    }

    @Test fun restUnknownShowsNoRestLine() {
        val r = runner()
        r.handle("C|1|0|0|3|", now = 1000)
        assertEquals(listOf("Belegte Kanäle: nicht bekannt", "Standort 3"), capacityPlusLines(r.capacityPlus.value!!))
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

    @Test fun busyChannelsAreListedUnderTheRestChannel() {
        val r = runner()
        r.handle("C|4|0|7|0||1:G:11,3:G:12,5:P:4660,10:G:200", now = 1000)
        val c = r.capacityPlus.value!!
        assertEquals(listOf(CapacityPlusBusy(1, false, 11), CapacityPlusBusy(3, false, 12), CapacityPlusBusy(5, true, 4660), CapacityPlusBusy(10, false, 200)), c.busy)
        assertEquals(
            listOf(
                "Ruhekanal LSN 7: Relais 4, Zeitschlitz 1",
                "LSN 1 (Relais 1, Zeitschlitz 1): Sprechgruppe 11",
                "LSN 3 (Relais 2, Zeitschlitz 1): Sprechgruppe 12",
                "LSN 5 (Relais 3, Zeitschlitz 1): Einzel- oder Datenruf an 4660",
                "LSN 10 (Relais 5, Zeitschlitz 2): Sprechgruppe 200",
            ),
            capacityPlusLines(c),
        )
        // the next status: LSN 3 has fallen idle, the list is replaced
        r.handle("C|4|0|7|0||1:G:11", now = 1200)
        assertEquals(listOf(CapacityPlusBusy(1, false, 11)), r.capacityPlus.value!!.busy)
        // all idle, and not known: two lines that differ
        r.handle("C|4|0|7|0||", now = 1400)
        assertEquals(emptyList<CapacityPlusBusy>(), r.capacityPlus.value!!.busy)
        assertEquals(listOf("Ruhekanal LSN 7: Relais 4, Zeitschlitz 1", "Keine belegten Kanäle"), capacityPlusLines(r.capacityPlus.value!!))
        r.handle("C|4|0|7|0||?", now = 1600)
        assertNull(r.capacityPlus.value!!.busy)
        assertEquals(listOf("Ruhekanal LSN 7: Relais 4, Zeitschlitz 1", "Belegte Kanäle: nicht bekannt"), capacityPlusLines(r.capacityPlus.value!!))
        // nothing of it goes into the call log
        assertTrue(r.calls.value.isEmpty())
    }

    @Test fun busyOutOfRangeDropsTheRecord() {
        val r = runner()
        for (bad in listOf(
            "0:G:5", "17:G:5", "3:G:0", "3:G:256", "3:P:0", "3:P:65536", "3:X:5", "3:G", "3:G:5:1", "a:G:5", "3:G:x",
            "+3:G:5", "3:G:+5", "3:P: 5", "-3:G:5", "1:P:7",  // signs and blanks; LSN 1 twice (also as G:11)
        )) {
            r.handle("C|4|0|7|0||1:G:11,$bad", now = 1000)
            assertNull(bad, r.capacityPlus.value)
        }
        r.handle("C|4|0|7|0||3:P:65535", now = 1000)
        assertEquals(listOf(CapacityPlusBusy(3, true, 65535)), r.capacityPlus.value!!.busy)
    }

    @Test fun busyListAgesOutWhenTheCsbksStop() {
        val r = runner()
        r.handle("C|4|0|7|0||1:G:11", now = 1000)
        r.expire(now = 1000 + CapacityPlus.BUSY_AGE_MS)
        assertEquals(1, r.capacityPlus.value!!.busy!!.size)
        // no record for more than 5 s: the list is not known, the system and its rest channel stay
        r.expire(now = 1000 + CapacityPlus.BUSY_AGE_MS + 1)
        assertNull(r.capacityPlus.value!!.busy)
        assertEquals(7, r.capacityPlus.value!!.rest)
        assertEquals(listOf("Ruhekanal LSN 7: Relais 4, Zeitschlitz 1", "Belegte Kanäle: nicht bekannt"), capacityPlusLines(r.capacityPlus.value!!))
        // a record without a known list does not renew an old one
        r.handle("C|4|0|7|0||1:G:11", now = 10_000)
        r.handle("C|4|0|7|0||?", now = 12_000)
        assertNull(r.capacityPlus.value!!.busy)
    }
}
