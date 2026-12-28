// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** DX Summit's answer is read into spots; mode and band are guessed; old spots are dropped. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class DxSpotsTest {
    private val answer = """[
        {"info": "tnx 58", "dx_country": "Greece", "de_latitude": -36.83, "dx_latitude": 40.8, "dx_longitude": -22.5, "de_call": "ZL1DO-@", "frequency": 7187.0, "time": "2026-12-28T06:46:01", "dx_call": "SV2HJQ", "de_longitude": -174.73, "id": 69050072},
        {"info": null, "dx_country": "Denmark", "de_call": "DL1ABC", "frequency": 14025.5, "time": "2026-12-28T06:40:00", "dx_call": "OZ0JX", "id": 69050070},
        {"info": "FT8 -12dB", "dx_country": "Japan", "de_call": "DL2XY", "frequency": 14074.0, "time": "2026-12-28T06:41:00", "dx_call": "JA1ABC", "id": 69050071},
        {"info": "x", "frequency": "bad", "time": "2026-12-28T06:41:00", "dx_call": "X1X", "id": 1},
        {"frequency": 3700.0, "time": "2026-12-28T06:41:00", "dx_call": "", "id": 2}
    ]"""

    @Test fun answerIsRead() {
        val s = parseSpots(answer)
        assertEquals(3, s.size)
        val a = s[0]
        assertEquals(7_187_000L, a.hz)
        assertEquals("SV2HJQ", a.dx)
        assertEquals("ZL1DO", a.spotter)
        assertEquals("Greece", a.country)
        assertEquals(1_798_440_361_000L, a.timeMs)  // 2026-12-28 06:46:01 UTC
        assertEquals("", s[1].info)
    }

    @Test fun modeBandAndDemod() {
        val s = parseSpots(answer)
        assertEquals(DxMode.PHONE, s[0].mode)
        assertEquals(Demod.LSB, s[0].demod)  // voice below 10 MHz
        assertEquals("40 m", s[0].band)
        assertEquals(DxMode.CW, s[1].mode)   // CW segment of 20 m
        assertEquals(Demod.CW, s[1].demod)
        assertEquals(DxMode.DIGITAL, s[2].mode)
        assertEquals(Demod.USB, s[2].demod)
        assertEquals(DxMode.PHONE, dxMode(14_200_000L, "USB"))
        assertEquals(null, dxBand(100_000_000L))
    }

    @Test fun oldSpotsAreDroppedAndMarksMadeOfTheRest() {
        val s = parseSpots(answer)
        val now = s[0].timeMs + 10 * 60_000
        DxSpots.clear()
        DxSpots.merge(s, now)
        assertEquals(3, DxSpots.spots.value.size)
        DxSpots.merge(emptyList(), s[0].timeMs + DxSpots.KEEP_MS + 1)
        assertTrue(DxSpots.spots.value.isEmpty())
        DxSpots.merge(s, now)
        val m = layerMarksIn(setOf(BandLayer.DX_SPOTS), 14_000_000L, 14_350_000L)
        assertEquals(listOf("OZ0JX", "JA1ABC"), m.map { it.label })
        DxSpots.clear()
    }
}
