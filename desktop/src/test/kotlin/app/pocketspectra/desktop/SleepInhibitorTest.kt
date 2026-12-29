// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull
import kotlin.test.assertTrue

/** The Auto-Recorder's sleep lock: blocks sleep and the lid, ends with the app, and is let go again. */
class SleepInhibitorTest {
    @Test
    fun lockEndsWithTheApp() {
        val c = SleepInhibitor.command(4242)
        assertEquals("systemd-inhibit", c[0])
        assertTrue("--what=sleep:handle-lid-switch" in c)
        assertTrue("--mode=block" in c)
        // the child holding the lock ends when this process does: no lock left behind by a killed app
        assertEquals(listOf("tail", "--pid=4242", "-f", "/dev/null"), c.takeLast(4))
    }

    @Test
    fun holdAndRelease() {
        // where logind refuses (a container, no session), the reason comes back instead of an exception
        val err = SleepInhibitor.hold(true)
        if (err == null) {
            val list = runCatching { ProcessBuilder("systemd-inhibit", "--list", "--no-pager").start().inputStream.bufferedReader().readText() }.getOrDefault("")
            if (list.isNotEmpty()) assertTrue("Pocket Spectra" in list, list)
            // asking twice keeps the one lock
            assertNull(SleepInhibitor.hold(true))
        }
        assertNull(SleepInhibitor.hold(false))
    }
}
