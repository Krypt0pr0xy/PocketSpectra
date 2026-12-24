// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import app.pocketspectra.i18n.I18n
import app.pocketspectra.i18n.tr

import android.annotation.SuppressLint
import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.content.Context
import android.content.Intent
import android.hardware.usb.UsbManager
import android.os.Build
import android.util.Log
import androidx.core.content.FileProvider
import app.pocketspectra.sdr.Engine
import app.pocketspectra.sdr.Radio
import java.io.File
import java.io.PrintWriter
import java.io.StringWriter
import java.text.DateFormat
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Crash log and a shareable error report (app log, crash/ANR reasons, phone and stick details),
 * so problems on a real phone can be analysed without a PC and adb.
 */
// Holds only the application context, which lives as long as the process.
@SuppressLint("StaticFieldLeak")
object Diagnostics {
    private const val TAG = "PocketSpectra"
    private lateinit var app: Context
    private val crashFile get() = File(app.filesDir, "crash.txt")
    private val prefs get() = app.getSharedPreferences("diagnostics", Context.MODE_PRIVATE)

    /** Installs the handler for uncaught exceptions; called first thing in the Application. */
    fun install(ctx: Context) {
        app = ctx.applicationContext
        val previous = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { t, e ->
            record("ABSTURZ im Thread ${t.name}", e)
            previous?.uncaughtException(t, e)
        }
    }

    /** Appends an exception to the local crash log (kept small). */
    fun record(what: String, e: Throwable) {
        Log.e(TAG, what, e)
        runCatching { AppLog.e("$what: $e") }
        runCatching {
            val sw = StringWriter()
            e.printStackTrace(PrintWriter(sw))
            crashFile.appendText("=== ${stamp(System.currentTimeMillis())} $what\n$sw\n")
            if (crashFile.length() > 200_000) crashFile.writeText(crashFile.readText().takeLast(100_000))
        }
    }

    /** Text for a hint when the app ended abnormally last time (crash, native crash, freeze), else null. */
    fun unseenAbnormalExit(): String? {
        if (Build.VERSION.SDK_INT < 30) return null
        val am = app.getSystemService(ActivityManager::class.java)
        val e = runCatching { am.getHistoricalProcessExitReasons(app.packageName, 0, 1) }.getOrNull()
            ?.firstOrNull() ?: return null
        if (e.timestamp <= prefs.getLong("seenExit", 0)) return null
        return abnormalExitText(e.reason, e.timestamp)
    }

