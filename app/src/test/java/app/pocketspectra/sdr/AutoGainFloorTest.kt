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
 * A narrow input (digital voice at 240 kS/s): the receiver's noise lies under what the 8-bit ADC
 * resolves, a quiet channel reads the quantisation floor (-48.1 dBFS in real recordings) at every
 * gain. 1.17.1 took "level under the window" for "more gain helps" and went to the top step, where
 * strong signals outside the input block the front end unseen, and stored it for the next start.
 * Now a step up that does not lift the level is taken back, and no rise goes above it while the
 * channel stays at that floor.
 */
class AutoGainFloorTest {
    private val gains = listOf(0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254, 280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496)
    private val p = AutoGain.DIGITAL_VOICE

    private fun erfc(x: Double): Double {
        val t = 1 / (1 + 0.3275911 * x)
        val y = t * (0.254829592 + t * (-0.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429))))
        return y * exp(-x * x)
    }

    /** The reading at [gainTenth]: noise -100 dB at the antenna (240 kHz), [signal], and the quantisation floor at -48.1 dBFS. */
    private fun reading(gainTenth: Int, signal: Double?): DoubleArray {
        val g = gainTenth / 10.0
        var pow = 10.0.pow((-100.0 + g) / 10) + 10.0.pow(-4.81)
        if (signal != null) pow += 10.0.pow((signal + g) / 10)
        return doubleArrayOf(minOf(0.5, erfc(1 / sqrt(pow))), minOf(10 * log10(pow), -1.0), 36_000.0)
    }

    private class Sim(val ag: AutoGain, var gain: Int) {
        var t = 0L
        val changes = mutableListOf<Pair<Long, Int>>()
        var clipped = 0
        var n = 0
    }

    private fun sim(start: Int) = Sim(AutoGain(p).also { it.acquire(0) }, AutoGain.nearest(gains, start))

    private fun Sim.run(ms: Long, signal: (Long) -> Double?) {
        val end = t + ms
        while (t < end) {
            t += 150
            val r = reading(gain, signal(t))
            n++
            if (r[0] > p.clipDown) clipped++
            ag.step(r, t, gains, gain)?.let { gain = it; changes += t to it }
        }
    }

    /** A quiet channel for 10 minutes: the gain stays within [AutoGain.FLOOR_RISE_TENTH] of the start gain, not the top; nothing pumps. */
    @Test
    fun quietNarrowChannelStaysNearTheStart() {
        val s = sim(p.startTenthDb)
        s.run(600_000) { null }
        println("FLOOR | quiet channel 10 min | end ${s.gain / 10.0} | changes ${s.changes}")
        assertTrue("end ${s.gain}", s.gain in p.startTenthDb - 10..p.startTenthDb + AutoGain.FLOOR_RISE_TENTH)
        assertTrue("band ${s.ag.bandTenth}", s.ag.bandTenth!! < gains.last())
        assertTrue("changes ${s.changes}", s.changes.count { it.first > 10_000 } == 0)
    }

    /**
     * Then a strong repeater keys up (-40 dB, continuous) and later simplex overs (-45 dB, 5 s every
     * 30 s): no clipping run-away, a level the decoder takes (under full scale, over the floor),
     * and what is stored (the band's own gain) is not the top step.
     */
    @Test
    fun strongCarrierOnAQuietChannel() {
        for ((level, signal) in listOf<Pair<Double, (Long) -> Double?>>(-40.0 to { t -> if (t > 120_000) -40.0 else null }, -45.0 to { t -> if (t > 120_000 && t % 30_000 < 5_000) -45.0 else null })) {
            val s = sim(p.startTenthDb)
            s.run(900_000, signal)
            val r = reading(s.gain, level)
            println("FLOOR | channel with a strong signal | end ${s.gain / 10.0} | band ${s.ag.bandTenth!! / 10.0} | clipped ${s.clipped}/${s.n} | changes ${s.changes}")
            assertTrue("clipped ${s.clipped} of ${s.n}", s.clipped.toDouble() / s.n <= 0.005)
            assertTrue("level ${r.toList()}", r[1] < AutoGain.FIT_DBFS && r[1] > -48.0)
            assertTrue("stored ${s.ag.bandTenth}", s.ag.bandTenth!! < gains.last())
            assertTrue("changes ${s.changes}", s.changes.size <= 6)
        }
    }

    /** Upgrading from 1.17.1 with 49.6 dB stored: the stored values are no longer read (Prefs key "autoGain2_"), Radio starts at most 6 dB over the profile's start; started at the top, the control cannot tell and does not store it. */
    @Test
    fun fromTheTopStep() {
        val s = sim(496)
        s.run(300_000) { null }
        println("FLOOR | quiet channel from 49.6 dB | end ${s.gain / 10.0} | changes ${s.changes}")
        // nothing tells the control that 49.6 dB is useless here (it cannot step up to see the floor);
        // it stays, which is why the stored values of 1.17.1 are not read again
        assertEquals(496, s.ag.bandTenth)
        // but such a gain, never shown to help, is not stored for the next start
        assertEquals(null, s.ag.storeTenth)
    }

    /** At 2.4 MS/s the noise lies over the floor and follows the gain: the band's own gain as before (the top step on a quiet band). */
    @Test
    fun noiseOverTheFloorStillGetsTheGain() {
        val ag = AutoGain(AutoGain.ANALOG).also { it.acquire(0) }
        var gain = 300
        var t = 0L
        while (t < 60_000) {
            t += 150
            val g = gain / 10.0
            val pow = 10.0.pow((-80.0 + g) / 10) + 10.0.pow(-5.5)
            ag.step(doubleArrayOf(0.0, 10 * log10(pow), 360_000.0), t, gains, gain)?.let { gain = it }
        }
        assertEquals(496, gain)
        assertEquals(Int.MAX_VALUE, ag.floorTenth)
    }
}
