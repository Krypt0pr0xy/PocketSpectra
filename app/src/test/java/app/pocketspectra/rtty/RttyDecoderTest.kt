// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.rtty

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.PI
import kotlin.math.sin

/**
 * RttyDecoder on audio made here (no receiver; tests/rtty runs the radio path): text, figures,
 * polarity, tuning error, noise and a carrier. The ITA2 codes below are written out from the
 * "International telegraphy alphabet No. 2" table of the Wikipedia article "Baudot code" (code
 * elements 1 to 5 in the order sent, 1 = mark), not taken from the decoder.
 */
class RttyDecoderTest {
    private val letters = mapOf(
        'Q' to "11101", 'W' to "11001", 'E' to "10000", 'R' to "01010", 'T' to "00001", 'Y' to "10101", 'U' to "11100",
        'I' to "01100", 'O' to "00011", 'P' to "01101", 'A' to "11000", 'S' to "10100", 'D' to "10010", 'F' to "10110",
        'G' to "01011", 'H' to "00101", 'J' to "11010", 'K' to "11110", 'L' to "01001", 'Z' to "10001", 'X' to "10111",
        'C' to "01110", 'V' to "01111", 'B' to "10011", 'N' to "00110", 'M' to "00111",
    )
    private val figures = mapOf(
        '1' to "11101", '2' to "11001", '3' to "10000", '4' to "01010", '5' to "00001", '6' to "10101", '7' to "11100",
        '8' to "01100", '9' to "00011", '0' to "01101", '-' to "11000", '\'' to "10100", '!' to "10110", '&' to "01011",
        '(' to "11110", ')' to "01001", '+' to "10001", '/' to "10111", ':' to "01110", '=' to "01111", '?' to "10011",
        ',' to "00110", '.' to "00111",
    )
    private val space = "00100"
    private val lf = "01000"
    private val cr = "00010"
    private val figs = "11011"
    private val ltrs = "11111"

    /** Codes for [text]; with [usos] the sender sends FIGS again after a space, as receivers with "unshift on space" need. */
    private fun encode(text: String, usos: Boolean = true): List<String> {
        val out = mutableListOf(ltrs, ltrs)
        var inFigs = false
        for (ch in text) {
            when {
                ch == ' ' -> { out += space; if (usos) inFigs = false }
                ch == '\n' -> { out += cr; out += lf }
                ch in letters -> { if (inFigs) { out += ltrs; inFigs = false }; out += letters.getValue(ch) }
                else -> { if (!inFigs) { out += figs; inFigs = true }; out += figures.getValue(ch) }
            }
        }
        return out
    }

    /** Continuous-phase FSK at 8 kHz around [center]; mark higher unless [reverse]. */
    private fun audio(codes: List<String>, baud: Double, shift: Double, center: Double = 1000.0, reverse: Boolean = false, rate: Int = 8000): FloatArray {
        val perBit = rate / baud
        val levels = ArrayList<Pair<Boolean, Double>>()  // (mark, duration in bits)
        levels += true to 60.0  // idle mark
        for (c in codes) {
            levels += false to 1.0
            c.forEach { levels += (it == '1') to 1.0 }
            levels += true to 1.5
        }
        levels += true to 30.0
        val total = levels.sumOf { it.second } * perBit
        val out = FloatArray(total.toInt())
        var phase = 0.0
        var t = 0.0
        var i = 0
        for ((mark, dur) in levels) {
            t += dur * perBit
            val f = center + (if (mark != reverse) shift / 2 else -shift / 2)
            while (i < t && i < out.size) {
                phase += 2 * PI * f / rate
                out[i++] = (0.5 * sin(phase)).toFloat()
            }
        }
        return out
    }

    private fun decode(
        x: FloatArray, baud: Double, shift: Double, polarity: Int = RttyDecoder.AUTO, usos: Boolean = true, rate: Int = 8000, center: Double = 1000.0,
    ): Pair<String, RttyDecoder> {
        val d = RttyDecoder(rate.toDouble())
        d.setCenter(center)
        d.configure(baud, shift)
        d.setPolarity(polarity)
        d.setUnshiftOnSpace(usos)
        val sb = StringBuilder()
        var i = 0
        while (i < x.size) {
            val n = minOf(1024, x.size - i)
            d.process(x, i, n)
            sb.append(d.takeText())
            i += n
        }
        return sb.toString() to d
    }

