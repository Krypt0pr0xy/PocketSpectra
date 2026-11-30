// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.fax

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.sin
import kotlin.random.Random
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The fax decoder on audio from a small transmitter (USB audio, black 1500 Hz, white 2300 Hz,
 * 120 lines per minute). The full radio path is in the host test tests/fax.
 */
class FaxDecoderTest {
    private val rate = 12_000.0

    /** Builds the audio: level(t) in 0 (black) .. 1 (white) per section, null = silence. */
    private class Tx(val rate: Double, val ppm: Double = 0.0) {
        val out = ArrayList<Float>()
        private var phase = 0.0
        private var t = 0.0  // transmitter time

        fun send(seconds: Double, level: ((Double) -> Double)?) {
            val step = 1 / (rate * (1 + ppm * 1e-6))
            val n = (seconds / step).toInt()
            for (i in 0 until n) {
                val s = i * step
                if (level == null) {
                    out.add(0f)
                } else {
                    phase += 2 * PI * (1500 + 800 * level(s)) / rate
                    out.add((0.5 * sin(phase)).toFloat())
                }
            }
            t += seconds
        }

        fun tone(hz: Double, seconds: Double) = send(seconds) { s -> if (floor(2 * hz * s).toLong() % 2 == 0L) 1.0 else 0.0 }

        /** Lines of a test chart: black margin at 0..10 %, a black bar at 50..52 %, white otherwise. */
        fun chart(lines: Int) = send(lines / 2.0) { s ->
            val x = (s * 2) % 1
            if (x < 0.10 || (x >= 0.50 && x < 0.52)) 0.0 else 1.0
        }

        /** Phasing: black lines with white for the first 5 %. */
        fun phasing(seconds: Double) = send(seconds) { s -> if ((s * 2) % 1 < 0.05) 1.0 else 0.0 }

        fun samples() = out.toFloatArray()
    }

    private fun decode(d: FaxDecoder, audio: FloatArray): List<FaxPicture> {
        val pics = ArrayList<FaxPicture>()
        var i = 0
        while (i < audio.size) {
            val n = minOf(1024, audio.size - i)
            d.process(audio, i, n)
            d.takeFinished()?.let { pics.add(it) }
            i += n
        }
        return pics
    }

    /** Grey value 0..255 at a share of the line width. */
    private fun grey(p: FaxPicture, line: Int, x: Double, phase: Int = 0, slant: Double = 0.0): Int {
        val row = IntArray(p.width())
        p.render(row, line, 1, phase, slant, 1)
        return row[(x * p.width()).toInt()] and 255
    }

    /** Start of the narrow black bar (1..4 % of the line wide, the margin is wider) as a share of the line. */
    private fun bar(p: FaxPicture, line: Int, phase: Int = 0, slant: Double = 0.0): Double {
        val row = IntArray(p.width())
        p.render(row, line, 1, phase, slant, 1)
        val w = row.size
        val dark = BooleanArray(w) { (row[it] and 255) < 128 }
        for (x in 0 until w) {
            if (!dark[x] || dark[(x + w - 1) % w]) continue
            var len = 0
            while (len < w && dark[(x + len) % w]) len++
            if (len in w / 100..w * 4 / 100) return x / w.toDouble()
        }
        return -1.0
    }

    @Test
    fun startTonePhasingPictureStopTone() {
        val tx = Tx(rate)
        tx.send(1.0, null)
        tx.tone(300.0, 5.0)
        tx.phasing(20.0)
        tx.chart(60)
        tx.tone(450.0, 5.0)
        tx.send(2.0, null)
        val d = FaxDecoder(rate)
        val pics = decode(d, tx.samples())
        assertEquals(1, pics.size)
        val p = pics[0]
        assertFalse(p.manual)
        assertEquals(576, p.ioc)
        assertEquals(FaxDecoder.WIDTH, p.width())
        assertTrue("lines ${p.lines(0, 0.0)}", p.lines(0, 0.0) in 58..61)
        assertTrue("offset ${p.offsetHz()}", abs(p.offsetHz()) < 15)
        // the left edge comes from the phasing lines
        assertTrue(grey(p, 20, 0.03) < 60)
        assertTrue(grey(p, 20, 0.30) > 200)
        assertEquals(0.50, bar(p, 20), 0.01)
        assertEquals(FaxDecoder.IDLE, d.state())
    }

