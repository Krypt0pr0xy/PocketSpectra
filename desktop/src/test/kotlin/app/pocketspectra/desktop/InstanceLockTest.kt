// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

import java.io.File
import java.nio.file.Files
import kotlin.test.AfterTest
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class InstanceLockTest {
    private fun dir() = Files.createTempDirectory("data").toFile().apply { deleteOnExit() }

    @AfterTest fun release() = InstanceLock.release()

    @Test fun aSecondWindowOnTheSameFolderIsRefused() {
        val d = dir()
        assertTrue(InstanceLock.take(d))
        assertFalse(InstanceLock.take(d))
        assertTrue(InstanceLock.take(dir()), "another data folder is another profile")
    }

    @Test fun theLockIsFreeAgainAfterTheWindowEnded() {
        val d = dir()
        assertTrue(InstanceLock.take(d))
        InstanceLock.release()
        assertTrue(InstanceLock.take(d))
    }

    /** A second program on the same folder, as a second window is: it sees the lock and gets it once the first has ended. */
    @Test fun aSecondProcessIsRefusedWhileTheFirstHoldsTheLock() {
        val d = dir()
        fun probe(): String {
            val java = File(System.getProperty("java.home"), "bin/java").path
            val p = ProcessBuilder(java, "-cp", System.getProperty("java.class.path"), "app.pocketspectra.desktop.LockProbe", d.path)
                .redirectErrorStream(true).start()
            return p.inputStream.bufferedReader().readText().trim().also { p.waitFor() }
        }
        assertTrue(InstanceLock.take(d))
        assertEquals("false", probe())
        InstanceLock.release()
        assertEquals("true", probe())
    }

    @Test fun aFolderThatCannotBeLockedDoesNotKeepTheAppFromStarting() {
        assertTrue(InstanceLock.take(File("/nonexistent/pocketspectra")))
    }
}

/** Started by the test as a program of its own: says whether it got the lock of the folder. */
object LockProbe {
    @JvmStatic fun main(args: Array<String>) {
        println(InstanceLock.take(File(args[0])))
    }
}
