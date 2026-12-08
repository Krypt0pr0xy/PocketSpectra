// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sat

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** Typing a position for the pass prediction: south and west without a minus key, and the limits. */
class LocationEntryTest {
    @Test fun signButtonFlips() {
        assertEquals("-23.55", flipSign("23.55"))
        assertEquals("23.55", flipSign("-23.55"))
        assertEquals("46,63", flipSign("−46,63"))
    }

    @Test fun parsesBothDecimalMarksAndBothMinuses() {
        assertEquals(-23.55, parseCoordinate("-23,55", 90.0)!!, 1e-9)
        assertEquals(-46.63, parseCoordinate(" −46.63 ", 180.0)!!, 1e-9)
        assertEquals(52.52, parseCoordinate("52.52", 90.0)!!, 1e-9)
    }

    @Test fun refusesOutOfRangeAndJunk() {
        assertNull(parseCoordinate("91", 90.0))
        assertNull(parseCoordinate("-180.5", 180.0))
        assertNull(parseCoordinate("abc", 90.0))
        assertNull(parseCoordinate("NaN", 90.0))
        assertNull(parseCoordinate("", 90.0))
    }
}