    @Test
    fun ioc288IsTakenFromTheStartTone() {
        val tx = Tx(rate)
        tx.tone(675.0, 5.0)
        tx.phasing(20.0)
        tx.chart(60)
        tx.tone(450.0, 5.0)
        val pics = decode(FaxDecoder(rate), tx.samples())
        assertEquals(1, pics.size)
        assertEquals(288, pics[0].ioc)
        assertEquals(FaxDecoder.WIDTH / 2, pics[0].width())
    }

    @Test
    fun startedByHandInTheMiddleTheEdgeIsMovedWhenRendering() {
        val tx = Tx(rate)
        tx.send(0.37, { s -> if ((s * 2 + 0.26) % 1 < 0.10) 0.0 else 1.0 })  // the end of a line
        tx.chart(30)
        val d = FaxDecoder(rate)
        d.startNow()
        assertEquals(FaxDecoder.RECEIVING, d.state())
        assertTrue(decode(d, tx.samples()).isEmpty())
        d.stopNow()
        val p = d.takeFinished()
        assertNotNull(p)
        p!!
        assertTrue(p.manual)
        // reception began 0.37 s = 74 % of a line before a line start: the bar sits at 50 % + 74 % - 100 %
        assertEquals(0.24, bar(p, 10), 0.01)
        val phase = (0.74 * FaxDecoder.WIDTH).toInt()
        assertEquals(0.50, bar(p, 10, phase), 0.01)
        assertTrue(grey(p, 10, 0.03, phase) < 60)
    }

    @Test
    fun clockErrorSlantsThePictureAndTheCorrectionStraightensIt() {
        val tx = Tx(rate, ppm = 300.0)
        tx.tone(300.0, 5.0)
        tx.phasing(20.0)
        tx.chart(120)
        tx.tone(450.0, 5.0)
        val pics = decode(FaxDecoder(rate), tx.samples())
        assertEquals(1, pics.size)
        val p = pics[0]
        val drift = bar(p, 110) - bar(p, 5)
        assertTrue("drift $drift", abs(drift) > 0.025)  // 300 ppm: 0.03 % of a line per line
        assertEquals(0.0, bar(p, 110, 0, 300.0) - bar(p, 5, 0, 300.0), 0.003)
    }

    @Test
    fun tuningErrorIsMeasuredAndTakenOut() {
        val pics = decode(FaxDecoder(rate), shiftedCopy(120.0))
        assertEquals(1, pics.size)
        assertEquals(120.0, pics[0].offsetHz().toDouble(), 15.0)
        assertTrue(grey(pics[0], 15, 0.30) > 200)
        assertTrue(grey(pics[0], 15, 0.03) < 60)
    }

    /** Start tone, phasing, 60 lines and stop tone, every frequency [hz] higher (receiver mistuned). */
    private fun shiftedCopy(hz: Double): FloatArray {
        val out = ArrayList<Float>()
        var ph = 0.0
        fun send(seconds: Double, level: (Double) -> Double) {
            val n = (seconds * rate).toInt()
            for (i in 0 until n) {
                ph += 2 * PI * (1500 + hz + 800 * level(i / rate)) / rate
                out.add((0.5 * sin(ph)).toFloat())
            }
        }
        send(5.0) { s -> if (floor(600 * s).toLong() % 2 == 0L) 1.0 else 0.0 }
        send(20.0) { s -> if ((s * 2) % 1 < 0.05) 1.0 else 0.0 }
        send(30.0) { s -> val x = (s * 2) % 1; if (x < 0.10 || (x >= 0.50 && x < 0.52)) 0.0 else 1.0 }
        send(5.0) { s -> if (floor(900 * s).toLong() % 2 == 0L) 1.0 else 0.0 }
        return out.toFloatArray()
    }

    @Test
    fun noiseAloneStartsNothing() {
        val r = Random(5)
        val audio = FloatArray((120 * rate).toInt()) { (r.nextFloat() - 0.5f) * 0.6f }
        val d = FaxDecoder(rate)
        assertTrue(decode(d, audio).isEmpty())
        assertEquals(FaxDecoder.IDLE, d.state())
        assertNull(d.picture())
    }

    @Test
    fun aStartToneWithoutPictureIsGivenUp() {
        val tx = Tx(rate)
        tx.tone(300.0, 5.0)
        tx.send(60.0, null)
        val d = FaxDecoder(rate)
        assertTrue(decode(d, tx.samples()).isEmpty())
        assertEquals(FaxDecoder.IDLE, d.state())
    }
}
