// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sat

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** SGP4 against Vallado's reference vectors, plus a plausibility check of the pass prediction. */
class Sgp4Test {
    /** Reference vectors from Vallado's SGP4 verification (SGP4-VER.TLE / tcppver.out), satellite 00005. */
    @Test
    fun valladoReference00005() {
        val tle = Tle(
            "00005",
            "1 00005U 58002B   00179.78495062  .00000023  00000-0  28098-4 0  4753",
            "2 00005  34.2682 348.7242 1859667 331.7664  19.3264 10.82419157413667",
        )
        val sgp = Sgp4(tle)
        val ref = listOf(
            0.0 to doubleArrayOf(7022.46529266, -1400.08296755, 0.03995155, 1.893841015, 6.405893759, 4.534807250),
            360.0 to doubleArrayOf(-7154.03120202, -3783.17682504, -3536.19412294, 4.741887409, -4.151817765, -2.093935425),
            720.0 to doubleArrayOf(-7134.59340119, 6531.68641334, 3260.27186483, -4.113793027, -2.911922039, -2.557327851),
            1080.0 to doubleArrayOf(5568.53901181, 4492.06992591, 3863.87641983, -4.209106476, 5.159719888, 2.744852980),
        )
        for ((t, r) in ref) {
            val s = sgp.propagate(t)
            for (i in 0..2) assertEquals("pos[$i] at $t min", r[i], s[i], 1e-3)       // 1 m
            for (i in 3..5) assertEquals("vel[$i] at $t min", r[i], s[i], 1e-6)       // 1 mm/s
            println("t=%6.0f min  r=(%.5f, %.5f, %.5f) km".format(t, s[0], s[1], s[2]))
        }
    }

    /** Bundled TLEs: plausible NOAA/Meteor/ISS passes over Berlin. */
    @Test
    fun passesOverBerlin() {
        // the app's own six (weather satellites and the ISS); the amateur catalogue is tested apart
        val own = BUILT_IN_SATELLITES.map { it.catalog }.toSet()
        val tles = Tle.parseAll(File("src/main/assets/tle.txt").readText()).filter { it.catalog in own }
        assertEquals(6, tles.size)
        val obs = Observer(52.52, 13.40, 40.0)
        val start = ((tles[0].epochJd - 2440587.5) * 86_400_000).toLong()
        for (tle in tles) {
            val passes = findPasses(tle, obs, start, hours = 24)
            println("${tle.name.padEnd(14)} ${passes.size} Überflüge, max. %.0f°, längster %d min".format(
                passes.maxOfOrNull { it.maxElevation } ?: 0.0, (passes.maxOfOrNull { it.durationSec } ?: 0) / 60))
            assertTrue("${tle.name}: passes", passes.size in 3..12)
            for (p in passes) {
                assertTrue(p.durationSec in 30..1200)
                assertTrue(p.maxElevation in 0.0..90.0)
                // geometry: almost overhead -> distance ~ orbit height; at the horizon ~ 3000 km
                val top = lookAngle(Sgp4(tle), obs, p.tca)
                val rise = lookAngle(Sgp4(tle), obs, p.aos)
                if (p.maxElevation > 80) {
                    println("   ${tle.name}: senkrecht %.0f° → Entfernung %.0f km".format(top.elevation, top.rangeKm))
                    assertTrue(top.rangeKm in 380.0..900.0)
                }
                assertTrue("horizon range ${rise.rangeKm}", rise.rangeKm in 2000.0..3600.0)
                assertTrue(kotlin.math.abs(rise.elevation) < 0.5)
            }
        }
    }

    /** The line checksum: a damaged but parseable line (one digit changed) is left out. */
    @Test fun damagedLinesAreLeftOut() {
        val l1 = "1 00005U 58002B   00179.78495062  .00000023  00000-0  28098-4 0  4753"
        val l2 = "2 00005  34.2682 348.7242 1859667 331.7664  19.3264 10.82419157413667"
        assertTrue(Tle.checksumOk(l1) && Tle.checksumOk(l2))
        assertEquals(1, Tle.parseAll("VANGUARD 1\n$l1\n$l2\n").size)
        val bad = l2.replace("34.2682", "35.2682")
        assertEquals(false, Tle.checksumOk(bad))
        assertEquals(0, Tle.parseAll("VANGUARD 1\n$l1\n$bad\n").size)
    }
}

