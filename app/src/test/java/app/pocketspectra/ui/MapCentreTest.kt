// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.data.OwnFix
import org.junit.Assert.assertEquals
import org.junit.Test

/**
 * The own-position button on the maps, as in other map apps: the map moves at once to the last
 * known position, then once more to a current position (one request, only where there is a
 * location service and it is on). Without any position it says where to enter one.
 */
class MapCentreTest {
    private val last = OwnFix(48.14, 11.58, 1200f)
    private val stored = OwnFix(52.52, 13.40)

    @Test fun centresAtOnceOnTheLastKnownAndAsksForACurrentPosition() {
        assertEquals(CentrePlan(last, request = true, hint = MapHint.NONE), planTap(service = true, enabled = true, immediate = last))
    }

    @Test fun withoutAnyPositionStillAsksAndMovesWhenTheFixArrives() {
        assertEquals(CentrePlan(null, request = true, hint = MapHint.NONE), planTap(service = true, enabled = true, immediate = null))
        assertEquals(MapHint.NONE, hintAfterRequest(OwnFix(47.0, 8.0, 30f), hadImmediate = false))
    }

    @Test fun noCurrentFixLeavesTheLastKnownWithAMessage() {
        assertEquals(MapHint.NO_FIX_LAST, hintAfterRequest(null, hadImmediate = true))
        assertEquals(MapHint.NO_POSITION, hintAfterRequest(null, hadImmediate = false))
    }

    @Test fun locationSwitchedOffAsksNothingAndSaysSo() {
        assertEquals(CentrePlan(stored, request = false, hint = MapHint.OFF_LAST), planTap(service = true, enabled = false, immediate = stored))
        assertEquals(CentrePlan(null, request = false, hint = MapHint.OFF_NONE), planTap(service = true, enabled = false, immediate = null))
    }

    @Test fun permissionRefusedFallsBackToTheStoredPosition() {
        assertEquals(CentrePlan(stored, request = false, hint = MapHint.DENIED_LAST), planDenied(stored))
        assertEquals(CentrePlan(null, request = false, hint = MapHint.NO_POSITION), planDenied(null))
    }

    @Test fun linuxUsesTheEnteredPositionOnly() {
        // no location service: no request, no "switched off" message
        assertEquals(CentrePlan(stored, request = false, hint = MapHint.NONE), planTap(service = false, enabled = false, immediate = stored))
        assertEquals(CentrePlan(null, request = false, hint = MapHint.NO_POSITION), planTap(service = false, enabled = false, immediate = null))
    }
}
