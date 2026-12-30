// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.rtty

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.PI
import kotlin.math.sin

/**
 * NavtexDecoder on audio made here (tests/run_all.sh navtex runs the radio path): text in letters and
 * figures, either polarity, tuning error, one copy of every character lost, noise. The codes are
 * written out from table 1 of Rec. ITU-R M.625-4 (first bit first, B = higher frequency).
 */
class NavtexDecoderTest {
    private val letters = mapOf(
        'A' to "BBBYYYB", 'B' to "YBYYBBB", 'C' to "BYBBBYY", 'D' to "BBYYBYB", 'E' to "YBBYBYB", 'F' to "BBYBBYY", 'G' to "BYBYBBY",
        'H' to "BYYBYBB", 'I' to "BYBBYYB", 'J' to "BBBYBYY", 'K' to "YBBBBYY", 'L' to "BYBYYBB", 'M' to "BYYBBBY", 'N' to "BYYBBYB",
        'O' to "BYYYBBB", 'P' to "BYBBYBY", 'Q' to "YBBBYBY", 'R' to "BYBYBYB", 'S' to "BBYBYYB", 'T' to "YYBYBBB", 'U' to "YBBBYYB",
        'V' to "YYBBBBY", 'W' to "BBBYYBY", 'X' to "YBYBBBY", 'Y' to "BBYBYBY", 'Z' to "BBYYYBB",
    )
    private val figures = mapOf(
        '-' to 'A', '?' to 'B', ':' to 'C', '3' to 'E', '8' to 'I', '(' to 'K', ')' to 'L', '.' to 'M', ',' to 'N', '9' to 'O', '0' to 'P',
        '1' to 'Q', '4' to 'R', '\'' to 'S', '5' to 'T', '7' to 'U', '=' to 'V', '2' to 'W', '/' to 'X', '6' to 'Y', '+' to 'Z',
    )
    private val alpha = "BBBBYYY"
    private val rq = "YBBYYBB"

    /** DX and RX slots; [spoil] replaces a slot (by its number after the phasing). */
    private fun slots(text: String, spoil: (Int, String) -> String = { _, s -> s }): String {
        var figs = false
        val info = ArrayList<String>()
        for (c in text) {
            val want = c in figures
            if (c != ' ' && c != '\n' && want != figs) {
                info += if (want) "YBBYBBY" else "YBYBBYB"
                figs = want
            }
            when (c) {
                ' ' -> info += "YYBBBYB"
                '\n' -> info += listOf("YYYBBBB", "YYBBYBB")
                else -> info += letters.getValue(figures[c] ?: c)
            }
        }
        val dx = info + List(20) { alpha }
        val out = ArrayList<String>()
        for (i in dx.indices) {
            out += dx[i]
            out += if (i < 2) alpha else dx[i - 2]
        }
        return (rq + alpha).repeat(30) + out.mapIndexed(spoil).joinToString("")
    }

    private fun audio(bits: String, center: Double = 1000.0, reverse: Boolean = false, rate: Int = 8000): FloatArray {
        var phase = 0.0
        return FloatArray(bits.length * rate / 100) { i ->
            val up = (bits[i * 100 / rate] == 'B') != reverse
            phase += 2 * PI * (center + if (up) 85 else -85) / rate
            (0.5 * sin(phase)).toFloat()
        }
    }

    private fun decode(x: FloatArray, rate: Int = 8000): Pair<String, NavtexDecoder> {
        val d = NavtexDecoder(rate.toDouble())
        val sb = StringBuilder()
        for (i in x.indices step 1024) {
            d.process(x, i, minOf(1024, x.size - i))
            sb.append(d.takeText())
        }
        return sb.toString() to d
    }

    private val text = "ZCZC SA47\n301130 UTC DEC\nQUICK BROWN FOX JUMPS OVER LAZY DOG 0123456789 -?:().,'=/+\nNNNN\n"

    @Test fun lettersAndFigures() {
        assertEquals(text, decode(audio(slots(text))).first)
        assertEquals(text, decode(audio(slots(text), rate = 48000), 48000).first)
    }

    @Test fun otherWayRoundAndOffTune() {
        val (got, d) = decode(audio(slots(text), reverse = true))
        assertEquals(text, got)
        assertTrue(d.reversed())
        assertEquals(text, decode(audio(slots(text), center = 1060.0)).first)
        assertEquals(text, decode(audio(slots(text), center = 930.0)).first)
    }

    @Test fun oneOfTwoCopiesIsEnough() {
        // one bit wrong in every third slot, never in both copies of a character (they are five slots apart)
        val bad = slots(text) { i, s -> if (i % 15 in listOf(0, 3, 7, 11)) (if (s[2] == 'B') s.replaceRange(2, 3, "Y") else s.replaceRange(2, 3, "B")) else s }
        val got = decode(audio(bad)).first
        assertEquals(text.length, got.length)
        assertEquals(text, got.mapIndexed { i, c -> if (c == NavtexDecoder.ERROR) text[i] else c }.joinToString(""))
    }

    @Test fun noiseGivesNoText() {
        val rnd = java.util.Random(518)
        assertEquals("", decode(FloatArray(8000 * 180) { (0.3 * rnd.nextGaussian()).toFloat() }).first)
        // phasing signals alone neither
        assertEquals("", decode(audio((rq + alpha).repeat(200))).first)
    }
}
