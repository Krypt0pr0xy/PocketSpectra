// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.exp
import kotlin.math.log10
import kotlin.math.pow
import kotlin.math.sqrt

/**
 * The gain control behind a narrowed tuner filter. The tuner's LNA and mixer see the whole band;
 * what the control measures has passed the filter. Strong stations outside the filter overload the
 * front end at a gain where the measured level still looks quiet, so the gain never rises above
 * what a measurement of the whole band allows (the wide-band cap, measured with the filter
 * opened during acquisition). The harness models both readings: the whole band (all stations, the
 * noise of the whole sample rate) and the narrowed one (the stations inside the filter, the noise
 * of its width).
 */
class AutoGainWideBandTest {
    private val gains = listOf(0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254, 280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496)

    private fun erfc(x: Double): Double {
        val t = 1 / (1 + 0.3275911 * x)
        val y = t * (0.254829592 + t * (-0.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429))))
        return y * exp(-x * x)
    }

    /** The engine's reading at [gainTenth] of [noiseDb] plus [signals] at the antenna (0 dB gain = dBFS); ADC floor -55 dBFS. */
    private fun reading(gainTenth: Int, noiseDb: Double, signals: List<Double>): DoubleArray {
        val g = gainTenth / 10.0
        var pow = 10.0.pow((noiseDb + g) / 10) + 10.0.pow(-5.5)
        for (s in signals) pow += 10.0.pow((s + g) / 10)
        return doubleArrayOf(minOf(0.5, erfc(1 / sqrt(pow))), minOf(10 * log10(pow), -1.0), 360_000.0)
    }

    private fun db(pows: List<Double>) = 10 * log10(pows.sumOf { 10.0.pow(it / 10) })

    /**
     * A band: [inside] signals pass the narrowed filter, [outside] only the whole band. Noise -72 dB
     * over the whole sample rate, 4 dB less inside the filter (900 kHz of 2.4 MHz).
     */
    private class Band(val inside: (Long) -> List<Double>, val outside: (Long) -> List<Double>)

    private class Run(val gain: Int, val changes: List<Pair<Long, Int>>, val ag: AutoGain, val wholeAtEnd: Double, val maxWhole: Double)

    /**
     * Runs [band] for [ms] from [startGain]. The tuner filter narrows at [narrowAt] (never: the
     * switch is off) and opens for the measurements the control asks for ([AutoGain.wantsWide]),
     * as Radio does. [maxWhole]: the loudest the whole band read at the gain set, after the first minute.
     */
    private fun run(p: AutoGain.Profile, band: Band, ms: Long, startGain: Int, narrowAt: Long = 0, honourWide: Boolean = true): Run {
        val ag = AutoGain(p).also { it.acquire(0) }
        var gain = AutoGain.nearest(gains, startGain)
        var t = 0L
        val changes = mutableListOf<Pair<Long, Int>>()
        var maxWhole = -200.0
        var wasWide = true
        while (t < ms) {
            t += 150
            val narrowed = t >= narrowAt && !(honourWide && ag.wantsWide)
            if (narrowed != !wasWide) { wasWide = !narrowed; ag.restart(t); continue }  // the width changed: Radio restarts the measurement
            val whole = reading(gain, -72.0, band.inside(t) + band.outside(t))
            val r = if (narrowed) reading(gain, -76.0, band.inside(t)) else whole
            if (t > 60_000) maxWhole = maxOf(maxWhole, whole[1])
            ag.step(r, t, gains, gain, narrowed)?.let { gain = it; changes += t to it }
        }
        return Run(gain, changes, ag, reading(gain, -72.0, band.inside(t) + band.outside(t))[1], maxWhole)
    }

    /** The highest step at which [levelDb] at the antenna stays at or under [dbfs]. */
    private fun stepFor(levelDb: Double, dbfs: Double) = gains.lastOrNull { levelDb + it / 10.0 <= dbfs } ?: gains.first()

    /** UKW: the wanted station (-55 dB) inside the 900 kHz filter, three strong ones (-30/-33/-36 dB) outside it. */
    private val ukw = Band({ listOf(-55.0) }, { listOf(-30.0, -33.0, -36.0) })

    /**
     * The 1.17.1 report: RDS only in the first minutes. The gain must stay where the whole band
     * stays inside the window (at most its upper edge), from any start, also when the filter is
     * narrowed only after the acquisition, and must not jump up a minute or two later.
     */
    @Test
    fun ukwWithStrongNeighboursOutsideTheFilter() {
        val p = AutoGain.ANALOG
        val cap = stepFor(db(listOf(-55.0, -30.0, -33.0, -36.0, -72.0)), p.highDbfs)
        for (start in listOf(300, 150, 207)) for (narrowAt in listOf(0L, 5_000L, 30_000L)) {
            val r = run(p, ukw, 900_000, start, narrowAt)
            val what = "start ${start / 10.0} dB, narrowed at ${narrowAt / 1000} s"
            println("WIDE | UKW $what | end ${r.gain / 10.0} dB | whole band ${"%.1f".format(r.wholeAtEnd)} dBFS | changes ${r.changes}")
            assertTrue("$what: ${r.gain} over the cap $cap", r.gain <= cap)
            assertTrue("$what: whole band at ${r.maxWhole} dBFS", r.maxWhole <= p.highDbfs)
            assertTrue("$what: a jump at 60-100 s: ${r.changes}", r.changes.none { it.first in 60_000..100_000 })
            assertTrue("$what: changes ${r.changes}", r.changes.count { it.first > 60_000 } <= 1)
        }
    }

    /** A strong continuous station inside the window for 15 minutes: the gain does not climb above where acquisition put it. */
    @Test
    fun strongContinuousStationDoesNotClimb() {
        val p = AutoGain.ANALOG
        for (narrowAt in listOf(0L, Long.MAX_VALUE)) {
            val r = run(p, Band({ listOf(-40.0) }, { emptyList() }), 900_000, 300, narrowAt)
            val acquired = r.changes.lastOrNull { it.first < 5_000 }?.second ?: 300
            println("WIDE | strong continuous -40 dB, filter ${if (narrowAt == 0L) "on" else "off"} | acquired ${acquired / 10.0} | end ${r.gain / 10.0} | changes ${r.changes}")
            val sorted = gains.sorted()
            assertTrue("end ${r.gain} against acquired $acquired", sorted.indexOf(r.gain) <= sorted.indexOf(acquired) + 1)
            assertTrue("rises ${r.changes}", r.changes.zipWithNext().count { (a, b) -> b.second > a.second } <= 1)
        }
    }

    /** NFM in Fokus (350 kHz filter): a strong transmitter outside the filter (-35 dB, continuous); the gain stays where it does not overload. */
    @Test
    fun nfmInFokusBesideAStrongSignalOutside() {
        val p = AutoGain.ANALOG
        val band = Band({ t -> if (t % 60_000 < 5_000) listOf(-90.0) else emptyList() }, { listOf(-35.0) })
        val cap = stepFor(db(listOf(-35.0, -72.0)), p.highDbfs)
        for (start in listOf(300, 150)) {
            val r = run(p, band, 900_000, start)
            println("WIDE | NFM Fokus, -35 dB outside, start ${start / 10.0} | end ${r.gain / 10.0} | changes ${r.changes}")
            assertTrue("start $start: ${r.gain} over $cap", r.gain <= cap)
            assertTrue("start $start: whole band ${r.maxWhole}", r.maxWhole <= p.highDbfs)
        }
    }

    /** A quiet band with the filter narrowed: the band's own gain as before (the whole band allows it). */
    @Test
    fun quietBandReachesTheBandsGain() {
        val p = AutoGain.ANALOG
        val narrowed = run(p, Band({ emptyList() }, { emptyList() }), 300_000, 300)
        val off = run(p, Band({ emptyList() }, { emptyList() }), 300_000, 300, narrowAt = Long.MAX_VALUE)
        println("WIDE | quiet band | filter on ${narrowed.gain / 10.0} | filter off ${off.gain / 10.0}")
        // 4 dB less noise behind the filter: the gain is that much higher or at the top
        assertTrue("narrowed ${narrowed.gain} against off ${off.gain}", narrowed.gain >= off.gain)
        assertTrue(narrowed.changes.count { it.first > 60_000 } <= 1)
    }

    /** The filter switched off: the control sees what the front end sees; the cap changes nothing. */
    @Test
    fun filterOffAsBefore() {
        val p = AutoGain.ANALOG
        val a = run(p, ukw, 900_000, 300, narrowAt = Long.MAX_VALUE)
        val b = run(p, ukw, 900_000, 300, narrowAt = Long.MAX_VALUE, honourWide = false)
        assertEquals(b.changes, a.changes)
        assertTrue("whole band ${a.maxWhole}", a.maxWhole <= p.highDbfs)
    }

    /**
     * The cap goes stale when the neighbours go off the air: held under it for a hold, the control
     * measures the whole band again, at most every [AutoGain.CAP_RECHECK_MS], and rises then.
     */
    @Test
    fun capIsRenewedWhenItHolds() {
        val p = AutoGain.ANALOG
        val band = Band({ listOf(-60.0) }, { t -> if (t < 120_000) listOf(-30.0) else emptyList() })
        val r = run(p, band, 3_000_000, 300)
        println("WIDE | neighbour off after 2 min | end ${r.gain / 10.0} | changes ${r.changes}")
        // the station inside the filter is the band's own level now: up to where it reaches the window's lower edge
        val high = stepFor(db(listOf(-60.0, -76.0)), p.lowDbfs)
        assertTrue("end ${r.gain}, expected near $high", r.gain >= high)
        // the first re-measurement (a hold after the acquisition, the neighbour still there) did not
        // raise the cap, so the next waits twice as long: up after about 21 minutes
        val due = 90_000 + 2 * AutoGain.CAP_RECHECK_MS + 120_000
        assertTrue("up within ${due / 1000} s: ${r.changes}", r.changes.any { it.first <= due && it.second >= high })
        // then up step by step (beyond the band's acquired gain), and no more: no measurement of the
        // whole band at the rate of the decisions
        assertTrue("changes ${r.changes}", r.changes.size <= 15 && r.changes.count { it.first > due + 120_000 } == 0)
    }
}
