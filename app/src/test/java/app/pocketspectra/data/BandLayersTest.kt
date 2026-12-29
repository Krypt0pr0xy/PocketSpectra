// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class BandLayersTest {
    @Test fun cbChannelsFollowTheGermanPlan() {
        val ch = CB_DL_CHANNELS
        assertEquals(80, ch.size)
        assertEquals(26_965_000L, ch[0])
        assertEquals(27_065_000L, ch[8])    // channel 9, emergency
        assertEquals(27_255_000L, ch[22])   // 23 above 24 and 25
        assertEquals(27_235_000L, ch[23])
        assertEquals(27_405_000L, ch[39])
        assertEquals(26_565_000L, ch[40])
        assertEquals(26_955_000L, ch[79])
        assertEquals(80, ch.toSet().size)
        val cb = BAND_PLAN.first { it.nameDe == "CB-Funk" }
        assertTrue(ch.all { it in cb })
    }

    @Test fun marineChannelsAtTheFrequencyOneHears() {
        val m = BandLayer.MARINE.marks
        assertTrue(m.any { it.hz == 156_800_000L && it.kind == MarkKind.EMERGENCY })   // 16
        assertTrue(m.any { it.hz == 156_525_000L && it.shortLabel == "70" })
        assertTrue(m.any { it.hz == 160_650_000L && it.plain == "K1" })   // duplex: coast station
        assertTrue(m.any { it.hz == 161_975_000L } && m.any { it.hz == 162_025_000L })
    }

    @Test fun amateurPlanSegmentsAreOrderedAndInsideTheBands() {
        val s = AMATEUR_DL_SEGMENTS
        assertTrue(s.size > 100)
        assertTrue(s.all { it.end > it.start })
        // no overlaps within a band: sorted by start each segment ends before the next begins
        s.sortedBy { it.start }.zipWithNext().forEach { (a, b) -> assertTrue("${a.labelDe} / ${b.labelDe}", a.end <= b.start) }
        val fm = AMATEUR_DL_MARKS.filter { it.hz == 145_500_000L }
        assertTrue(fm.isNotEmpty())
        assertTrue(AMATEUR_DL_MARKS.any { it.hz == 7_074_000L && it.kind == MarkKind.FT8 })
    }

    @Test fun onlyTheSwitchedOnLayersInTheView() {
        val v = layerMarksIn(setOf(BandLayer.PMR446), 446_000_000L, 446_100_000L)
        assertEquals(8, v.size)
        assertEquals("PMR 1", v.first().label)
        assertTrue(layerMarksIn(emptySet(), 0, Long.MAX_VALUE).isEmpty())
        assertTrue(layerSegmentsIn(setOf(BandLayer.AMATEUR_DL), 7_000_000L, 7_200_000L).size >= 5)
    }
}
