// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

import app.pocketspectra.AppLog
import java.util.concurrent.TimeUnit

/**
 * Keeps the computer awake for the Auto-Recorder: a systemd-inhibit lock ("sleep" and the lid
 * switch, mode block) held by a child that ends with this process ("tail --pid"), so a killed app
 * leaves no lock behind. Without systemd (or when logind refuses) the error text is returned.
 */
object SleepInhibitor {
    private var proc: Process? = null

    /** The command that holds the lock while [pid] lives. */
    internal fun command(pid: Long): List<String> = listOf(
        "systemd-inhibit", "--what=sleep:handle-lid-switch", "--who=Pocket Spectra",
        "--why=Auto-Recorder: ein Programm ist geplant", "--mode=block",
        "tail", "--pid=$pid", "-f", "/dev/null",
    )

    @Synchronized
    fun hold(on: Boolean): String? {
        if (!on) {
            proc?.let { it.descendants().forEach { c -> c.destroy() }; it.destroy(); AppLog.i("Ruhezustand wieder erlaubt") }
            proc = null
            return null
        }
        if (proc?.isAlive == true) return null
        val p = try {
            ProcessBuilder(command(ProcessHandle.current().pid())).redirectErrorStream(true).start()
        } catch (e: java.io.IOException) {
            return "systemd-inhibit fehlt"
        }
        // a refused lock ends at once with its reason
        if (p.waitFor(700, TimeUnit.MILLISECONDS)) {
            val why = p.inputStream.bufferedReader().readText().trim().lineSequence().lastOrNull().orEmpty()
            AppLog.w("Wach halten abgelehnt: $why")
            return why.ifEmpty { "systemd-inhibit: ${p.exitValue()}" }
        }
        proc = p
        AppLog.i("Ruhezustand verhindert (Auto-Recorder geplant)")
        return null
    }
}