    /** The hint for an exit [reason] at [timestamp], in the app language with its date format; null for a normal end. */
    internal fun abnormalExitText(reason: Int, timestamp: Long): String? {
        val date = DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT, I18n.locale).format(Date(timestamp))
        return when (reason) {
            ApplicationExitInfo.REASON_CRASH, ApplicationExitInfo.REASON_CRASH_NATIVE ->
                tr("Pocket Spectra ist am {0} abgestürzt.", date)
            ApplicationExitInfo.REASON_ANR -> tr("Pocket Spectra hat am {0} nicht mehr reagiert.", date)
            else -> null
        }
    }

    /** The user dismissed the crash hint: do not show it again for this exit. */
    fun markExitSeen() {
        prefs.edit().putLong("seenExit", System.currentTimeMillis()).apply()
    }

    /** Builds the report file (call off the main thread). */
    fun buildReport(): File {
        val sb = StringBuilder()
        sb.appendLine("Pocket Spectra Fehlerbericht · ${stamp(System.currentTimeMillis())}")
        val pi = runCatching { app.packageManager.getPackageInfo(app.packageName, 0) }.getOrNull()
        sb.appendLine("App: ${pi?.versionName} (${pi?.longVersionCode})")
        sb.appendLine("Gerät: ${Build.MANUFACTURER} ${Build.MODEL} · Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT}) · ${Build.SUPPORTED_ABIS.joinToString()}")
        sb.appendLine(AppLog.redact("Zustand: ${Radio.device.value} · Funktion ${Radio.function.value}"))
        // the server address stays out of the report, only whether the network stick is used
        sb.appendLine("Stick-Anschluss: ${if (Radio.source.value.network) "Netzwerk (rtl_tcp)" else "USB"} · Datenrate: ${Radio.netLink.value ?: "-"}")
        sb.appendLine("Verworfene Samples (Verarbeitung zu langsam): ${runCatching { Engine.overruns() }.getOrDefault(-1)} Byte")
        // null on a device without USB support: the list stays empty
        val usb: UsbManager? = app.getSystemService(UsbManager::class.java)
        sb.appendLine("USB-Geräte:")
        if (usb != null) usb.deviceList.values.forEach { d ->
            sb.appendLine(
                String.format(
                    Locale.US, "  %04x:%04x %s %s (Erlaubnis: %s)",
                    d.vendorId, d.productId, d.manufacturerName ?: "", d.productName ?: "", usb.hasPermission(d),
                ),
            )
        }

        if (Build.VERSION.SDK_INT >= 30) {
            sb.appendLine("\n--- Letzte Beendigungen")
            val am = app.getSystemService(ActivityManager::class.java)
            runCatching { am.getHistoricalProcessExitReasons(app.packageName, 0, 8) }.getOrNull()?.forEach { e ->
                sb.appendLine("${stamp(e.timestamp)} ${reasonName(e.reason)} · ${e.description ?: ""}")
                if (e.reason == ApplicationExitInfo.REASON_ANR) {
                    // thread dump of the freeze: shows where the main thread was blocked
                    runCatching {
                        e.traceInputStream?.bufferedReader()?.useLines { lines ->
                            lines.take(250).forEach { sb.appendLine("    $it") }
                        }
                    }
                }
            }
        }

        if (crashFile.exists()) {
            sb.appendLine("\n--- Abstürze (Java/Kotlin)")
            sb.appendLine(crashFile.readText().takeLast(30_000))
        }

        sb.appendLine("\n--- Pocket-Spectra-Protokoll (auch frühere Sitzungen)")
        sb.appendLine(AppLog.tail(120_000))

        sb.appendLine("\n--- App-Log (enthält auch native Abstürze)")
        runCatching {
            val p = ProcessBuilder("logcat", "-d", "-v", "threadtime", "-t", "6000").redirectErrorStream(true).start()
            sb.append(p.inputStream.bufferedReader().readText())
        }.onFailure { sb.appendLine("logcat nicht lesbar: ${it.message}") }

        val dir = File(app.cacheDir, "reports").apply { mkdirs() }
        dir.listFiles()?.forEach { it.delete() }
        val stampName = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        // no server addresses in a report that is shared (also log lines of older versions)
        return File(dir, "pocketspectra-bericht-$stampName.txt").apply { writeText(AppLog.redact(sb.toString())) }
    }

    /** Opens Android's share sheet for the report (via FileProvider, no storage permission needed). */
    fun share(ctx: Context, f: File) {
        val uri = FileProvider.getUriForFile(ctx, "${ctx.packageName}.files", f)
        val send = Intent(Intent.ACTION_SEND)
            .setType("text/plain")
            .putExtra(Intent.EXTRA_STREAM, uri)
            .putExtra(Intent.EXTRA_SUBJECT, "Pocket Spectra Fehlerbericht")
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        ctx.startActivity(Intent.createChooser(send, tr("Fehlerbericht teilen")).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        markExitSeen()
    }

    /** Readable name of an ApplicationExitInfo reason code. */
    private fun reasonName(r: Int) = when (r) {
        ApplicationExitInfo.REASON_CRASH -> "ABSTURZ (Java)"
        ApplicationExitInfo.REASON_CRASH_NATIVE -> "ABSTURZ (nativ)"
        ApplicationExitInfo.REASON_ANR -> "HÄNGER (ANR)"
        ApplicationExitInfo.REASON_LOW_MEMORY -> "Speicher knapp"
        ApplicationExitInfo.REASON_USER_REQUESTED -> "vom Nutzer beendet"
        ApplicationExitInfo.REASON_EXIT_SELF -> "normal beendet"
        ApplicationExitInfo.REASON_SIGNALED -> "Signal"
        ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE -> "zu viel Akku/CPU"
        ApplicationExitInfo.REASON_OTHER -> "System"
        else -> "Grund $r"
    }

    private fun stamp(t: Long) = SimpleDateFormat("dd.MM.yyyy HH:mm:ss", Locale.GERMANY).format(Date(t))
}
