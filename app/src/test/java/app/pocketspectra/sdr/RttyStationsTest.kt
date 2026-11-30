// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.rtty.RttyDecoder
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** RTTY presets: DWD schedule values, IARU segments, and where the receiver is tuned. */
class RttyStationsTest {
    @Test fun dwdAsInTheSchedule() {
        // sendeplan_rtty_01/02_092023.pdf: 50 Bd, +/- 225 Hz (147,3 kHz: +/- 42,5 Hz)
        val byCall = RttyStations.DWD.associateBy { it.call }
        assertEquals(listOf(4_583_000L, 7_646_000L, 10_100_800L, 11_039_000L, 14_467_300L, 147_300L),
            listOf("DDK2", "DDH7", "DDK9", "DDH9", "DDH8", "DDH47").map { byCall.getValue(it).freq })
        assertTrue(RttyStations.DWD.all { it.baud == 50.0 })
        assertTrue(RttyStations.DWD.filter { it.call != "DDH47" }.all { it.shift == 450 })
        assertEquals(85, byCall.getValue("DDH47").shift)
        assertEquals("DDK9", RttyStations.stationAt(10_100_800)?.call)
        assertNull(RttyStations.stationAt(10_100_000))
    }

    @Test fun segmentsAreDigimodeSegments() {
        val seg = RttyStations.HAM.associateBy { it.band }
        assertEquals(14_070_000L to 14_089_000L, seg.getValue("20 m").let { it.from to it.to })
        assertEquals(7_040_000L to 7_047_000L, seg.getValue("40 m").let { it.from to it.to })
        assertTrue(RttyStations.HAM.all { it.to - it.from in 7_000..50_000 })
        assertEquals("30 m", RttyStations.segmentAt(10_140_000)?.band)
        assertNull(RttyStations.segmentAt(10_100_800))
    }

    @Test fun receiverTunedSoTheTonesSitAroundTheDecoderCentre() {
        // USB: audio = radio frequency - dial; the centre of the signal comes out at the decoder's centre
        val center = 10_100_800L
        assertEquals(RttyDecoder.CENTER, (center - RttyStations.dialHz(center)).toDouble(), 0.0)
        // the filter (100 Hz to 100 Hz + bandwidth) holds both tones of the widest shift and the frequency search
        val lo = RttyDecoder.CENTER - 850 / 2 - 100
        val hi = RttyDecoder.CENTER + 850 / 2 + 100
        assertTrue(lo > 100 && hi < 100 + RttyStations.BANDWIDTH)
    }
}
