// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test

/** Text of the Morse decoder as the radio screen keeps it: appended, limited, speed updated. */
class CwStateTest {
    @Test
    fun textIsAppendedAndTheSpeedFollows() {
        var s = CwState(on = true)
        s = s.append("CQ CQ ", 20)
        s = s.append("DE HB9XYZ <KN>", 22)
        assertEquals("CQ CQ DE HB9XYZ <KN>", s.text)
        assertEquals(22, s.wpm)
        assertTrue(s.on)
    }

    @Test
    fun nothingNewKeepsTheState() {
        val s = CwState(on = true, text = "TEST", wpm = 18)
        assertSame(s, s.append("", 18))
        assertEquals(CwState(on = true, text = "TEST", wpm = 0), s.append("", 0))  // the station stopped
    }

    @Test
    fun oldTextIsDroppedAtAWordBoundary() {
        var s = CwState(on = true)
        repeat(500) { s = s.append("PARIS ", 20) }  // 3000 characters
        assertTrue(s.text.length <= CwState.MAX_TEXT)
        assertTrue(s.text.length > CwState.MAX_TEXT - 40)
        assertTrue(s.text.startsWith("PARIS "))
        assertTrue(s.text.endsWith("PARIS "))
    }

    @Test
    fun textWithoutSpacesIsCutAtTheLimit() {
        val s = CwState().append("E".repeat(CwState.MAX_TEXT + 100), 30)
        assertEquals(CwState.MAX_TEXT, s.text.length)
    }
}
