// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

/**
 * Engine lines -> sonde state: climb, speed, course, track and the landing estimate; the type of
 * the sonde, values a type does not send, and a DFM that names itself only after some seconds.
 */
class SondeRunnerTest {
    private val r = SondeRunner(CoroutineScope(Dispatchers.Unconfined))

    @Test fun ascendingNoLanding() {
        r.handle("RS41|T1234567|1000|48.100000|11.500000|12000.0|3.00|-4.00|5.00|9|2.9|1")
        val s = r.sondes.value.single()
        assertEquals(5.0, s.climb!!, 1e-9)
        assertEquals(5.0, s.speed!!, 1e-9)        // 3-4-5 triangle
        assertEquals(143, s.course)                // south-east
        assertNull(s.landing)
    }

    @Test fun descendingLandingStraightOn() {
        // 6000 m at -10 m/s = 600 s; wind 10 m/s to the north -> 6 km north
        r.handle("RS41|S9999999|50|48.000000|11.000000|6000.0|0.00|10.00|-10.00|8|2.7|1")
        val s = r.sondes.value.single()
        assertNotNull(s.landing)
        assertEquals(48.0 + 6000 / 111_320.0, s.landing!!.first, 1e-6)
        assertEquals(11.0, s.landing!!.second, 1e-9)
        assertEquals(10, s.landingMin)
    }

    /** The list keeps 50 sondes; the track of one that left it goes too. */
    @Test fun tracksOfDroppedSondesGo() {
        for (i in 1..60) r.handle("RS41|T$i|1|48.1|11.5|1000.0|0|0|2|9|2.9|1")
        assertEquals(50, r.sondes.value.size)
        assertEquals(r.sondes.value.map { it.serial }.toSet(), r.tracks.value.keys)
    }

    @Test fun statusWithoutPositionKeepsOldPosition() {
        r.handle("RS41|T1|1|48.1|11.5|1000.0|0|0|2|9|2.9|1")
        r.handle("RS41|T1|2|0|0|0|0|0|0||2.9|0")  // GPS block lost: no satellites in this frame
        val s = r.sondes.value.single()
        assertEquals(48.1, s.lat!!, 1e-9)
        assertEquals(2, s.frames)
        assertEquals(1, r.tracks.value["T1"]!!.size)
    }

    @Test fun typeAndValuesNotSent() {
        r.handle("RS41|T1234567|1000|48.1|11.5|12000.0|3|-4|5|9|2.9|1")
        r.handle("M20|305-2-12345|7|-33.9|151.2|28000.0|3.5|-4.25|-5|||1")
        val (m20, rs41) = r.sondes.value
        assertEquals("RS41", rs41.type)
        assertEquals(9, rs41.sats)
        assertEquals(2.9f, rs41.batteryV!!, 1e-6f)
        assertEquals("M20", m20.type)
        assertNull(m20.sats)       // not sent is not "0 satellites"
        assertNull(m20.batteryV)
        assertEquals(28000.0, m20.altM!!, 1e-9)
    }

    @Test fun valueMissingInOneFrameKeepsTheLast() {
        r.handle("DFM09|514835|4|48.1|11.5|1000.0|0|0|2|11|5.3|1")
        r.handle("DFM09|514835|5|48.1|11.5|1005.0|0|0|2|11||1")
        assertEquals(5.3f, r.sondes.value.single().batteryV!!, 1e-6f)
    }

    @Test fun serialWithSpacesIsOneSonde() {
        r.handle("M10|901 2 12345|1|48.1|11.5|12000.0|3.5|-4.25|5|9|5.5|1")
        r.handle("M10|901 2 12345|2|48.1001|11.5|12005.0|3.5|-4.25|5|9|5.5|1")
        r.handle("M10|901 2 12346|1|48.3|11.6|9000.0|0|0|5|8|5.4|1")
        assertEquals(listOf("901 2 12346", "901 2 12345"), r.sondes.value.map { it.serial })
        assertEquals(2, r.sondes.value[1].frames)
        assertEquals(2, r.tracks.value["901 2 12345"]!!.size)
    }

    @Test fun dfmWithoutSerialBecomesTheSondeWhenItNamesItself() {
        // the first seconds: type "DFM", no serial
        for (k in 0 until 4) r.handle("DFM||$k|48.10$k|11.5|${12000 + 5 * k}.0|0|0|5|11||1")
        val unnamed = r.sondes.value.single()
        assertEquals("", unnamed.serial)
        assertEquals("DFM", unnamed.type)
        assertEquals(4, unnamed.frames)
        assertEquals(4, r.tracks.value[""]!!.size)
        // then it names itself: one sonde, with the frames and the track from before
        r.handle("DFM09|514835|4|48.104|11.5|12020.0|0|0|5|11|5.3|1")
        val s = r.sondes.value.single()
        assertEquals("514835", s.serial)
        assertEquals("DFM09", s.type)
        assertEquals(5, s.frames)
        assertEquals(5, r.tracks.value["514835"]!!.size)
        assertNull(r.tracks.value[""])
    }

    @Test fun dfmWithoutSerialDoesNotJoinAnotherTypeOrAnotherFrequency() {
        r.handle("DFM||1|48.1|11.5|12000.0|0|0|5|11||1")
        // an RS41 heard meanwhile is another sonde
        r.handle("RS41|T1234567|1000|48.5|11.9|9000.0|3|-4|5|9|2.9|1")
        assertEquals(2, r.sondes.value.size)
        assertEquals(1, r.sondes.value.first { it.serial == "T1234567" }.frames)
        // the receiver moves on before the DFM named itself: its frames are not given to the next DFM
        r.retuned()
        assertEquals(listOf("T1234567"), r.sondes.value.map { it.serial })
        r.handle("DFM17|23012345|9|47.0|10.0|500.0|0|0|5|12|5.1|1")
        val dfm = r.sondes.value.first()
        assertEquals(1, dfm.frames)
        assertEquals(1, r.tracks.value["23012345"]!!.size)
    }

    @Test fun knownDfmHeardAgainKeepsItsTrack() {
        r.handle("DFM09|514835|4|48.100|11.5|12000.0|0|0|5|11|5.3|1")
        r.retuned()
        // back on its frequency: unnamed again for some seconds, then the same serial
        r.handle("DFM||40|48.140|11.5|12200.0|0|0|5|11||1")
        r.handle("DFM09|514835|41|48.141|11.5|12205.0|0|0|5|11|5.3|1")
        val s = r.sondes.value.single()
        assertEquals(3, s.frames)
        assertEquals(listOf(48.100, 48.140, 48.141), r.tracks.value["514835"]!!.map { it.first })
    }

    @Test fun oldLineWithoutTypeIsIgnored() {
        r.handle("T1234567|1000|48.1|11.5|12000.0|3|-4|5|9|2.9|1")
        assertEquals(0, r.sondes.value.size)
    }
}
