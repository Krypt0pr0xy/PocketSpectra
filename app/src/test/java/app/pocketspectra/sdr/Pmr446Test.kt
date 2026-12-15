// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.BAND_PLAN
import org.junit.Assert.assertEquals
import org.junit.Test

/**
 * The PMR446 channels the app offers and scans against the raster of ECC/DEC/(15)05 (amended
 * 2018), decides 2 and 4: 446.0–446.2 MHz, 6.25 kHz from 446.003125 MHz and 12.5 kHz from
 * 446.00625 MHz. The expected lists are written out from the decision, not from the constants.
 */
class Pmr446Test {
    /** Channel centres from [first] Hz every [raster] Hz that fit into 446.0–446.2 MHz with their own width. */
    private fun ecc(first: Long, raster: Int): List<Long> =
        generateSequence(first) { it + raster }.takeWhile { it + raster / 2 <= 446_200_000L }.toList()

    @Test fun eccRaster() {
        val ch6 = ecc(446_003_125, 6_250)
        val ch12 = ecc(446_006_250, 12_500)
        assertEquals(32, ch6.size)
        assertEquals(446_196_875L, ch6.last())
        assertEquals(16, ch12.size)
        assertEquals(446_193_750L, ch12.last())
        // every 12.5 kHz centre is also a 6.25 kHz raster point between two dPMR channels' edges
        assertEquals(ch12, ch6.zipWithNext().filterIndexed { i, _ -> i % 2 == 0 }.map { (a, b) -> (a + b) / 2 })
    }

    @Test fun dpmrChannelsAreTheWholeBand() {
        assertEquals(ecc(446_003_125, 6_250), Pmr446.dpmrChannels)
        assertEquals(ecc(446_003_125, 6_250), VoiceRange.channels(Pmr446.FIRST_6K25, Pmr446.LAST_6K25, Pmr446.RASTER_6K25))
    }

    @Test fun dmrTier1AndAnalogueChannels() {
        assertEquals(ecc(446_006_250, 12_500), VoiceRange.channels(Pmr446.FIRST_12K5, Pmr446.LAST_12K5, Pmr446.RASTER_12K5))
    }

    @Test fun bandPlanScanMeetsTheAnalogueCentres() {
        val b = BAND_PLAN.single { it.nameDe == "PMR446" }
        assertEquals(446_000_000L, b.start)
        assertEquals(446_200_000L, b.end)
        // the band scan steps from firstChannel (the scanner's rangeChannels for a 12.5 kHz step)
        val scanned = generateSequence(b.firstChannel) { it + b.step }.takeWhile { it <= b.end }.toList()
        assertEquals(ecc(446_006_250, 12_500), scanned)
        assertEquals(446_006_250L, b.freq)
    }
}
