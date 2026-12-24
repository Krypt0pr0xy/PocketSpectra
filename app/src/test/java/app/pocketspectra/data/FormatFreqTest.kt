// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.data

import app.pocketspectra.i18n.I18n
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Test

/** The frequency readout of lists and memories shows a frequency as it is, not rounded. */
class FormatFreqTest {
    @After fun german() = I18n.setForTest("de", emptyMap())

    @Test fun asManyDecimalsAsTheFrequencyNeeds() {
        I18n.setForTest("de", emptyMap())
        // MHz from 30 MHz on: whole kHz, 100 Hz, 10 Hz
        assertEquals("145,500 MHz", formatFreq(145_500_000))
        assertEquals("145,5125 MHz", formatFreq(145_512_500))
        // PMR446 channel 1 was shown as "446,0063 MHz", a frequency that does not exist
        assertEquals("446,00625 MHz", formatFreq(446_006_250))
        // kHz below: the CW bands step by 10 Hz, two neighbours must not look the same
        assertEquals("7030 kHz", formatFreq(7_030_000))
        assertEquals("7030,5 kHz", formatFreq(7_030_500))
        assertEquals("7030,01 kHz", formatFreq(7_030_010))
        assertEquals("7030,02 kHz", formatFreq(7_030_020))
    }

    @Test fun decimalMarkOfTheLanguage() {
        I18n.setForTest("en", emptyMap())
        assertEquals("446.00625 MHz", formatFreq(446_006_250))
        assertEquals("7030.01 kHz", formatFreq(7_030_010))
    }
}
