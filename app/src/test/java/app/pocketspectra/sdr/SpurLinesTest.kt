// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Test

/** The engine's list of interference lines (five values per line) as the screens get it. */
class SpurLinesTest {
    @Test fun fiveValuesPerLine() {
        val v = doubleArrayOf(
            432_000_000.0, 300.0, -60.0, 0.0, 0.0,   // found automatically, only listed
            145_012_500.0, 2_000.0, -55.0, 1.0, 1.0, // marked by hand, removed
            86_400_000.0, 250.0, -70.0, 0.0, 1.0,    // found automatically, removed (DAB+ outside the ensemble)
        )
        assertEquals(
            listOf(
                Radio.SpurLine(432_000_000.0, 300.0, -60.0, manual = false, filtered = false),
                Radio.SpurLine(145_012_500.0, 2_000.0, -55.0, manual = true, filtered = true),
                Radio.SpurLine(86_400_000.0, 250.0, -70.0, manual = false, filtered = true),
            ),
            parseSpurLines(v),
        )
    }

    @Test fun emptyAndIncompleteLists() {
        assertEquals(emptyList<Radio.SpurLine>(), parseSpurLines(null))
        assertEquals(emptyList<Radio.SpurLine>(), parseSpurLines(DoubleArray(0)))
        // an incomplete group at the end is left out
        assertEquals(1, parseSpurLines(doubleArrayOf(1e8, 300.0, -60.0, 0.0, 0.0, 2e8, 300.0)).size)
    }

    @Test fun linesWithoutAFrequencyAreLeftOut() {
        assertEquals(emptyList<Radio.SpurLine>(), parseSpurLines(doubleArrayOf(0.0, 0.0, 0.0, 0.0, 0.0, Double.NaN, 1.0, 1.0, 1.0, 1.0)))
    }
}
