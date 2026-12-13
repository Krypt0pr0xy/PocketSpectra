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

    /** ADS-B starts closed (default 0): a tap still opens the spectrum. */
    @Test fun closedDefaultOpensToTheDecodersHeight() {
        assertEquals(OPEN_DP.toFloat(), reopenDp(0f, 0))
        assertEquals(OPEN_DP.toFloat(), reopenDp(10f, 0))
    }

    /** Scrolling screens (no room given): three quarters of the screen, as before. */
    @Test fun withoutRoomThreeQuartersOfTheScreen() {
        assertEquals(480f, maxSpectrumDp(640, null, 60f))
    }

    /** Digital: the room less the header and the 18 dp handle, at most three quarters of the screen. */
    @Test fun roomBoundsTheSpectrum() {
        assertEquals(400f - 60f - 18f, maxSpectrumDp(640, 400f, 60f))
        assertEquals(480f, maxSpectrumDp(640, 2_000f, 60f))
        // no room at all: the smallest open spectrum, never a negative height
        assertEquals(50f, maxSpectrumDp(360, -40f, 60f))
    }

    /** A height stored in portrait shows clamped in landscape; closed stays closed. */
    @Test fun storedHeightIsClampedWhenShown() {
        assertEquals(150f, shownSpectrumDp(600f, 150f))
        assertEquals(50f, shownSpectrumDp(20f, 150f))
        assertEquals(0f, shownSpectrumDp(0f, 150f))
        assertEquals(120f, shownSpectrumDp(120f, 150f))
    }
}
