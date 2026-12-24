// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import java.util.concurrent.TimeUnit
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * At the end of the program nothing waits for the daemon thread of ToolProcess.stop(): the
 * shutdown hook ends the decoders that are still there, also one that does not react to SIGTERM.
 */
class ToolProcessesTest {
    private fun sh(script: String): Process = ProcessBuilder("sh", "-c", script).start().also { ToolProcesses.add(it) }

    @Test fun aLingeringProcessIsEnded() {
        val p = sh("read x")   // blocks like a decoder on its FIFO
        try {
            assertTrue(p.isAlive)
            ToolProcesses.endAll(graceMs = 100, termMs = 2000)
            assertTrue("ended by SIGTERM", p.waitFor(2, TimeUnit.SECONDS))
        } finally { p.destroyForcibly() }
    }

    @Test fun aProcessThatIgnoresSigtermIsKilled() {
        val p = sh("trap '' TERM; echo ready; read x")
        try {
            p.inputStream.bufferedReader().readLine()   // the trap is set
            ToolProcesses.endAll(graceMs = 100, termMs = 300)
            assertTrue("ended by SIGKILL", p.waitFor(2, TimeUnit.SECONDS))
        } finally { p.destroyForcibly() }
    }

    @Test fun aProcessThatEndsInTimeIsNotWaitedFor() {
        val p = sh("exit 0")
        try {
            val t0 = System.nanoTime()
            ToolProcesses.endAll(graceMs = 5000, termMs = 5000)
            assertFalse(p.isAlive)
            assertTrue("no full wait for a process that has ended", System.nanoTime() - t0 < 4_000_000_000L)
        } finally { p.destroyForcibly() }
    }
}
