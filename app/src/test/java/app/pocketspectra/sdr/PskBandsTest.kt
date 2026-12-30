// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** PSK31 presets and the tap in the tuning display. */
class PskBandsTest {
    @Test fun presetsPutTheDialOnTheUsualFrequency() {
        for (b in PskBands.HAM) {
            assertEquals(b.dial, TextRunner.dialHz(PskBands.freqOf(b)))
            assertEquals(b, PskBands.bandAt(PskBands.freqOf(b)))
        }
        assertEquals("20 m", PskBands.bandAt(PskSettings().freq)?.band)
        assertNull(PskBands.bandAt(14_100_000))
    }

    @Test fun tapGoesToTheStrongestSignalNearby() {
        val s = FloatArray(120) { 1f }  // 15 Hz per bin, bin 60 starts at 0 Hz
        s[70] = 20f  // 150 to 165 Hz
        s[90] = 30f
        assertEquals(157.5, PskBands.snap(s, 140.0), 0.01)
        assertEquals(157.5, PskBands.snap(s, 185.0), 0.01)
        assertEquals(-300.0, PskBands.snap(s, -300.0), 0.01)  // nothing there: where the finger was
        assertEquals(899.0, PskBands.snap(s, 899.0), 0.01)
        assertEquals(20.0, PskBands.snap(FloatArray(0), 20.0), 0.01)
    }
}
