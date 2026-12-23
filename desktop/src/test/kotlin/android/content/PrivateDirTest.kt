// SPDX-License-Identifier: GPL-2.0-or-later
package android.content

import java.io.File
import java.nio.file.Files
import java.nio.file.attribute.PosixFilePermissions
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

class PrivateDirTest {
    private fun mode(d: File) = PosixFilePermissions.toString(Files.getPosixFilePermissions(d.toPath()))

    @Test fun aNewFolderIsClosedForOtherAccounts() {
        val base = Files.createTempDirectory("data").toFile().apply { deleteOnExit() }
        val d = Context.privateDir(File(base, "share/pocketspectra"))
        assertTrue(d.isDirectory)
        assertEquals("rwx------", mode(d))
    }

    /** The folder of an earlier version, made under the usual umask. */
    @Test fun anOpenFolderIsClosed() {
        val d = Files.createTempDirectory("data").toFile().apply { deleteOnExit() }
        Files.setPosixFilePermissions(d.toPath(), PosixFilePermissions.fromString("rwxr-xr-x"))
        File(d, "radio.properties").writeText("a=s:1\n")
        Context.privateDir(d)
        assertEquals("rwx------", mode(d))
        assertEquals("a=s:1\n", File(d, "radio.properties").readText())
    }
}
