// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.sdr.Radio
import org.junit.Assert.assertEquals
import org.junit.Test

/** The mark in the spectrum says what the engine does with a line: filled only while it is removed. */
class SpurShapeTest {
    private fun line(manual: Boolean, filtered: Boolean) = Radio.SpurLine(145_012_500.0, 300.0, -60.0, manual, filtered)

    @Test fun filledOnlyWhileRemoved() {
        assertEquals(SpurShape.REMOVED, spurShape(line(manual = true, filtered = true)))
        // found automatically and removed (DAB+, AIS, ACARS outside the decoder's spectrum)
        assertEquals(SpurShape.REMOVED, spurShape(line(manual = false, filtered = true)))
    }

    @Test fun markedByHandButNotRemovedHasItsOwnShape() {
        // on the station's carrier, a notch that cannot hold the line, more than four in the channel
        assertEquals(SpurShape.MARKED_KEPT, spurShape(line(manual = true, filtered = false)))
    }

    @Test fun foundAutomaticallyAndOnlyReported() {
        assertEquals(SpurShape.FOUND, spurShape(line(manual = false, filtered = false)))
    }

    @Test fun threeDistinctShapes() {
        val all = listOf(true, false).flatMap { m -> listOf(true, false).map { f -> spurShape(line(m, f)) } }.toSet()
        assertEquals(setOf(SpurShape.REMOVED, SpurShape.MARKED_KEPT, SpurShape.FOUND), all)
    }
}
