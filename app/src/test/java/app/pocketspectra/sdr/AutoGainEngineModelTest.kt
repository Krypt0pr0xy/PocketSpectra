// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.log10
import kotlin.math.pow
import kotlin.math.sqrt

/**
 * The gain control against the engine's own 8-bit reading (from the review of #76): what the stick
 * delivers is quantised to 256 levels and the engine reads each sample as (v - 127.5) / 127.5, so
 * there is no zero and the reading cannot go under [AutoGain.ENGINE_FLOOR_DBFS] (-45.12 dBFS);
 * strong signals outside the input appear only as third-order products rising 3 dB per dB of gain.
 * Each constant of the model names its source; none is tuned to make a test pass.
 */
class AutoGainEngineModelTest {
    /** R820T/R828D steps (librtlsdr r82xx tables, `rtlsdr_get_tuner_gains`). */
    private val gains = listOf(0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254, 280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496)

    private fun phi(x: Double): Double = 0.5 * erfcAny(-x / sqrt(2.0))

    /** erfc for any sign (Numerical Recipes erfcc, error under 1.2e-7). */
    private fun erfcAny(x: Double): Double {
        val z = abs(x); val t = 1 / (1 + 0.5 * z)
        val r = t * exp(-z * z - 1.26551223 + t * (1.00002368 + t * (0.37409196 + t * (0.09678418 + t * (-0.18628806 + t * (0.27886807 + t * (-1.13520398 + t * (1.48851587 + t * (-0.82215223 + t * 0.17087277)))))))))
        return if (x >= 0) r else 2 - r
    }

    /**
     * The engine's reading of Gaussian noise of complex power [pDbfs] (dBFS, full scale per complex
     * sample = 1): each axis quantised to the 256 levels of the RTL2832's 8-bit output, read as
     * (v - 127.5) / 127.5 (engine.cpp, the level: no zero bin), clipped at the ends.
     * Returns [clipped share, dBFS, samples] as Engine.takeLevel does.
     */
    private fun engine(pDbfs: Double): DoubleArray {
        val s = sqrt(10.0.pow(pDbfs / 10) * 127.5 * 127.5 / 2)  // per-axis sigma in steps
        var e = 0.0
        var clip = 0.0
        if (s < 1e-6) e = 0.25 else for (k in -128..127) {
            val lo = if (k == -128) -1e9 else k / s
            val hi = if (k == 127) 1e9 else (k + 1) / s
            val pr = phi(hi) - phi(lo)
            e += (k + 0.5) * (k + 0.5) * pr
            if (k == -128 || k == 127) clip += pr
        }
        return doubleArrayOf(clip, 10 * log10(2 * e / (127.5 * 127.5)), 36_000.0)
    }

    private fun sum(vararg db: Double) = 10 * log10(db.sumOf { 10.0.pow(it / 10) })

    /** Uniform quantisation noise of the 8-bit samples, complex (two axes of step²/12): -49.9 dBFS. */
    private val quantDb = 10 * log10(2.0 / 12 / (127.5 * 127.5))

    /** Signal to noise-and-intermodulation of a wanted signal [w] (dB at the antenna) at gain [g]: thermal [n], quantisation, products [im]. */
    private fun sinr(g: Int, w: Double, n: Double, im: (Int) -> Double?) = (w + g / 10.0) - sum(n + g / 10.0, quantDb, im(g) ?: -300.0)
    private fun best(w: Double, n: Double, im: (Int) -> Double?) = gains.maxBy { sinr(it, w, n, im) }

    private class Res(val gain: Int, val band: Int?, val store: Int?, val changes: List<Pair<Long, Int>>)

    private fun run(p: AutoGain.Profile, start: Int, ms: Long, power: (Int) -> Double): Res {
        val ag = AutoGain(p).also { it.acquire(0) }
        var gain = AutoGain.nearest(gains, start)
        var t = 0L
        val ch = mutableListOf<Pair<Long, Int>>()
        while (t < ms) {
            t += 150
            ag.step(engine(power(gain)), t, gains, gain)?.let { gain = it; ch += t to it }
        }
        return Res(gain, ag.bandTenth, ag.storeTenth, ch)
    }

    /** The engine's floor: the reading of nothing, and of noise under half a step, is -45.12 dBFS, as [AutoGain.ENGINE_FLOOR_DBFS] says. */
    @Test
    fun theEnginesFloor() {
        assertEquals(-45.12, AutoGain.ENGINE_FLOOR_DBFS, 0.01)
        for (d in listOf(-90.0, -60.0, -55.0)) assertEquals("$d", AutoGain.ENGINE_FLOOR_DBFS, engine(d)[1], 0.05)
        // and noise a few dB over it reads a little over it, not linearly
        assertTrue(engine(-44.0)[1] in -43.5..-42.5)
    }

