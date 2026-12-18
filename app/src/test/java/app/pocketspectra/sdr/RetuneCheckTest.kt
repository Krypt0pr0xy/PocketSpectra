// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.ln
import kotlin.math.log10
import kotlin.math.pow
import kotlin.math.sin
import kotlin.math.sqrt
import kotlin.random.Random

/**
 * The retune check ([retuneCheck], [retuneCentre], [checkWindowLines]) against a synthetic
 * receiver: a scene of lines on the air, lines tied to the stick centre (single and a comb), lines
 * tied to the sample rate, the image of a strong signal, bursts and a carrier that stops. Each look
 * builds the searches' spectrum (4096 bins, mean and maximum of a dwell, floor at -70 dB with the
 * spread of a 120 ms dwell) for the centre and rate the check asked for.
 */
class RetuneCheckTest {
    /** Something the stick shows: its lines (absolute Hz, dB over the floor) in look [i] at [centre] and [rate]; on for [duty] of each dwell. */
    private class Source(val duty: Double = 1.0, val widthHz: Double = 0.0, val lines: (centre: Long, rate: Int, i: Int) -> List<Pair<Double, Double>>)

    private fun air(hz: Double, db: Double, duty: Double = 1.0, on: (Int) -> Boolean = { true }) = Source(duty) { _, _, i -> if (on(i)) listOf(hz to db) else emptyList() }
    /** A modulated carrier on the air ([widthHz] at -10 dB): its bins swing like noise from transform to transform. */
    private fun modulated(hz: Double, db: Double, widthHz: Double) = Source(widthHz = widthHz) { _, _, _ -> listOf(hz to db) }
    private fun centreLocked(offsetHz: Double, db: Double) = Source { c, _, _ -> listOf(c + offsetHz to db) }
    /** A comb tied to the centre: a line every [spacingHz] from the centre out (not on the centre itself). */
    private fun centreComb(spacingHz: Double, db: Double) = Source { c, r, _ -> (1..(r / spacingHz).toInt()).flatMap { listOf(c + it * spacingHz to db, c - it * spacingHz to db) } }
    /** Harmonics of the sample clock on the air: every multiple of the rate in view. */
    private fun rateLocked(db: Double) = Source { c, r, _ -> ((c - r) / r..(c + r) / r).map { it.toDouble() * r to db } }
    /** The image of a signal at [hz] [db] strong, [rejectionDb] down, mirrored about the centre. */
    private fun image(hz: Double, db: Double, rejectionDb: Double) = Source { c, _, _ -> listOf(2.0 * c - hz to db - rejectionDb) }

    /** The receiver: every look is one dwell at (centre, rate); the clock moves [lookMs] per look (retune and dwell over the network). */
    private class Scene(val sources: List<Source>, seed: Int = 1, val lookMs: Long = 700) {
        val rnd = Random(seed)
        val looks = mutableListOf<Pair<Long, Int>>()
        var clock = 0L

        fun now() = clock

        fun look(centre: Long, rate: Int): RetuneLook {
            val i = looks.size
            looks += centre to rate
            clock += lookMs
            return syntheticLook(centre, rate, sources.flatMap { src -> src.lines(centre, rate, i).map { SynthLine(it.first, it.second, src.duty, src.widthHz) } }, rnd)
        }

        fun check(lineHz: Double, centre: Long, rate: Int = 1_920_000, secondRate: Int? = null, budgetMs: Long = RETUNE_BUDGET_MS): RetuneResult =
            runBlocking { retuneCheck(lineHz, centre, rate, { c, r -> look(c, r) }, ::now, secondRate = secondRate, budgetMs = budgetMs) }
    }

    private val c1 = 430_000_000L

    @Test fun lineOnTheAirStays() {
        for ((seed, off) in listOf(-600_000.0, -300_000.0, 170_000.0, 333_000.0, 480_000.0, 640_000.0).withIndex()) {
            val s = Scene(listOf(air(c1 + off, 25.0)), seed)
            val r = s.check(c1 + off, c1)
            assertEquals("$off: ${r.describe()}", RetuneVerdict.STAYS, r.verdict)
            assertEquals(false, r.verdict.artefact)
            assertEquals(c1 + off, r.lineHz, 300.0)
            assertEquals(2, r.looks)
            assertTrue(abs(r.shiftHz) >= RETUNE_MIN_SHIFT_HZ)
        }
    }

