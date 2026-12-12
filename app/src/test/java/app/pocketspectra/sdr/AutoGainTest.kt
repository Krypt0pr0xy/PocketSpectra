// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.exp
import kotlin.math.log10
import kotlin.math.pow
import kotlin.math.sqrt

/**
 * The gain control as a state machine against a simulated stick: noise and signals at the antenna,
 * the tuner's gain, and what the engine measures from it every 150 ms (RMS in dBFS, share of
 * clipped samples for noise-like signals, RMS compressed under full scale when it clips).
 */
class AutoGainTest {
    /** R820T/R828D (librtlsdr). */
    private val gains = listOf(0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254, 280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496)

    /** E4000 without its negative step: steps of up to 8 dB. */
    private val e4000 = listOf(15, 40, 65, 90, 115, 140, 165, 190, 215, 240, 290, 340, 420)

    /** Complementary error function (Abramowitz/Stegun 7.1.26, error under 1.5e-7). */
    private fun erfc(x: Double): Double {
        val t = 1 / (1 + 0.3275911 * x)
        val y = t * (0.254829592 + t * (-0.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429))))
        return y * exp(-x * x)
    }

    /**
     * What the engine measures with the tuner at [gainTenth]: band noise [noiseDb] and a signal
     * [signalDb] (null: none) at the antenna, the ADC's own floor at -55 dBFS. Gaussian I and Q
     * (power split evenly): a sample clips beyond full scale on its axis.
     */
    private fun reading(gainTenth: Int, noiseDb: Double, signalDb: Double? = null, extraClip: Double = 0.0): DoubleArray {
        val g = gainTenth / 10.0
        var pow = 10.0.pow((noiseDb + g) / 10) + 10.0.pow(-5.5)
        if (signalDb != null) pow += 10.0.pow((signalDb + g) / 10)
        val clip = minOf(0.5, erfc(1 / sqrt(pow)) + extraClip)
        return doubleArrayOf(clip, minOf(10 * log10(pow), -1.0), 360_000.0)
    }

    /** The control and the gain it set, one reading every 150 ms. */
    private class Sim(profile: AutoGain.Profile, val gains: List<Int>, var gain: Int) {
        val ag = AutoGain(profile).also { it.acquire(0) }
        var t = 0L
        val changes = mutableListOf<Pair<Long, Int>>()
        var maxGain = gain
        var lastClip = -1L  // last reading that clipped more than the profile allows

        fun run(ms: Long, level: (t: Long, gain: Int) -> DoubleArray) {
            val end = t + ms
            while (t < end) {
                t += 150
                val r = level(t, gain)
                if (r[0] > ag.profile.clipDown) lastClip = t
                ag.step(r, t, gains, gain)?.let { gain = it; changes += t to it; maxGain = maxOf(maxGain, it) }
            }
        }

        /** Runs until acquisition ends; its duration. */
        fun acquire(level: (t: Long, gain: Int) -> DoubleArray): Long {
            ag.acquire(t)
            val t0 = t
            while (ag.acquiring && t - t0 < 10_000) run(150, level)
            return t - t0
        }

        fun changesAfter(t0: Long) = changes.count { it.first > t0 }
    }

    private fun inWindow(p: AutoGain.Profile, r: DoubleArray) = r[1] in p.lowDbfs..p.highDbfs && r[0] <= p.clipDown

    @Test
    fun everyReceivingFunctionHasAProfile() {
        assertEquals(AutoGain.ADSB, AutoGain.profileFor(Function.ADSB))
        assertEquals(AutoGain.DAB, AutoGain.profileFor(Function.DAB))
        assertEquals(AutoGain.PACKET, AutoGain.profileFor(Function.ISM))
        assertEquals(AutoGain.PACKET, AutoGain.profileFor(Function.AIS))
        assertEquals(AutoGain.DIGITAL, AutoGain.profileFor(Function.TETRA))
        assertEquals(AutoGain.SAT, AutoGain.profileFor(Function.LRPT))
        assertEquals(AutoGain.ANALOG, AutoGain.profileFor(Function.RADIO))
        assertEquals(AutoGain.ANALOG, AutoGain.profileFor(Function.FT8))
        assertNull(AutoGain.profileFor(Function.IDLE))
        for (f in Function.entries) if (f != Function.IDLE) {
            val p = AutoGain.profileFor(f)!!
            assert(p.lowDbfs < p.highDbfs && p.clipUpMax < p.clipDown) { f }
            // a step up waits longer than the pauses of PMR and packets, and longer than a slow decision
            assert(p.holdMs >= 20_000 && p.holdMs > p.settleMs + p.intervalMs) { f }
            // one acquisition round is short against the slow interval
            assert(p.acquireMs * 4 <= p.intervalMs) { f }
        }
    }

    @Test
    fun slowDecision() {
        val p = AutoGain.ADSB
        assertEquals(386, AutoGain.decide(p, 1e-3, -35.0, gains, 402, quiet = true))   // clipping: down
        assertEquals(372, AutoGain.decide(p, 1e-2, -35.0, gains, 402, quiet = true))   // heavy: two steps
        assertEquals(421, AutoGain.decide(p, 0.0, -40.0, gains, 402, quiet = true))    // quiet and low: up
        assertEquals(402, AutoGain.decide(p, 0.0, -40.0, gains, 402, quiet = false))   // a strong moment in the hold: stay
        assertEquals(402, AutoGain.decide(p, 0.0, -40.0, gains, 402, quiet = true, ceiling = 421))  // 42.1 dB clipped before: stay
        assertEquals(386, AutoGain.decide(p, 0.0, -20.0, gains, 402, quiet = false))   // too loud: down
        assertEquals(402, AutoGain.decide(p, 1e-4, -40.0, gains, 402, quiet = true))   // some clipping: no step up
        assertEquals(496, AutoGain.decide(p, 0.0, -60.0, gains, 496, quiet = true))    // at the top
        assertEquals(0, AutoGain.decide(p, 0.5, -1.0, gains, 0, quiet = true))         // at the bottom
    }

    @Test
    fun acquisitionDecision() {
        val p = AutoGain.DAB  // window -23..-16, middle -19.5
        assertEquals(280, AutoGain.acquireStep(p, 0.0, -20.0, -19.5, gains, 280))       // inside: stay
        assertEquals(207, AutoGain.acquireStep(p, 0.0, -14.0, -13.5, gains, 280))       // 5.5 dB too loud: to the middle
        assertEquals(445, AutoGain.acquireStep(p, 0.0, -40.0, -39.5, gains, 280))       // 18 dB too quiet: to -22 at most
        assertEquals(77, AutoGain.acquireStep(p, 0.01, -2.0, -1.0, gains, 280))         // heavy clipping: 20 dB down
        assertEquals(229, AutoGain.acquireStep(p, 5e-4, -18.0, -17.0, gains, 280))      // light clipping: two steps at least
        assertEquals(328, AutoGain.acquireStep(p, 0.0, -30.0, -21.0, gains, 280))       // the loudest moment limits the way up
        assertEquals(280, AutoGain.acquireStep(p, 0.0, -30.0, -15.0, gains, 280))       // a burst over the window: no step up
    }

    /** The engine reading that may hold samples from before a change is dropped; nothing is decided before the window is full. */
    @Test
    fun waitsForAFullWindow() {
        val ag = AutoGain(AutoGain.ANALOG)
        ag.acquire(0)
        assertNull(ag.step(doubleArrayOf(0.0, -60.0, 0.0), 150, gains, 300))     // no samples yet (engine skips the old ones)
        assertNull(ag.step(doubleArrayOf(0.4, -1.0, 1e5), 300, gains, 300))      // first one with samples: dropped
        for (t in 450L..750L step 150) assertNull(ag.step(doubleArrayOf(0.0, -45.0, 1e5), t, gains, 300))
        assertEquals(445, ag.step(doubleArrayOf(0.0, -45.0, 1e5), 900, gains, 300))  // 600 ms measured: up by 14.5 dB at once
        assertTrue(ag.acquiring)  // and measures again
    }

    /** Acquisition: from a weak band (high gain) to a strong one, and back. Bounded and quick. */
    @Test
    fun bandChangeIsFoundWithinSeconds() {
        val p = AutoGain.ANALOG
        // weak to strong: the gain came from a quiet band (49.6 dB), a station clips the ADC hard
        val s = Sim(p, gains, 496)
        val strong = { _: Long, g: Int -> reading(g, -80.0, -50.0) }
        val ms = s.acquire(strong)
        assertTrue("weak -> strong took $ms ms", ms <= 3_000)
        assertTrue("level after acquisition: ${reading(s.gain, -80.0, -50.0).toList()}", inWindow(p, reading(s.gain, -80.0, -50.0)))
        // strong to weak: from there to a band with only noise
        val weak = { _: Long, g: Int -> reading(g, -80.0) }
        val ms2 = s.acquire(weak)
        assertTrue("strong -> weak took $ms2 ms", ms2 <= 3_000)
        assertTrue("gain after acquisition ${s.gain}", s.gain >= 445)
        // and it stays: tracking makes no big move afterwards
        val before = s.gain
        s.run(60_000, weak)
        assertTrue(kotlin.math.abs(s.gain - before) <= 20)
    }

    /** Already right: one measurement, no change. */
    @Test
    fun acquisitionLeavesARightGain() {
        val s = Sim(AutoGain.DIGITAL, gains, 280)
        val ms = s.acquire { _, g -> reading(g, -90.0, -50.0) }  // -22 dBFS: inside -26..-18
        assertTrue(ms <= 1_000)
        assertEquals(0, s.changes.size)
    }

    /** A strong carrier appears while tracking: down within seconds, not one step per interval, and it stays down. */
    @Test
    fun strongCarrierAppearing() {
        val p = AutoGain.ANALOG
        val s = Sim(p, gains, 496)
        s.run(30_000) { _, g -> reading(g, -80.0) }
        val t0 = s.t
        s.run(30_000) { _, g -> reading(g, -80.0, -48.0) }
        assertTrue("still clipping ${s.lastClip - t0} ms after the carrier came", s.lastClip - t0 <= 4_000)
        val down = s.gain
        assertTrue(s.changes.filter { it.first > t0 }.zipWithNext().all { (a, b) -> b.second <= a.second })  // never up meanwhile
        assertTrue(inWindow(p, reading(down, -80.0, -48.0)))
    }

    /** Sustained light clipping: one step down within 2.5 s (the slow decision would need 6.5 s). */
    @Test
    fun sustainedClippingStepsDownPromptly() {
        val p = AutoGain.ANALOG
        val s = Sim(p, gains, 280)
        s.run(20_000) { _, g -> reading(g, -90.0, -50.0) }
        val t0 = s.t
        val g0 = s.gain
        s.run(10_000) { _, g -> reading(g, -90.0, -50.0, extraClip = if (g >= g0) 1e-3 else 0.0) }
        val first = s.changes.first { it.first > t0 }
        assertTrue("first step after ${first.first - t0} ms", first.first - t0 <= 2_500)
        assertTrue(first.second < g0)
    }

    /**
     * AM with deep modulation: syllables raise the block power by up to 3 dB over the carrier,
     * pauses between words drop the modulation, a loud word touches full scale now and then. The
     * gain must not follow any of it.
     */
    @Test
    fun amEnvelopeIsNotFollowed() {
        val p = AutoGain.ANALOG
        val s = Sim(p, gains, 328)
        fun am(t: Long, g: Int): DoubleArray {
            val word = (t / 1_200) % 3 != 2L                         // words of 2.4 s, then 1.2 s pause
            val syllable = word && (t / 150) % 2 == 0L               // about three syllables a second
            val m = if (syllable) 1.0 else if (word) 0.4 else 0.0     // modulation depth
            val carrier = -52.0 + 10 * log10(1 + m * m / 2) + (if (syllable && (t / 1_650) % 2 == 0L) 1.2 else 0.0)
            val loud = syllable && t % 1_950 < 150                   // one block every ~2 s touches full scale
            return reading(g, -95.0, carrier, extraClip = if (loud) 2e-3 else 0.0)
        }
        s.run(3_000) { t, g -> am(t, g) }
        val g0 = s.gain
        val t0 = s.t
        s.run(600_000) { t, g -> am(t, g) }
        assertEquals("gain moves under AM: ${s.changes.filter { it.first > t0 }}", 0, s.changesAfter(t0))
        assertEquals(g0, s.gain)
    }

    /**
     * PMR: 2 s transmissions every 20 s from a near handheld, a quiet band between them. In the
     * pauses the gain must not creep up (the next transmission would start overloaded).
     */
    @Test
    fun noCreepInPmrPauses() {
        val p = AutoGain.ANALOG
        val s = Sim(p, gains, 254)
        fun pmr(t: Long, g: Int) = reading(g, -85.0, if (t % 20_000 < 2_000) -40.0 else null)
        s.run(3_000) { t, g -> pmr(t, g) }
        val g0 = s.gain
        val t0 = s.t
        s.run(600_000) { t, g -> pmr(t, g) }
        assertTrue("gain went up from $g0: ${s.changes}", s.changes.none { it.first > t0 && it.second > g0 })
        assertTrue("transmissions clipped", s.lastClip < 0)
    }

    /** Pauses longer than the hold: up again, slowly, but the gain does not keep moving up and down. */
    @Test
    fun longPausesDoNotPump() {
        val p = AutoGain.PACKET
        val s = Sim(p, gains, 254)
        // own weather sensor: a 0.3 s burst every 90 s that clips above ~45 dB; quiet band
        fun sensor(t: Long, g: Int) = reading(g, -90.0, if (t % 90_000 < 300) -50.0 else null)
        s.run(1_800_000) { t, g -> sensor(t, g) }
        val late = s.changes.filter { it.first > 900_000 }
        assertTrue("still pumping in the second quarter hour: $late", late.size <= 2)
    }

    /**
     * Up only slowly: after a strong signal ends nothing happens during the hold, then at most one
     * step per settle + interval.
     */
    @Test
    fun upIsSlowAndHeld() {
        val p = AutoGain.ANALOG
        val s = Sim(p, gains, 207)
        s.run(10_000) { _, g -> reading(g, -90.0, -40.0) }
        val end = s.t
        s.run(120_000) { _, g -> reading(g, -90.0) }
        val ups = s.changes.filter { it.first > end }
        assertTrue(ups.isNotEmpty())
        assertTrue("first step up ${ups.first().first - end} ms after the signal", ups.first().first - end >= p.holdMs)
        assertTrue(ups.zipWithNext().all { (a, b) -> b.first - a.first >= p.settleMs + p.intervalMs })
    }

    /**
     * A level between two steps: with the E4000's 8 dB step and ADS-B's 5 dB window the noise sits
     * 1 dB under the window at 34 dB and 7 dB over it at 42 dB. The gain must stay, not hunt.
     */
    @Test
    fun noHuntingBetweenTwoSteps() {
        val p = AutoGain.ADSB
        val s = Sim(p, e4000, 340)
        s.run(600_000) { _, g -> reading(g, -66.0) }
        assertEquals("changes: ${s.changes}", 0, s.changes.size)
    }

    /** The level jitters around the window's upper edge: one step down, then rest. */
    @Test
    fun noHuntingAtTheUpperEdge() {
        val p = AutoGain.DIGITAL
        val s = Sim(p, gains, 297)
        s.run(600_000) { t, g -> reading(g, -90.0, -47.8 + if ((t / 150) % 2 == 0L) 0.6 else -0.6) }
        assertTrue("changes: ${s.changes}", s.changes.size <= 1)
    }

    /** DAB+ scan: every channel is acquired on its own within the time the scan waits, from wherever the last one left the gain. */
    @Test
    fun dabScanChannels() {
        val p = AutoGain.DAB
        val s = Sim(p, gains, 166)  // stored low for a strong local ensemble
        val channels = listOf(null, -55.0, null, -85.0, -45.0, null, -70.0)
        for (sig in channels) {
            val ms = s.acquire { _, g -> reading(g, -95.0, sig) }
            assertTrue("channel $sig took $ms ms", ms <= 2_100)
            val r = reading(s.gain, -95.0, sig)
            if (sig == null || sig < -80) assertTrue("empty or weak channel: gain ${s.gain}", s.gain >= 480)
            else assertTrue("ensemble $sig: ${r.toList()}", inWindow(p, r))
        }
    }

    @Test
    fun stepsInsideTheTable() {
        val s = Sim(AutoGain.ANALOG, gains, 496)
        s.acquire { _, g -> reading(g, -20.0) }   // overloaded even at 0 dB
        assertEquals(0, s.gain)
        assertFalse(s.ag.acquiring)
        s.acquire { _, g -> reading(g, -150.0) }  // nothing at all, ADC floor only
        assertEquals(496, s.gain)
    }
}