    /**
     * A quiet 240 kS/s channel (digital voice) with strong signals outside the input, whose third-
     * order products in the channel read [imAt328] at 32.8 dB and rise 3 dB per dB of gain (the
     * reviewer's scenario i). The control must not climb into them: it ends near the gain with the
     * best signal-to-noise-and-intermodulation, never at the top. Without products it stays within
     * the floor bound (start + 6 dB): there the cost is stated, against the top step's better ratio.
     */
    @Test
    fun quietNarrowChannelWithIntermodulation() {
        val p = AutoGain.DIGITAL_VOICE
        val w = -110.0
        for (nAnt in listOf(-100.0, -90.0)) for (imAt328 in listOf(-70.0, -62.0, -56.0, null)) {
            val im: (Int) -> Double? = { g -> imAt328?.let { it + 3 * (g - 328) / 10.0 } }
            val r = run(p, p.startTenthDb, 600_000) { g -> sum(nAnt + g / 10.0, im(g) ?: -300.0) }
            val b = best(w, nAnt, im)
            val loss = sinr(b, w, nAnt, im) - sinr(r.gain, w, nAnt, im)
            println("ENGINE | (i) noise $nAnt IM@32.8 $imAt328 | end ${r.gain / 10.0} | best ${b / 10.0} | loss ${"%.1f".format(loss)} dB | stored ${r.store?.div(10.0)} | changes ${r.changes}")
            assertTrue("($nAnt, $imAt328): ended at the top ${r.changes}", r.gain < gains.last())
            assertTrue("($nAnt, $imAt328): stored ${r.store}", r.store == null || r.store < gains.last())
            if (imAt328 != null) assertTrue("($nAnt, $imAt328): ${"%.1f".format(loss)} dB worse than the best gain ${b / 10.0}: ${r.changes}", loss <= 6.0)
            else assertTrue("($nAnt): within the floor bound: ${r.gain}", r.gain <= p.startTenthDb + AutoGain.FLOOR_RISE_TENTH)
            assertTrue("($nAnt, $imAt328): changes ${r.changes}", r.changes.count { it.first > 10_000 } <= 1)
        }
    }

    /**
     * Noise that reads 1 to 4 dB over the engine's floor at the start gain (the reviewer's
     * scenario iii): with nothing else the level follows the gain and the control may go up to the
     * best gain (the top); with products rising 3 dB per dB it must stop near their onset.
     */
    @Test
    fun noiseJustOverTheFloor() {
        val p = AutoGain.DIGITAL_VOICE
        val w = -105.0
        for (nAnt in listOf(-80.0, -78.0, -77.0, -76.0)) for (imAt328 in listOf<Double?>(null, -62.0)) {
            val im: (Int) -> Double? = { g -> imAt328?.let { it + 3 * (g - 328) / 10.0 } }
            val r = run(p, p.startTenthDb, 600_000) { g -> sum(nAnt + g / 10.0, im(g) ?: -300.0) }
            val b = best(w, nAnt, im)
            val loss = sinr(b, w, nAnt, im) - sinr(r.gain, w, nAnt, im)
            println("ENGINE | (iii) noise $nAnt reading@32.8 ${"%.2f".format(engine(sum(nAnt + 32.8, im(328) ?: -300.0))[1])} IM $imAt328 | end ${r.gain / 10.0} | best ${b / 10.0} | loss ${"%.1f".format(loss)} dB | changes ${r.changes.take(6)}")
            assertTrue("($nAnt, $imAt328): ${"%.1f".format(loss)} dB worse than the best gain ${b / 10.0}: ${r.changes}", loss <= 6.0)
        }
    }

    /**
     * UKW: strong stations beyond the sampled ±0.96 MHz put products into the channel (the
     * reviewer's scenario ii); no measurement sees them apart from the products. The WFM profile's
     * ceiling (29.7 dB) holds whatever the level says.
     */
    @Test
    fun ukwBeyondTheSampledBand() {
        val p = AutoGain.WFM
        for (w in listOf(-55.0, -65.0)) for (imAt20 in listOf(-80.0, -70.0, -60.0)) {
            val im: (Int) -> Double = { g -> imAt20 + 3 * (g - 200) / 10.0 }
            val r = run(p, 300, 900_000) { g -> sum(-76.0 + g / 10.0, w + g / 10.0, im(g)) }
            println("ENGINE | (ii) wanted $w IM@20 $imAt20 | end ${r.gain / 10.0} | changes ${r.changes}")
            assertTrue("($w, $imAt20): ${r.gain} over the ceiling", r.gain <= p.ceilTenth)
            assertTrue("($w, $imAt20): rises ${r.changes}", r.changes.zipWithNext().count { (a, b) -> b.second > a.second } <= 1)
        }
    }

    /** A start from a stored high gain (1.17.1 stored the top step on digital voice): Radio starts at most at the floor bound; the control goes no higher on the floor. */
    @Test
    fun storedHighGainStart() {
        val p = AutoGain.DIGITAL_VOICE
        // Radio.applyGain: min(stored, start + FLOOR_RISE_TENTH, ceiling)
        val start = minOf(496, p.startTenthDb + AutoGain.FLOOR_RISE_TENTH, p.ceilTenth)
        val r = run(p, start, 300_000) { g -> -100.0 + g / 10.0 }
        assertTrue("end ${r.gain}", r.gain <= p.startTenthDb + AutoGain.FLOOR_RISE_TENTH)
        assertTrue("stored ${r.store}", r.store == null || r.store <= p.startTenthDb + AutoGain.FLOOR_RISE_TENTH)
    }
}
