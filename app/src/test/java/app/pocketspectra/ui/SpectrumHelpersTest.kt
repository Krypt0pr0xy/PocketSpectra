// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The spectrum shows the band as the tuner delivers it: the noise floor of the waterfall comes
 * from inside a narrowed tuner filter only, and the stick's DC spike in the centre bins is no
 * signal to snap to.
 */
class SpectrumHelpersTest {
    private val n = 1024

    @Test fun dcBinsAreTheFiveInTheMiddle() {
        assertEquals(listOf(510, 511, 512, 513, 514), (0 until n).filter { isDcBin(it) })
        assertFalse(isDcBin(509))
        assertFalse(isDcBin(515))
    }

    @Test fun passbandBinsLieInsideTheFilter() {
        // no narrowed filter: every bin
        assertEquals(0 to n, passbandBins(0, 1_920_000))
        // 900 kHz filter (half 450 kHz) at 1.92 MS/s: 90 % of the half width, 1875 Hz per bin
        val (a, b) = passbandBins(450_000, 1_920_000)
        val half = (0.9 * 450_000 / 1_920_000 * n).toInt()
        assertEquals(n / 2 - half to n / 2 + half, a to b)
        assertTrue((n / 2 - a) * 1_875.0 < 450_000)
        // a filter wider than the band: all of it; very narrow: at least a tenth of the band
        assertEquals(0 to n, passbandBins(2_000_000, 1_920_000))
        val (c, d) = passbandBins(10_000, 1_920_000)
        assertEquals(n / 10, d - c)
    }

    @Test fun peakNearSkipsTheDcSpike() {
        val span = 1_920_000
        val dataStart = 100_000_000L - span / 2
        val bins = FloatArray(n) { -100f }
        bins[n / 2] = -20f           // the DC spike at the stick centre
        bins[n / 2 + 8] = -60f       // a station 15 kHz above it
        val binHz = span.toDouble() / n
        // tapped right on the centre: the station beside it, not the spike
        val hz = peakNear(100_000_000L, 20_000, dataStart, span, bins, -100f)
        assertEquals(dataStart + ((n / 2 + 8) * binHz).toLong(), hz)
        // only the spike in reach: nothing to snap to
        bins[n / 2 + 8] = -100f
        assertEquals(null, peakNear(100_000_000L, 3_000, dataStart, span, bins, -100f))
    }

    /** A network display shows 240 kHz of the stick's band, in Fokus the carrier: at the full and at the narrow input. */
    @Test fun networkZoomFollowsTheInputRate() {
        assertEquals(8f, networkZoom(1_920_000, 25_000, focus = false))
        assertEquals("a recording made with the narrow input: all of it", 1f, networkZoom(240_000, 12_500, focus = false))
        assertEquals("TETRA in Fokus: 50 kHz of 240 kHz", 4.8f, networkZoom(240_000, 25_000, focus = true), 1e-4f)
        assertEquals("Tetrapol and P25 in Fokus: 25 kHz of 240 kHz", 9.6f, networkZoom(240_000, 12_500, focus = true), 1e-4f)
        assertEquals("during a search in Fokus the stick has the whole band", MAX_ZOOM, networkZoom(1_920_000, 25_000, focus = true))
    }
}
