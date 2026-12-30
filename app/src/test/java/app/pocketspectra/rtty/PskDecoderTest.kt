// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.rtty

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

/**
 * PskDecoder on audio made here (tests/run_all.sh psk runs the radio path with a transmitter that has
 * its own Varicode table): text, tuning error, baud rates, noise and a carrier give no text.
 */
class PskDecoderTest {
    private fun audio(text: String, baud: Double = 31.25, center: Double = 1000.0, rate: Int = 8000): FloatArray {
        val bits = "0".repeat((3 * baud).toInt()) + text.map { PskDecoder.ASCII[it.code] + "00" }.joinToString("") + "1".repeat(32)
        val signs = bits.runningFold(1.0) { s, b -> if (b == '1') s else -s }
        return FloatArray((bits.length * rate / baud).toInt()) { i ->
            val x = i * baud / rate
            val k = x.toInt()
            val up = 0.5 * (1 - cos(PI * (x - k)))
            (0.5 * (signs[k] * (1 - up) + signs[k + 1] * up) * sin(2 * PI * center * i / rate)).toFloat()
        }
    }

    private fun decode(x: FloatArray, baud: Double = 31.25, rate: Int = 8000): Pair<String, PskDecoder> {
        val d = PskDecoder(rate.toDouble()).apply { configure(baud) }
        val sb = StringBuilder()
        for (i in x.indices step 1024) {
            d.process(x, i, minOf(1024, x.size - i))
            sb.append(d.takeText())
        }
        return sb.toString() to d
    }

    private val text = "CQ CQ de DL0XYZ pse k\r\nThe quick brown fox: 0123456789 (73) = \"QSO\"?\n"
    private val shown = text.replace("\r\n", "\n")

    @Test fun psk31() {
        assertEquals(shown, decode(audio(text)).first)
    }

    @Test fun offTuneIsFound() {
        for (off in listOf(-25.0, 18.0)) {
            val (got, d) = decode(audio(text, center = 1000 + off))
            assertEquals("$off Hz", shown, got)
            assertEquals("$off Hz", off, d.offsetHz(), 3.0)
        }
    }

    @Test fun fasterAndOtherSampleRates() {
        assertEquals(shown, decode(audio(text, baud = 62.5), 62.5).first)
        assertEquals(shown, decode(audio(text, baud = 125.0, rate = 48000), 125.0, rate = 48000).first)
        assertEquals(shown, decode(audio(text, rate = 44100), rate = 44100).first)
    }

    @Test fun noiseAndCarrierGiveNoText() {
        val rnd = java.util.Random(31)
        assertEquals("", decode(FloatArray(8000 * 180) { (0.3 * rnd.nextGaussian()).toFloat() }).first)
        assertEquals("", decode(FloatArray(8000 * 60) { (0.5 * sin(2 * PI * 1003.0 * it / 8000) + 0.05 * rnd.nextGaussian()).toFloat() }).first)
    }

    @Test fun varicode() {
        // spot checks against ITU-R M.2034; no code holds 00, each is there once
        assertEquals(listOf("1", "11", "101", "1111101", "10110111"), listOf(' ', 'e', 't', 'A', '0').map { PskDecoder.ASCII[it.code] })
        assertEquals(128, PskDecoder.ASCII.toSet().size)
        assertTrue(PskDecoder.ASCII.none { "00" in it || !it.startsWith("1") || !it.endsWith("1") })
        for (i in 0..127) assertEquals(i, PskDecoder.character(PskDecoder.ASCII[i].toInt(2)))
        assertEquals(128, PskDecoder.character("1110111101".toInt(2)))
        assertEquals(255, PskDecoder.character("101101011011".toInt(2)))
        assertEquals(-1, PskDecoder.character(0))
        assertEquals(-1, PskDecoder.character(1 shl 13))
    }
}