    @Test fun lineTiedToTheCentreMoves() {
        for ((seed, off) in listOf(-500_000.0, 250_000.0, 600_000.0).withIndex()) {
            val s = Scene(listOf(centreLocked(off, 22.0), air(c1 + off + 50_000, 20.0)), seed)
            val r = s.check(c1 + off, c1)
            assertEquals("$off: ${r.describe()}", RetuneVerdict.MOVED, r.verdict)
            assertEquals(true, r.verdict.artefact)
            assertEquals(3, r.looks)
            assertEquals("back on the first centre", c1, s.looks.last().first)
        }
    }

    /**
     * A comb tied to the centre (here every quarter and every eighth of the rate, and the crystal's
     * 600 kHz): a shift by a multiple of its spacing would put the next line of the comb on the old
     * frequency. The odd part of the shift keeps it off.
     */
    @Test fun combTiedToTheCentreIsNotFooledByTheShift() {
        for ((seed, spacing) in listOf(480_000.0, 240_000.0, 600_000.0, 120_000.0).withIndex()) {
            val off = if (spacing >= 480_000) spacing else 2 * spacing
            val s = Scene(listOf(centreComb(spacing, 20.0)), seed)
            val r = s.check(c1 + off, c1)
            assertEquals("$spacing: ${r.describe()}", true, r.verdict.artefact)
        }
        // the same comb with a shift that is a multiple of its spacing: looks like it stayed
        val s = Scene(listOf(centreComb(240_000.0, 20.0)))
        val bin = 1_920_000.0 / NativeSdr.SEARCH_BINS
        val first = s.look(c1, 1_920_000)
        val second = s.look(c1 + 960_000, 1_920_000)
        val l1 = lineAt(first.first, first.second, bin, 480_000.0, 1_000.0)
        val l2 = lineAt(second.first, second.second, bin, 480_000.0 - 960_000, 1_000.0)
        assertNotNull(l1)
        assertNotNull("a comb line on the old frequency", l2)
    }

    @Test fun shiftIsOffEveryCombSpacing() {
        for (rate in listOf(1_024_000, 1_200_000, 1_920_000, 2_048_000, 2_400_000, 2_560_000, 2_880_000, 3_200_000)) {
            val lo = SCAN_HOLE_HZ + 10_000
            val hi = scanEdgeHz(rate) - 10_000
            var x = lo
            while (x <= hi) {
                for (sign in listOf(1, -1)) {
                    val off = (sign * x).toDouble()
                    val c2 = retuneCentre(c1, off, rate)
                    assertNotNull("$rate $off", c2)
                    val shift = c2!! - c1
                    val after = off - shift
                    assertTrue("$rate $off: shift $shift", abs(shift) >= RETUNE_MIN_SHIFT_HZ)
                    assertTrue("$rate $off: lands at $after", abs(after) in (SCAN_HOLE_HZ.toDouble())..scanEdgeHz(rate).toDouble())
                    assertTrue("$rate $off: shift $shift on a comb", combDistanceHz(shift, rate) >= RETUNE_ODD_MIN_HZ)
                    assertTrue("$rate $off: on its mirror", abs(after + off) >= 8_000)
                }
                x += 1_000
            }
        }
        // about half the band where it fits
        val c2 = retuneCentre(c1, 300_000.0, 1_920_000)!!
        assertEquals(960_000.0, abs(c2 - c1).toDouble(), 25_000.0)
    }

    @Test fun centreStaysInTheTuningRange() {
        val top = MAX_FREQ_HZ - 200_000
        val c2 = retuneCentre(top, 400_000.0, 1_920_000)!!
        assertTrue(c2 <= MAX_FREQ_HZ)
        assertTrue(abs(400_000.0 - (c2 - top)) in (SCAN_HOLE_HZ.toDouble())..scanEdgeHz(1_920_000).toDouble())
        val low = 27_000_000L
        val c3 = retuneCentre(low, -300_000.0, 1_920_000, minCentreHz = 26_500_000)!!
        assertTrue(c3 >= 26_500_000)
        // out of the usable part: no centre
        assertNull(retuneCentre(c1, 50_000.0, 1_920_000))
        assertNull(retuneCentre(c1, 900_000.0, 1_920_000))
    }

    /** The image of a strong signal below the centre: gone after the retune (its mirror moves out of the window), back on the first centre. */
    @Test fun imageIsGone() {
        val strong = c1 - 320_000.0
        val s = Scene(listOf(air(strong, 55.0), image(strong, 55.0, 35.0)))
        val r = s.check(c1 + 320_000.0, c1)
        assertEquals(r.describe(), RetuneVerdict.GONE, r.verdict)
        assertEquals(true, r.verdict.artefact)
        assertEquals("there, back, and on the second centre once more", 4, r.looks)
        // the strong signal itself stays
        assertEquals(RetuneVerdict.STAYS, Scene(listOf(air(strong, 55.0), image(strong, 55.0, 35.0)), 2).check(strong, c1).verdict)
    }

