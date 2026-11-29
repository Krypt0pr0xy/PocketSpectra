// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Automatic stick calibration: a stick that needs [PPM] more correction shows every station
 * f * PPM / 1e6 too low (UKW carrier offset from the receiver, DAB correction from welle.io).
 */
class CalibrationTest {
    private val PPM = 30.0

    /** Carrier offset the receiver measures for a station at [station] Hz while tuned to [tuned]. */
    private fun carrier(station: Long, tuned: Long = station, ppm: Double = PPM, noise: Double = 0.0): Float =
        (station - tuned - station * ppm / 1e6 + noise).toFloat()

    @Test
    fun twoUkwStationsGiveTheError() {
        val c = PpmCalibrator()
        repeat(3) { c.addFm(101_700_000, carrier(101_700_000), "SRF 1") }
        assertNull("one station for 6 s is not enough", c.result())
        repeat(3) { i -> c.addFm(94_550_000, carrier(94_550_000, noise = 20.0 * i), "SRF 3") }  // 50 kHz raster
        val r = assertNotNullResult(c)
        assertEquals(PPM, r.deltaPpm, 0.3)
        assertEquals(30, PpmCalibrator.step(r.deltaPpm))
        assertEquals(listOf("SRF 1", "SRF 3"), r.stations.map { it.label })
    }

    @Test
    fun singleUkwStationNeedsLonger() {
        val c = PpmCalibrator()
        repeat(7) { c.addFm(101_700_000, carrier(101_700_000), "SRF 1") }
        assertNull(c.result())
        c.addFm(101_700_000, carrier(101_700_000), "SRF 1")
        assertEquals(PPM, assertNotNullResult(c).deltaPpm, 0.1)
    }

    @Test
    fun tunedBesideTheRasterStillFindsTheStation() {
        val c = PpmCalibrator()
        // tuned 50 kHz too high: the station lies at -50 kHz - error, the raster point is still 101.70
        repeat(8) { c.addFm(101_750_000, carrier(101_700_000, tuned = 101_750_000), "SRF 1") }
        assertEquals(PPM, assertNotNullResult(c).deltaPpm, 0.1)
    }

    @Test
    fun ambiguousOrForeignValuesAreRejected() {
        val c = PpmCalibrator()
        // 25 kHz off: halfway between two raster points
        assertFalse(c.addFm(100_000_000, 25_000f, "?"))
        // outside the UKW band (no raster there)
        assertFalse(c.addFm(145_500_000, -300f, "?"))
        assertFalse(c.addFm(100_000_000, Float.NaN, "?"))
        assertNull(c.result())
    }

    @Test
    fun stationsThatDisagreeGiveNothing() {
        val c = PpmCalibrator()
        repeat(3) { c.addFm(101_700_000, carrier(101_700_000), "A") }
        repeat(3) { c.addFm(94_550_000, carrier(94_550_000, ppm = 33.0), "B") }
        assertNull(c.result())
    }

    @Test
    fun unsteadyValuesAreNotStable() {
        val c = PpmCalibrator()
        val jitter = listOf(0.0, 250.0, -250.0, 300.0, -300.0, 250.0, -250.0, 300.0)  // ±3 ppm
        jitter.forEach { c.addFm(101_700_000, carrier(101_700_000, noise = it), "A") }
        assertTrue(c.stableStations().isEmpty())
        assertNull(c.result())
    }

    @Test
    fun dabEnsembleIsEnoughAndOutweighsUkw() {
        val c = PpmCalibrator()
        val ch12C = 227_360_000L
        val corr = { ppm: Double -> Math.round(-ch12C * ppm / 1e6).toInt() }
        repeat(9) { c.addDab(ch12C, corr(2.0), "DAB 12C") }
        assertNull("10 readings (5 s) needed", c.result())
        c.addDab(ch12C, corr(2.0), "DAB 12C")
        assertEquals(2.0, assertNotNullResult(c).deltaPpm, 0.05)
        // a UKW station 1 ppm off does not move the result: DAB counts three times
        repeat(8) { c.addFm(101_700_000, carrier(101_700_000, ppm = 3.0), "SRF 1") }
        assertEquals(2.0, assertNotNullResult(c).deltaPpm, 0.05)
        assertFalse(c.addDab(ch12C, 50_000, "DAB 12C"))
    }

    @Test
    fun stepRoundsAndIgnoresSmallResidues() {
        assertEquals(0, PpmCalibrator.step(0.5))
        assertEquals(0, PpmCalibrator.step(-0.79))
        assertEquals(1, PpmCalibrator.step(0.8))
        assertEquals(-2, PpmCalibrator.step(-1.6))
    }

    @Test
    fun resetForgetsEverything() {
        val c = PpmCalibrator()
        repeat(8) { c.addFm(101_700_000, carrier(101_700_000), "SRF 1") }
        assertNotNull(c.result())
        c.reset()
        assertNull(c.result())
    }

    private fun assertNotNullResult(c: PpmCalibrator): PpmCalibrator.Result {
        val r = c.result()
        assertNotNull(r)
        return r!!
    }
}
