// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import androidx.test.core.app.ApplicationProvider
import app.pocketspectra.data.DabStation
import app.pocketspectra.data.Demod
import app.pocketspectra.data.Memory
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** Lock screen / notification texts (1.6, C12): what the media notification shows per function. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class MediaTextTest {
    private fun set(name: String, value: Any?) {
        val f = Radio::class.java.getDeclaredField(name).apply { isAccessible = true }
        @Suppress("UNCHECKED_CAST")
        (f.get(Radio) as kotlinx.coroutines.flow.MutableStateFlow<Any?>).value = value
    }

    @Before fun init() {
        Radio.init(ApplicationProvider.getApplicationContext())
        set("_function", Function.RADIO)
        set("_analog", AnalogState(100_400_000, Demod.WFM, 0, 100_000, -100f))
        set("_rds", RdsState())
        set("_memories", emptyList<Memory>())
    }

    @Test fun radioWithRdsShowsStationAndRadioText() {
        set("_rds", RdsState(synced = true, ps = "SWR3    ", rt = "Coldplay – Viva La Vida"))
        assertEquals("SWR3", Radio.mediaTitle())
        assertEquals("Coldplay – Viva La Vida", Radio.mediaSubtitle())
        assertTrue(Radio.canSkip())
    }

    @Test fun radioWithoutRdsUsesTheMemoryNameOrTheFrequency() {
        assertEquals("100,400 MHz", Radio.mediaTitle())
        assertEquals("WFM · " + app.pocketspectra.data.formatMhz(100_400_000), Radio.mediaSubtitle())
        set("_memories", listOf(Memory(1, "Mein Sender", 100_400_000, Demod.WFM, 0)))
        assertEquals("Mein Sender", Radio.mediaTitle())
    }

    @Test fun dabShowsProgrammeAndText() {
        set("_function", Function.DAB)
        val st = DabStation(0xD3A2, "SWR3", "SWR BW S", "8D", 96)
        set("_dab", DabUiState(current = st, dls = "Jetzt: Nachrichten"))
        assertEquals("SWR3", Radio.mediaTitle())
        assertEquals("Jetzt: Nachrichten", Radio.mediaSubtitle())
        assertTrue(Radio.canSkip())
    }

    @Test fun decodersHaveNoStationsToSkip() {
        set("_function", Function.ADSB)
        assertFalse(Radio.canSkip())
        assertEquals("Pocket Spectra", Radio.mediaSubtitle())
    }
}