    /** A harmonic of the sample clock stays when only the centre moves; at a second rate it is gone, and back at the first. */
    @Test fun lineTiedToTheRate() {
        val rate = 2_400_000
        val c = 168_300_000L   // 70 x 2.4 MHz = 168.0 MHz lies 300 kHz below
        val r1 = Scene(listOf(rateLocked(18.0))).check(168_000_000.0, c, rate)
        assertEquals("only the centre moved: ${r1.describe()}", RetuneVerdict.STAYS, r1.verdict)
        val s = Scene(listOf(rateLocked(18.0)), 2)
        val r2 = s.check(168_000_000.0, c, rate, secondRate = 1_920_000)
        assertEquals(r2.describe(), RetuneVerdict.RATE, r2.verdict)
        assertEquals(true, r2.verdict.artefact)
        assertEquals(listOf(rate, rate, 1_920_000, rate), s.looks.map { it.second })
        // a signal on the air stays at both rates (three looks)
        val s3 = Scene(listOf(air(168_000_000.0, 18.0)), 3)
        val r3 = s3.check(168_000_000.0, c, rate, secondRate = 1_920_000)
        assertEquals(r3.describe(), RetuneVerdict.STAYS, r3.verdict)
        assertEquals(3, r3.looks)
    }

    /** Local clocks and the crystal's harmonics are on the air as far as the stick knows: they stay (the line table and the spur filter know them). */
    @Test fun fixedLinesOfLocalElectronicsStay() {
        for ((seed, hz) in listOf(249_990_600.0, 312_488_200.0, 403_200_000.0).withIndex()) {
            val c = (hz - 280_000).toLong()
            val r = Scene(listOf(air(hz, 15.0)), seed).check(hz, c)
            assertEquals(r.describe(), RetuneVerdict.STAYS, r.verdict)
        }
    }

    @Test fun burstsAreNotChecked() {
        val s = Scene(listOf(air(c1 + 300_000.0, 30.0, duty = 0.15)))
        val r = s.check(c1 + 300_000.0, c1)
        assertEquals(r.describe(), RetuneVerdict.BURSTY, r.verdict)
        assertEquals(null, r.verdict.artefact)
        assertEquals(1, r.looks)
        // a steady line as weak as allowed is not taken for a burst
        for (seed in 1..20) assertEquals(RetuneVerdict.STAYS, Scene(listOf(air(c1 + 300_000.0, 11.0)), seed).check(c1 + 300_000.0, c1).verdict)
    }

    @Test fun carrierThatStopsIsNotAnArtefact() {
        val s = Scene(listOf(air(c1 - 400_000.0, 25.0, on = { it == 0 })))
        val r = s.check(c1 - 400_000.0, c1)
        assertEquals(r.describe(), RetuneVerdict.ENDED, r.verdict)
        assertEquals(null, r.verdict.artefact)
        assertEquals(3, r.looks)
    }

    @Test fun levelChangeIsNotDecided() {
        val s = Scene(listOf(Source { _, _, i -> listOf(c1 + 300_000.0 to if (i == 0) 30.0 else 15.0) }))
        val r = s.check(c1 + 300_000.0, c1)
        assertEquals(r.describe(), RetuneVerdict.LEVEL, r.verdict)
        assertEquals(15.0, r.secondLevelDb!!.toDouble(), 2.0)
    }

    @Test fun noLineOrTooWeak() {
        assertEquals(RetuneVerdict.NO_LINE, Scene(emptyList()).check(c1 + 300_000.0, c1).verdict)
        assertEquals(RetuneVerdict.NO_LINE, Scene(listOf(air(c1 + 300_000.0, 8.0))).check(c1 + 300_000.0, c1).verdict)
        // found within the search width around the frequency given
        val r = runBlocking {
            val s = Scene(listOf(air(c1 + 302_000.0, 20.0)))
            retuneCheck(c1 + 300_000.0, c1, 1_920_000, { c, rt -> s.look(c, rt) }, s::now, searchHz = 5_000.0)
        }
        assertEquals(RetuneVerdict.STAYS, r.verdict)
        assertEquals(c1 + 302_000.0, r.lineHz, 300.0)
    }

