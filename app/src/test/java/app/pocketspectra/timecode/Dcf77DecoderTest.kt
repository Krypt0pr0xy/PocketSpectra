// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.timecode

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.time.Instant
import java.util.Random
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos

/**
 * The signal side of the DCF77 decoder on a synthetic tone (the receiver path itself is tested by
 * the host test tests/dcf77 through AnalogRx): carrier search with a tuning error, second clock,
 * minute marker, confirmation, the running clock, and no time from noise.
 */
class Dcf77DecoderTest {
    /** [seconds] of keyed 700 Hz + [offsetHz] tone at 48 kHz from second [startSec] of the first of [minutes]. */
    private fun signal(minutes: List<ByteArray>, startSec: Int, seconds: Int, offsetHz: Double, noise: Double, seed: Long = 1): FloatArray {
        val pulses = minutes.flatMap { m -> (0 until 60).map { i -> if (i < 59) m[i].toInt() + 1 else 0 } }.drop(startSec).take(seconds)
        val r = Random(seed)
        val out = FloatArray(pulses.size * 48000)
        val w = 2 * PI * (700 + offsetHz) / 48000
        for (i in out.indices) {
            val p = pulses[i / 48000]
            val t = (i % 48000) / 48000.0
            val a = if ((p == 1 && t < 0.1) || (p == 2 && t < 0.2)) 0.15 else 1.0
            out[i] = (a * cos(w * i) + noise * r.nextGaussian()).toFloat()
        }
        return out
    }

    private fun run(x: FloatArray): Pair<Dcf77Decoder, List<Dcf77Decoder.Decoded>> {
        val d = Dcf77Decoder()
        val got = mutableListOf<Dcf77Decoder.Decoded>()
        var i = 0
        while (i < x.size) {
            val n = minOf(4800, x.size - i)
            d.process(x, i, n)
            got += d.takeMinutes()
            i += n
        }
        return d to got
    }

    @Test fun decodesAndConfirms() {
        // sent during 23:57 ... 00:00 CET: each names the next minute; from 23:57:45 to 00:00:05
        val minutes = listOf(dcf77Bits(2026, 12, 31, 23, 58), dcf77Bits(2026, 12, 31, 23, 59), dcf77Bits(2027, 1, 1, 0, 0), dcf77Bits(2027, 1, 1, 0, 1))
        val (d, got) = run(signal(minutes, 45, 140, offsetHz = -37.0, noise = 0.3))
        assertTrue(abs(d.offsetHz() + 37) < 0.5)
        assertEquals(listOf("2026-12-31 23:59 CET wd4" to false, "2027-01-01 00:00 CET wd5" to true), got.map { it.minute.toString() to it.confirmed })
        // 00:00 begins 15 s + 2 min after the start; the clock counts on from there
        assertEquals(135.0 * 48000, got[1].startSample.toDouble(), 48.0 * 10)
        val end = Instant.parse("2026-12-31T23:00:05Z").toEpochMilli()  // 00:00:05 CET at the last sample
        assertEquals(end.toDouble(), d.timeAtSample(d.samples()).toDouble(), 30.0)
        assertTrue(d.locked())
        assertEquals(0.15, d.lowLevel(), 0.05)
    }

    @Test fun noiseGivesNoTime() {
        val r = Random(3)
        val x = FloatArray(150 * 48000) { r.nextGaussian().toFloat() }
        val (d, got) = run(x)
        assertTrue(got.isEmpty())
        assertNull(d.confirmed())
        assertEquals(Long.MIN_VALUE, d.timeAtSample(d.samples()))
    }
}
