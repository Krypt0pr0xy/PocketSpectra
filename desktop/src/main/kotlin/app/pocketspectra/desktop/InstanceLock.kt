// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

import java.io.File
import java.nio.channels.FileChannel
import java.nio.channels.OverlappingFileLockException
import java.nio.file.StandardOpenOption

/**
 * One window per data folder: two windows each held their own copy of the settings and overwrote
 * each other's file, and both used the same pipe names in the cache folder. The lock is on a file
 * in the data folder and ends with the process (also a killed one). The command line does not take
 * it: it has its own profile and cache folder.
 */
internal object InstanceLock {
    private val held = ArrayList<FileChannel>()

    /**
     * False when another window has [dir]. A folder that cannot be locked at all (read-only, a
     * file system without locks) does not keep the app from starting.
     */
    @Synchronized fun take(dir: File): Boolean {
        val ch = runCatching { FileChannel.open(File(dir, "window.lock").toPath(), StandardOpenOption.CREATE, StandardOpenOption.WRITE) }.getOrNull() ?: return true
        val lock = try {
            ch.tryLock()
        } catch (e: OverlappingFileLockException) {
            null   // held by this process
        } catch (e: java.io.IOException) {
            runCatching { ch.close() }
            return true
        }
        if (lock == null) { runCatching { ch.close() }; return false }
        held += ch
        return true
    }

    /** Gives the locks back (tests; otherwise they are held until the process ends). */
    @Synchronized fun release() {
        held.forEach { runCatching { it.close() } }
        held.clear()
    }
}
