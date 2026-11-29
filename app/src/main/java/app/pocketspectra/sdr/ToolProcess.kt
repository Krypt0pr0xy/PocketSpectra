// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import android.system.Os
import android.util.Log
import java.io.File
import kotlin.concurrent.thread

/**
 * Runs one of the bundled decoder executables (packaged as lib<name>.so so Android lets us exec it)
 * and feeds it through a named pipe created in the cache directory.
 */
class ToolProcess(private val ctx: Context, private val lib: String) {
    @Volatile private var process: Process? = null

    val isRunning: Boolean get() = process?.isAlive == true

    /** Creates a fresh FIFO and returns its path, or throws. */
    fun makeFifo(name: String): String {
        val f = File(ctx.cacheDir, name)
        f.delete()
        Os.mkfifo(f.absolutePath, 384 /* 0600 */)
        return f.absolutePath
    }

    /** Starts the tool. Returns null on success or an error message. */
    fun start(
        args: List<String>,
        cwd: File = ctx.cacheDir,
        onStdout: (String) -> Unit = {},
        onStderr: (String) -> Unit = { Log.d(lib, it) },
        onExit: () -> Unit = {},
    ): String? {
        stop()
        val exe = File(ctx.applicationInfo.nativeLibraryDir, "lib$lib.so")
        val p = try {
            ProcessBuilder(listOf(exe.absolutePath) + args).directory(cwd).start()
        } catch (e: Exception) {
            return "$lib konnte nicht gestartet werden: ${e.message}"
        }
        process = p
        thread(name = "$lib-out", isDaemon = true) {
            runCatching { p.inputStream.bufferedReader().forEachLine(onStdout) }
            if (process === p) process = null
            onExit()
        }
        thread(name = "$lib-err", isDaemon = true) {
            runCatching { p.errorStream.bufferedReader().forEachLine(onStderr) }
        }
        return null
    }

    /** The caller closes the FIFO first (EOF ends the tool); this kills it if it lingers. */
    fun stop() {
        val p = process ?: return
        process = null
        thread(isDaemon = true) {
            Thread.sleep(1500)
            if (p.isAlive) p.destroy()
        }
    }
}