    @Test fun timeIsBounded() {
        // 700 ms per look, 1 s for the check: the first look, then no time for the second
        val s = Scene(listOf(centreLocked(300_000.0, 25.0)))
        val r = s.check(c1 + 300_000.0, c1, budgetMs = 1_000)
        assertEquals(RetuneVerdict.NOT_MEASURED, r.verdict)
        assertEquals(2, s.looks.size.coerceAtLeast(r.looks))
        assertTrue(r.elapsedMs <= 1_400)
        // a look that hangs (a retune over the network): cancelled when the budget is used up
        val t0 = System.currentTimeMillis()
        val r3 = runBlocking {
            retuneCheck(c1 + 300_000.0, c1, 1_920_000, { _, _ -> kotlinx.coroutines.delay(10_000); null }, System::currentTimeMillis, budgetMs = 300)
        }
        assertEquals(RetuneVerdict.NOT_MEASURED, r3.verdict)
        assertTrue("took ${System.currentTimeMillis() - t0} ms", System.currentTimeMillis() - t0 < 2_000)
        // a look that cannot be measured
        val r2 = runBlocking { retuneCheck(c1 + 300_000.0, c1, 1_920_000, { _, _ -> null }, { 0L }) }
        assertEquals(RetuneVerdict.NOT_MEASURED, r2.verdict)
        assertEquals(1, r2.looks)
    }

    /** A modulated carrier (a Tetrapol control channel, 7 kHz) is continuous, though its bins swing like noise: checked, and it stays. */
    @Test fun modulatedCarrierIsCheckedAndStays() {
        for (seed in 1..5) {
            val s = Scene(listOf(modulated(c1 + 405_000.0, 18.0, 7_000.0)), seed)
            val r = s.check(c1 + 405_000.0, c1)
            assertEquals(r.describe(), RetuneVerdict.STAYS, r.verdict)
        }
        // the same in bursts is not checked
        val b = Scene(listOf(Source(duty = 0.1, widthHz = 0.0) { _, _, _ -> listOf(c1 + 405_000.0 to 30.0) }))
        assertEquals(RetuneVerdict.BURSTY, b.check(c1 + 405_000.0, c1).verdict)
    }

    /**
     * Long bursts (a pager, seconds on and off) that happen to be on in the first centre's looks
     * and off in the second's: a fourth look on the second centre finds them there, so they are
     * not taken for the receiver's.
     */
    @Test fun longBurstsAreNotTakenForTheReceivers() {
        val s = Scene(listOf(air(c1 + 300_000.0, 25.0, on = { it != 1 })))
        val r = s.check(c1 + 300_000.0, c1)
        assertEquals(r.describe(), RetuneVerdict.BURSTY, r.verdict)
        assertEquals(4, r.looks)
        // on for part of the second look only: seen in its maximum
        val p = Scene(listOf(air(c1 + 300_000.0, 25.0, on = { it != 1 }), Source(duty = 0.2) { _, _, i -> if (i == 1) listOf(c1 + 300_000.0 to 25.0) else emptyList() }))
        val r2 = p.check(c1 + 300_000.0, c1)
        assertEquals(r2.describe(), RetuneVerdict.BURSTY, r2.verdict)
        assertEquals(2, r2.looks)
    }

    /**
     * The search flow: one pass over a synthetic band in search windows ([planSearchWindows],
     * [findSignals] with the NFM profile, which keeps lines), each window's steady lines checked
     * ([checkWindowLines]) before they are listed. Listed are the carriers on the air; the lines
     * tied to the centre, the rate-locked line and the image are left out; bursts are listed
     * unchecked; the extra looks stay within [RETUNE_LINES_PER_WINDOW] checks per window.
     */
    @Test fun searchListsOnlyLinesOnTheAir() {
        val rate = 1_920_000
        val from = 430_000_000L
        val to = 434_000_000L
        val onAir = listOf(430_412_500.0, 431_137_500.0, 432_262_500.0, 433_587_500.0)
        val strong = 432_900_000.0
        val scene = Scene(
            onAir.map { air(it, 24.0) } + listOf(
                air(strong, 50.0),
                image(strong, 50.0, 32.0),
                centreLocked(-437_000.0, 20.0),
                air(431_700_000.0, 30.0, duty = 0.15),   // bursts
            ),
        )
        val listed = mutableListOf<Double>()
        val artefacts = mutableListOf<Double>()
        var checks = 0
        val windows = planSearchWindows(from, to, rate)
        for (c in windows) {
            val look = scene.look(c, rate)
            val bin = rate.toDouble() / look.first.size
            val found = findSignals(look.first, look.second, bin, SearchProfile.NFM)
            val checked = runBlocking { checkWindowLines(found, c, rate, look, { cc, rr -> scene.look(cc, rr) }, scene::now) }
            checks += checked.count { it.second != null }
            for ((sig, res) in checked) {
                val hz = c + sig.centreHz
                if (hz !in from.toDouble()..to.toDouble()) continue
                if (res?.verdict?.artefact == true) artefacts += hz else listed += hz
            }
        }
        fun has(list: List<Double>, hz: Double) = list.any { abs(it - hz) <= 2_000 }
        for (f in onAir + strong) assertTrue("$f listed: $listed", has(listed, f))
        assertTrue("the burst is listed unchecked: $listed", has(listed, 431_700_000.0))
        // the image of the strong signal in its window, and every line tied to a centre
        for (c in windows) {
            val tied = c - 437_000.0
            if (tied in from.toDouble()..to.toDouble()) assertTrue("$tied: $listed", !has(listed, tied))
            val img = 2.0 * c - strong
            if (abs(img - c) in SCAN_HOLE_HZ.toDouble()..scanEdgeHz(rate).toDouble() && img in from.toDouble()..to.toDouble()) assertTrue("image $img: $listed", !has(listed, img))
        }
        assertTrue(artefacts.isNotEmpty())
        assertTrue("checks $checks in ${windows.size} windows", checks <= RETUNE_LINES_PER_WINDOW * windows.size)
        println("search over ${(to - from) / 1e6} MHz: ${windows.size} windows, $checks lines checked, ${scene.looks.size - windows.size} extra looks, ${artefacts.size} artefacts left out")
    }
}

