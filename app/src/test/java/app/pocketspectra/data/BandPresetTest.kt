// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * A quick-select entry needs a HF-capable stick only below 24 MHz, as the band plan and the user's
 * own entries: CB radio at 27 MHz is received directly by an R820T (measured down to a stick
 * centre of about 25.6 MHz), so «Radio Pro» must not hide it and the radio screen must not mark it.
 */
class BandPresetTest {
    @Test
    fun hfFollowsTheFrequency() {
        BAND_PRESETS.forEach { assertEquals(it.nameDe, it.freq < 24_000_000, it.hf) }
        val cb = BAND_PRESETS.single { it.nameDe == "CB-Funk" }
        assertFalse("CB is no HF entry", cb.hf)
        // what «Radio Pro» shows without a HF-capable stick
        assertTrue(BAND_PRESETS.filter { !it.hf }.contains(cb))
        assertTrue(BAND_PRESETS.single { it.nameDe == "Kurzwelle 49 m" }.hf)
        // the band plan uses the same limit: the 11 m broadcast band is no HF band either
        BAND_PLAN.forEach { assertEquals(it.nameDe, it.start < 24_000_000, it.hf) }
        assertFalse(BAND_PLAN.single { it.nameDe == "KW 11 m" }.hf)
    }

    @Test
    fun ownEntriesToo() {
        assertFalse(BandPreset("Kanal 19", "", 27_185_000, Demod.AM, 10_000, 8_000, custom = true).hf)
        assertTrue(BandPreset("40 m", "", 7_074_000, Demod.USB, 100, 2_700, custom = true).hf)
    }

    @Test
    fun cbChannelsUseTheirOwnWidth() {
        // CB FM: +-2 kHz on a 10 kHz raster; 12.5 kHz lets the neighbour channels in
        val cb = BAND_PRESETS.single { it.nameDe == "CB-Funk" }
        assertEquals(10_000, cb.bandwidth)
        assertEquals(10_000, BAND_PLAN.single { it.nameDe == "CB-Funk" }.bandwidth)
        assertTrue("the radio screen offers it", cb.bandwidth in Demod.NFM.bandwidths)
        assertEquals("other NFM entries keep their width", 12_500, Demod.NFM.defaultBandwidth)
        assertEquals(12_500, BAND_PRESETS.single { it.nameDe == "PMR446" }.bandwidth)
    }
}
