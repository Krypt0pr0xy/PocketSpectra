// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

/** Engine lines -> sonde state: climb, speed, course, track and the landing estimate. */
class SondeRunnerTest {
    private val r = SondeRunner(CoroutineScope(Dispatchers.Unconfined))

    @Test fun ascendingNoLanding() {
        r.handle("T1234567|1000|48.100000|11.500000|12000.0|3.00|-4.00|5.00|9|2.9|1")
        val s = r.sondes.value.single()
        assertEquals(5.0, s.climb!!, 1e-9)
        assertEquals(5.0, s.speed!!, 1e-9)        // 3-4-5 triangle
        assertEquals(143, s.course)                // south-east
        assertNull(s.landing)
    }

    @Test fun descendingLandingStraightOn() {
        // 6000 m at -10 m/s = 600 s; wind 10 m/s to the north -> 6 km north
        r.handle("S9999999|50|48.000000|11.000000|6000.0|0.00|10.00|-10.00|8|2.7|1")
        val s = r.sondes.value.single()
        assertNotNull(s.landing)
        assertEquals(48.0 + 6000 / 111_320.0, s.landing!!.first, 1e-6)
        assertEquals(11.0, s.landing!!.second, 1e-9)
        assertEquals(10, s.landingMin)
    }

    @Test fun statusWithoutPositionKeepsOldPosition() {
        r.handle("T1|1|48.1|11.5|1000.0|0|0|2|9|2.9|1")
        r.handle("T1|2|0|0|0|0|0|0|0|2.9|0")
        val s = r.sondes.value.single()
        assertEquals(48.1, s.lat!!, 1e-9)
        assertEquals(2, s.frames)
        assertEquals(1, r.tracks.value["T1"]!!.size)
    }
}
