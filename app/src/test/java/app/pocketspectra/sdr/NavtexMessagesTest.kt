// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** NAVTEX: messages cut out of the running text, repeats merged. */
class NavtexMessagesTest {
    private fun run(t: String, now: Long = 1000): List<NavtexMessage> {
        val f = NavtexFramer()
        return t.map { it.toString() }.flatMap { f.add(it, now, 518_000) } + listOfNotNull(f.lost(518_000))
    }

    @Test fun headerTextAndEnd() {
        val m = run("NOISE\nZCZC SA47\n301130 UTC DEC\nLIGHTBUOY 'E3' UNLIT\nNNNN\n\n\nZCZC LE12\nGALE\nNNNN\n")
        assertEquals(listOf("SA47", "LE12"), m.map { it.id })
        assertEquals("301130 UTC DEC\nLIGHTBUOY 'E3' UNLIT", m[0].text)
        assertTrue(m.all { it.complete && it.errors == 0 })
        assertEquals("Navigationswarnung", m[0].subjectName())
        assertEquals("Wettervorhersage", m[1].subjectName())
    }

    @Test fun damagedStartHeaderAndEnd() {
        // one unreadable letter in ZCZC and NNNN, the number unreadable
        val m = run("ZC*C SB*1\nSTORM W 9\nNN*N\n").single()
        assertEquals("SB??", m.id)
        assertTrue(m.complete)
        // two unreadable letters are no start
        assertEquals(emptyList<NavtexMessage>(), run("Z**C SA01\nTEXT\nNNNN\n"))
    }

    @Test fun lostEndAndNextStart() {
        val m = run("ZCZC SA01\nFIRST*\nZCZC SA02\nSECOND")
        assertEquals(listOf("FIRST*", "SECOND"), m.map { it.text })
        assertTrue(m.none { it.complete })
        assertEquals(1, m[0].errors)
    }

    @Test fun textWithoutHeaderIsNoMessage() {
        assertEquals(emptyList<NavtexMessage>(), run("END OF A MESSAGE\nNNNN\n"))
        assertNull(NavtexFramer().lost(518_000))
    }

    @Test fun repeatsKeepTheBetterCopy() {
        fun msg(time: Long, text: String, complete: Boolean = true, number: String = "47", freq: Long = 518_000) =
            NavtexMessage(time, freq, 'S', 'A', number, text, complete)
        val h = 3_600_000L
        var l = listOf(msg(0, "UNL*T"))
        l = NavtexRunner.merge(l, msg(4 * h, "UNLIT"))
        assertEquals("UNLIT", l.single().text)
        assertEquals(0L, l.single().time)
        l = NavtexRunner.merge(l, msg(8 * h, "UN**T"))
        assertEquals("UNLIT", l.single().text)
        l = NavtexRunner.merge(l, msg(9 * h, "UNL", complete = false))
        assertEquals("UNLIT", l.single().text)
        // another frequency, another number, number 00 and three days later: messages of their own
        assertEquals(2, NavtexRunner.merge(l, msg(9 * h, "X", freq = 490_000)).size)
        assertEquals(2, NavtexRunner.merge(l, msg(9 * h, "X", number = "48")).size)
        assertEquals(2, NavtexRunner.merge(l, msg(80 * h, "X")).size)
        val zero = NavtexRunner.merge(l, msg(9 * h, "X", number = "00"))
        assertEquals(3, NavtexRunner.merge(zero, msg(10 * h, "X", number = "00")).size)
        assertFalse(l.isEmpty())
    }
}
