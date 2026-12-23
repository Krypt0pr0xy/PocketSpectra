// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import org.junit.Assert.assertEquals
import org.junit.Test

/** The handle below a spectrum: a tap on the closed handle always opens it; it never leaves the page. */
class SpectrumSizerTest {
    @Test fun tapOpensToTheStoredHeight() {
        assertEquals(200f, reopenDp(200f, 120))
        assertEquals(200f, reopenDp(200f, 0))
    }

    @Test fun closedWithoutStoredHeightOpensToTheDefault() {
        assertEquals(80f, reopenDp(0f, 80))
        assertEquals(120f, reopenDp(0f, 120))
    }

    /** ADS-B and APRS start closed (default 0): a tap still opens the spectrum. */
    @Test fun closedDefaultOpensToTheDecodersHeight() {
        assertEquals(OPEN_DP.toFloat(), reopenDp(0f, 0))
        assertEquals(OPEN_DP.toFloat(), reopenDp(10f, 0))
    }

    /** A very short window (maxDp below the stored or default height): the tap opens only as far as the window allows. */
    @Test fun neverOpensBeyondTheWindow() {
        assertEquals(80f, reopenDp(0f, 0, maxDp = 80f))
        assertEquals(134f, reopenDp(200f, 120, maxDp = 134f))
        assertEquals(120f, reopenDp(0f, 120, maxDp = 300f))
    }
}
