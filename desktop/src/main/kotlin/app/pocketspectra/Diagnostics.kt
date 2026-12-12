// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.content.Context
import android.content.Intent
import androidx.core.content.FileProvider
import app.pocketspectra.i18n.tr
import app.pocketspectra.sdr.Engine
import app.pocketspectra.sdr.Radio
import java.io.File
import java.io.PrintWriter
import java.io.StringWriter
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Linux: crash log and the error report (system, stick, app log); "share" shows the file. */
object Diagnostics {
    private lateinit var app: Context
    private val crashFile get() = File(app.filesDir, "crash.txt")

    fun install(ctx: Context) {
        app = ctx.applicationContext
        val previous = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { t, e ->
            record("ABSTURZ im Thread ${t.name}", e)
            previous?.uncaughtException(t, e)
        }
    }

    fun record(what: String, e: Throwable) {
        System.err.println("E PocketSpectra: $what: $e")
        runCatching { AppLog.e("$what: $e") }
        runCatching {
            val sw = StringWriter()
            e.printStackTrace(PrintWriter(sw))
            crashFile.appendText("=== ${stamp(System.currentTimeMillis())} $what\n$sw\n")
            if (crashFile.length() > 200_000) crashFile.writeText(crashFile.readText().takeLast(100_000))
        }
    }

    fun unseenAbnormalExit(): String? = null
    fun markExitSeen() {}

    fun buildReport(): File {
        val sb = StringBuilder()
        sb.appendLine("Pocket Spectra Fehlerbericht · ${stamp(System.currentTimeMillis())}")
        sb.appendLine("App: ${BuildInfo.VERSION} (Linux)")
        val os = runCatching { File("/etc/os-release").readLines().firstOrNull { it.startsWith("PRETTY_NAME=") }?.substringAfter('=')?.trim('"') }.getOrNull()
        sb.appendLine("System: ${os ?: System.getProperty("os.name")} · ${System.getProperty("os.arch")} · Java ${System.getProperty("java.version")}")
        sb.appendLine(AppLog.redact("Zustand: ${Radio.device.value} · Funktion ${Radio.function.value}"))
        sb.appendLine("Stick-Anschluss: ${if (Radio.source.value.network) "Netzwerk (rtl_tcp)" else "USB"} · Datenrate: ${Radio.netLink.value ?: "-"}")
        sb.appendLine("Verworfene Samples (Verarbeitung zu langsam): ${runCatching { Engine.overruns() }.getOrDefault(-1)} Byte")
        if (crashFile.exists()) {
            sb.appendLine("\n--- Abstürze")
            sb.appendLine(crashFile.readText().takeLast(30_000))
        }
        sb.appendLine("\n--- Pocket-Spectra-Protokoll (auch frühere Sitzungen)")
        sb.appendLine(AppLog.tail(120_000))
        val dir = File(app.cacheDir, "reports").apply { mkdirs() }
        dir.listFiles()?.forEach { it.delete() }
        val stampName = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        return File(dir, "pocketspectra-bericht-$stampName.txt").apply { writeText(AppLog.redact(sb.toString())) }
    }

    fun share(ctx: Context, f: File) {
        val send = Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_STREAM, FileProvider.getUriForFile(ctx, "", f))
        ctx.startActivity(Intent.createChooser(send, tr("Fehlerbericht teilen")))
    }

    private fun stamp(t: Long) = SimpleDateFormat("dd.MM.yyyy HH:mm:ss", Locale.GERMANY).format(Date(t))
}