    private val text = "RYRY CQ DE DL0XYZ\nWIND SW 5, BOEN 7-8. 1012 HPA (FALLEND) 3/4 = 0.75? 'OK' +2 !&\n"

    @Test fun amateur45baud170Hz() {
        val (got, d) = decode(audio(encode(text), 45.45, 170.0), 45.45, 170.0)
        assertEquals(text, got)
        assertTrue(!d.reversed())
    }

    @Test fun weather50baud450HzReversedIsFound() {
        val (got, d) = decode(audio(encode(text), 50.0, 450.0, reverse = true), 50.0, 450.0)
        assertEquals(text, got)
        assertTrue("polarity guessed", d.reversed())
    }

    @Test fun fixedPolarity() {
        assertEquals(text, decode(audio(encode(text), 50.0, 450.0, reverse = true), 50.0, 450.0, RttyDecoder.REVERSE).first)
        assertEquals(text, decode(audio(encode(text), 45.45, 170.0), 45.45, 170.0, RttyDecoder.NORMAL).first)
    }

    @Test fun signalOffTuneIsFound() {
        for (off in listOf(-50.0, 40.0)) {
            val (got, d) = decode(audio(encode(text), 45.45, 170.0, center = 1000.0 + off), 45.45, 170.0)
            assertEquals("$off Hz", text, got)
            assertEquals("$off Hz", off, d.offsetHz(), 8.0)
            assertEquals(1000.0 + off + 85, d.markHz(), 8.0)
            assertEquals(1000.0 + off - 85, d.spaceHz(), 8.0)
        }
    }

    @Test fun otherRatesAndShifts() {
        for ((baud, shift) in listOf(75.0 to 850.0, 50.0 to 85.0)) {
            assertEquals("$baud Bd $shift Hz", text, decode(audio(encode(text), baud, shift), baud, shift).first)
        }
    }

    @Test fun anySampleRateAndCentre() {
        assertEquals(text, decode(audio(encode(text), 45.45, 170.0, rate = 48000), 45.45, 170.0, rate = 48000).first)
        val x = audio(encode(text), 50.0, 450.0, center = 2000.0, rate = 44100)
        assertEquals(text, decode(x, 50.0, 450.0, rate = 44100, center = 2000.0).first)
    }

    @Test fun unshiftOnSpace() {
        // a sender that does not repeat FIGS after a space: "12 34" stays in figures only without unshift on space
        val codes = encode("12 34", usos = false)
        assertEquals("12 34", decode(audio(codes, 45.45, 170.0), 45.45, 170.0, usos = false).first)
        assertEquals("12 ER", decode(audio(codes, 45.45, 170.0), 45.45, 170.0, usos = true).first)
    }

    @Test fun noiseAndCarrierGiveNoText() {
        val rnd = java.util.Random(45)
        val noise = FloatArray(8000 * 120) { (0.3 * rnd.nextGaussian()).toFloat() }
        assertEquals("", decode(noise, 45.45, 170.0).first)
        assertEquals("", decode(noise, 50.0, 450.0).first)
        val carrier = FloatArray(8000 * 60) { i -> (0.5 * sin(2 * PI * 1085.0 * i / 8000) + 0.05 * rnd.nextGaussian()).toFloat() }
        assertEquals("", decode(carrier, 45.45, 170.0).first)
    }

    @Test fun tableMatchesIta2() {
        // the decoder's tables against the codes above, all letters and figures
        for ((ch, code) in letters) assertEquals("$ch", ch, RttyDecoder.LTRS[code.reversed().toInt(2)])
        for ((ch, code) in figures) assertEquals("$ch", ch, RttyDecoder.FIGS[code.reversed().toInt(2)])
    }
}
