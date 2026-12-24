// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.ui

import app.pocketspectra.data.MAP_REGIONS
import org.junit.Assert.assertEquals
import org.junit.Test
import java.io.File

/** Where the map draws no offline maps (Linux), the sheet lists only the loaded ones, to delete them. */
class OfflineMapsListTest {
    private val one = MAP_REGIONS.first()
    private val loaded = listOf(File("/maps/${one.id}.map"))

    @Test fun whereTheMapDrawsThemEveryRegionIsOffered() {
        assertEquals(MAP_REGIONS, listedRegions(loaded, drawn = true))
    }

    @Test fun onLinuxOnlyTheLoadedMapIsListed() {
        assertEquals(listOf(one), listedRegions(loaded, drawn = false))
        assertEquals(emptyList<Any>(), listedRegions(emptyList(), drawn = false))
    }
}
