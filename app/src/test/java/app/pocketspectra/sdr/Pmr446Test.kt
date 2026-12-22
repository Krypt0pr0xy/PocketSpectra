// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.BAND_PLAN
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * The PMR446 channels the app offers and scans against the raster of ECC/DEC/(15)05 (amended
 * 2018), decides 2 and 4: 446.0–446.2 MHz, 6.25 kHz from 446.003125 MHz and 12.5 kHz from
 * 446.00625 MHz. The expected lists are written out from the decision; the channels come from the
 * code paths the app uses: the channel search's bands ([Radio.voiceBands], whose channels
 * [Radio.startVoiceScan] takes from [VoiceRange.channels]), the dPMR channel buttons
 * ([Pmr446.dpmrChannels]) and the analogue scanner's band ([Radio.bandChannels]).
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = android.app.Application::class)
class Pmr446Test {
    /** Channel centres from [first] Hz every [raster] Hz that fit into 446.0–446.2 MHz with their own width. */
    private fun ecc(first: Long, raster: Int): List<Long> =
        generateSequence(first) { it + raster }.takeWhile { it + raster / 2 <= 446_200_000L }.toList()

    private fun setMode(m: VoiceMode) {
        val f = Radio.javaClass.getDeclaredField("_voiceMode").apply { isAccessible = true }
        @Suppress("UNCHECKED_CAST")
        (f.get(Radio) as kotlinx.coroutines.flow.MutableStateFlow<VoiceMode>).value = m
    }

    /** The channels the channel search visits in the PMR446 band of [m]. */
    private fun searched(m: VoiceMode): List<Long> {
        setMode(m)
        val b = Radio.voiceBands().single { it.name == "PMR446" }
        return VoiceRange.channels(b.from, b.to, b.raster)
    }

    @Test fun eccRaster() {
        val ch6 = ecc(446_003_125, 6_250)
        val ch12 = ecc(446_006_250, 12_500)
        assertEquals(32, ch6.size)
        assertEquals(446_196_875L, ch6.last())
        assertEquals(16, ch12.size)
        assertEquals(446_193_750L, ch12.last())
    }

    @Test fun dpmrSearchAndButtonsCoverTheWholeBand() {
        assertEquals(ecc(446_003_125, 6_250), searched(VoiceMode.DPMR))
        assertEquals(ecc(446_003_125, 6_250), Pmr446.dpmrChannels)
    }

    @Test fun dmrSearchOnTheTwelvePointFiveRaster() {
        assertEquals(ecc(446_006_250, 12_500), searched(VoiceMode.DMR))
    }

    @Test fun analogueBandScanMeetsTheChannelCentres() {
        val b = BAND_PLAN.single { it.nameDe == "PMR446" }
        assertEquals(446_000_000L, b.start)
        assertEquals(446_200_000L, b.end)
        assertEquals(446_006_250L, b.freq)
        assertEquals(ecc(446_006_250, 12_500), Radio.bandChannels(b).map { it.freq })
    }
}
