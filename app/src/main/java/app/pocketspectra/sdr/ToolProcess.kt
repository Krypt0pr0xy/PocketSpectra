// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import android.content.Context
import android.system.Os
import android.util.Log
import java.io.File
import app.pocketspectra.AppLog
import app.pocketspectra.i18n.tr
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread

/**
 * Runs one of the bundled decoder executables (packaged as lib<name>.so so Android lets us exec it)
 * and feeds it through a named pipe created in the cache directory. Open for stand-ins in tests.
 */
open class ToolProcess(private val ctx: Context, private val lib: String) {
    @Volatile private var process: Process? = null

    open val isRunning: Boolean get() = process?.isAlive == true

    /** Creates a fresh FIFO and returns its path, or throws. */
    open fun makeFifo(name: String): String {
        val f = File(ctx.cacheDir, name)
        f.delete()
        Os.mkfifo(f.absolutePath, 384 /* 0600 */)
        return f.absolutePath
    }

    /**
     * Starts the tool. Returns null on success or an error message. [onExit] gets a message when
     * the tool ended by itself (crashed, could not load, gave up), null after [stop].
     */
    open fun start(
        args: List<String>,
        cwd: File = ctx.cacheDir,
        onStdout: (String) -> Unit = {},
        onStderr: (String) -> Unit = { Log.d(lib, it) },
        onExit: (String?) -> Unit = {},
    ): String? {
        stop()
        val exe = File(ctx.applicationInfo.nativeLibraryDir, "lib$lib.so")
        val p = try {
            ProcessBuilder(listOf(exe.absolutePath) + args).directory(cwd).start()
        } catch (e: Exception) {
            return tr("{0} konnte nicht gestartet werden: {1}", lib, e.message)
        }
        process = p
        ToolProcesses.add(p)
        thread(name = "$lib-out", isDaemon = true) {
            // one line that the handler cannot take must not end the reader: the tool would then
            // block on a full pipe
            runCatching {
                p.inputStream.bufferedReader().forEachLine { line ->
                    runCatching { onStdout(line) }.onFailure { AppLog.w("$lib: Zeile nicht verarbeitet: ${it.message}") }
                }
            }
            val unexpected = process === p
            if (unexpected) process = null
            val code = runCatching { p.waitFor() }.getOrNull()
            ToolProcesses.remove(p)
            if (unexpected) AppLog.w("$lib beendet (Code $code)")
            onExit(if (unexpected) tr("{0} hat sich beendet (Code {1})", lib, code ?: "?") else null)
        }
        thread(name = "$lib-err", isDaemon = true) {
            runCatching {
                p.errorStream.bufferedReader().forEachLine { line -> runCatching { onStderr(line) } }
            }
        }
        return null
    }

    /**
     * Call before closing the FIFO (EOF then ends the tool, and that end is not reported as a
     * crash). Ends the tool if it lingers: SIGTERM
     * after 1.5 s, SIGKILL 1 s later (a tool blocked in open() on a FIFO without a writer does not
     * react to SIGTERM), and waits for it so it does not stay a zombie. That happens in a daemon
     * thread, which the end of the program does not wait for: [ToolProcesses] does it then.
     */
    open fun stop() {
        val p = process ?: return
        process = null
        thread(isDaemon = true) {
            if (!p.waitFor(1500, TimeUnit.MILLISECONDS)) {
                p.destroy()
                if (!p.waitFor(1000, TimeUnit.MILLISECONDS)) {
                    p.destroyForcibly()
                    p.waitFor(2000, TimeUnit.MILLISECONDS)
                }
            }
        }
    }
}

/**
 * The decoder processes that have not ended yet. Where the program ends through exit() (Linux:
 * window closed, SIGTERM, Ctrl+C), nothing waits for the daemon thread of [ToolProcess.stop], and
 * a decoder blocked on its FIFO would stay behind: a shutdown hook ends them the same way.
 */
internal object ToolProcesses {
    private val live = java.util.concurrent.ConcurrentHashMap.newKeySet<Process>()
    private val hooked = java.util.concurrent.atomic.AtomicBoolean()

    fun add(p: Process) {
        // fails when the program is already ending: then nothing is left to do here
        if (hooked.compareAndSet(false, true)) runCatching { Runtime.getRuntime().addShutdownHook(Thread({ endAll() }, "tools-end")) }
        live += p
    }

    fun remove(p: Process) { live -= p }

    /** Waits [graceMs] for the processes to end by themselves (their FIFOs are being closed), then SIGTERM, [termMs] later SIGKILL. */
    fun endAll(graceMs: Long = 1500, termMs: Long = 1000) {
        val all = live.toList()
        fun waitAll(ms: Long) {
            val until = System.nanoTime() + ms * 1_000_000
            for (p in all) runCatching { p.waitFor(maxOf(0L, until - System.nanoTime()), TimeUnit.NANOSECONDS) }
        }
        waitAll(graceMs)
        all.filter { it.isAlive }.forEach { it.destroy() }
        waitAll(termMs)
        all.filter { it.isAlive }.forEach { it.destroyForcibly() }
        live.removeAll { !it.isAlive }
    }
}
