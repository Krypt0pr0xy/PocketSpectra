// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import org.junit.Assert.assertEquals
import org.junit.Test

/** Which way a chip row scrolls so that the chosen chip lies clear of the soft edges. */
class ScrollRowsTest {
    @Test fun visibleChipStays() = assertEquals(100, scrollFor(150, 250, at = 100, viewport = 400, fade = 20))
    @Test fun cutOnTheRight() = assertEquals(120, scrollFor(400, 500, at = 0, viewport = 400, fade = 20))
    @Test fun cutOnTheLeft() = assertEquals(80, scrollFor(100, 200, at = 150, viewport = 400, fade = 20))
    @Test fun firstChipGoesToTheStart() = assertEquals(0, scrollFor(0, 100, at = 50, viewport = 400, fade = 20))
    @Test fun chipWiderThanTheRowShowsItsStart() = assertEquals(280, scrollFor(300, 900, at = 0, viewport = 400, fade = 20))
    @Test fun notMeasuredYet() = assertEquals(7, scrollFor(300, 900, at = 7, viewport = 0, fade = 20))
}