/** A line of [syntheticLook]: absolute Hz, dB over the floor, share of the dwell it is on, and its width (0: an unmodulated carrier). */
internal data class SynthLine(val hz: Double, val db: Double, val duty: Double = 1.0, val widthHz: Double = 0.0)

/**
 * One look of the searches' spectrum as the stick would show it at [centre] and [rate]: 4096 bins,
 * floor at -70 dB with the spread of a dwell in the mean (0.6 dB) and the maximum (6.6 dB higher,
 * 1.1 dB spread), the DC spike, and [lines]: unmodulated carriers as a Hann window shows them,
 * modulated signals flat-topped with the maximum of noise over the mean. Lines outside the band are left out.
 */
internal fun syntheticLook(centre: Long, rate: Int, lines: List<SynthLine>, rnd: Random): RetuneLook {
    val n = NativeSdr.SEARCH_BINS
    val floor = -70.0
    val bin = rate.toDouble() / n
    val mean = DoubleArray(n) { 10.0.pow(floor / 10) }
    val max = DoubleArray(n) { 10.0.pow(floor / 10) }
    fun carrier(offsetHz: Double, db: Double, duty: Double) {
        val peak = 10.0.pow((floor + db) / 10)
        for (k in 0 until n) {
            val d = (k - n / 2) - offsetHz / bin
            if (abs(d) > 6) continue
            fun sinc(x: Double) = if (abs(x) < 1e-9) 1.0 else sin(PI * x) / (PI * x)
            // Hann window, scaled so a line centred on a bin reads its level there
            val h = sinc(d) + 0.5 * sinc(d - 1) + 0.5 * sinc(d + 1)
            mean[k] += duty * peak * h * h
            max[k] += peak * h * h
        }
    }
    fun modulated(offsetHz: Double, db: Double, widthHz: Double) {
        // super-Gaussian, -10 dB at widthHz; each bin's maximum over the dwell like noise (+6.5 dB)
        val s = widthHz / 2 / 1.232
        val peak = 10.0.pow((floor + db) / 10)
        for (k in 0 until n) {
            val p = peak * kotlin.math.exp(-(((k - n / 2) * bin - offsetHz) / s).pow(4))
            mean[k] += p
            max[k] += 4.47 * p
        }
    }
    for (l in lines) {
        val off = l.hz - centre
        if (abs(off) >= rate / 2.0 - 4 * bin) continue
        if (l.widthHz > 0) modulated(off, l.db, l.widthHz) else carrier(off, l.db, l.duty)
    }
    carrier(0.0, 25.0, 1.0)  // the stick's DC spike
    fun gauss(): Double {
        val u1 = rnd.nextDouble().coerceAtLeast(1e-12)
        return sqrt(-2 * ln(u1)) * cos(2 * PI * rnd.nextDouble())
    }
    val m = FloatArray(n) { (10 * log10(mean[it]) + 0.6 * gauss()).toFloat() }
    val x = FloatArray(n) { (10 * log10(max[it] + 10.0.pow((floor + 6.6) / 10) - 10.0.pow(floor / 10)) + 1.1 * gauss()).toFloat() }
    return m to x
}
