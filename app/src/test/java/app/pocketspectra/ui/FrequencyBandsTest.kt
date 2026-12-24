// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** The ranges Analog and Digital are sorted by, and when their overview opens. */
class FrequencyBandsTest {
    @After fun reset() { BandNav.analog.value = false; BandNav.digital.value = false }

    @Test fun rangeOfAFrequency() {
        assertEquals(RadioBand.LOW, RadioBand.of(77_500))
        assertEquals(RadioBand.LOW, RadioBand.of(2_999_999))
        assertEquals(RadioBand.HF, RadioBand.of(3_000_000))
        assertEquals(RadioBand.HF, RadioBand.of(27_065_000))
        assertEquals(RadioBand.VHF, RadioBand.of(145_500_000))
        assertEquals(RadioBand.UHF, RadioBand.of(446_006_250))
        assertEquals(RadioBand.L, RadioBand.of(1_090_000_000))
        // "any" is no range of its own
        assertEquals(RadioBand.L, RadioBand.of(1_766_000_000))
    }

    @Test fun everyDecoderOnceAndNoEmptyRange() {
        val groups = decoderGroups(DIGITAL_MODES[0], app.pocketspectra.sdr.Function.VDL2)
        assertEquals(DIGITAL_MODES.map { it.id }.sorted(), groups.flatMap { g -> g.second.map { it.key } }.sorted())
        assertEquals(RadioBand.entries.toList(), groups.map { it.first })
        assertEquals(listOf("ISM"), groups.flatMap { it.second }.filter { it.selected }.map { it.key })
        assertEquals(listOf("VDL2"), groups.flatMap { it.second }.filter { it.running }.map { it.key })
    }

    @Test fun tabTaps() {
        // Digital from another tab: the overview, unless a decoder is receiving
        BandNav.onTab(isAnalog = false, isDigital = true, again = false, decoding = false)
        assertTrue(BandNav.digital.value)
        BandNav.onTab(isAnalog = false, isDigital = true, again = false, decoding = true)
        assertFalse(BandNav.digital.value)
        // second tap: open, close
        BandNav.onTab(isAnalog = false, isDigital = true, again = true, decoding = true)
        assertTrue(BandNav.digital.value)
        BandNav.onTab(isAnalog = false, isDigital = true, again = true, decoding = false)
        assertFalse(BandNav.digital.value)
        // Analog opens with the receiver
        BandNav.onTab(isAnalog = true, isDigital = false, again = false, decoding = false)
        assertFalse(BandNav.analog.value)
        BandNav.onTab(isAnalog = true, isDigital = false, again = true, decoding = false)
        assertTrue(BandNav.analog.value)
        // any other tab closes both
        BandNav.onTab(isAnalog = false, isDigital = false, again = false, decoding = false)
        assertFalse(BandNav.analog.value || BandNav.digital.value)
    }
}
