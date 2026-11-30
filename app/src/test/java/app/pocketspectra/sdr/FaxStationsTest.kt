// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Fax station presets: published frequencies, USB dial 1.9 kHz below. */
class FaxStationsTest {
    @Test
    fun dwdFrequenciesAsPublished() {
        assertEquals(listOf(3_855_000L, 7_880_000L, 13_882_500L), FaxStations.ALL.first { it.name == "DWD" }.freqs)
    }

    @Test
    fun dialIsOnePointNineKilohertzBelow() {
        assertEquals(7_878_100L, FaxStations.dialHz(7_880_000))
        assertEquals(13_880_600L, FaxStations.dialHz(13_882_500))
    }

    @Test
    fun presetNames() {
        assertEquals("Northwood", FaxStations.nameOf(4_610_000))
        assertNull(FaxStations.nameOf(4_611_000))
    }

    @Test
    fun allShortwave() {
        // every preset needs the HF path of the stick (below 24 MHz) and fits a 3 kHz USB filter
        assertTrue(FaxStations.ALL.flatMap { it.freqs }.all { it in 1_600_000L..24_000_000L })
    }
}
