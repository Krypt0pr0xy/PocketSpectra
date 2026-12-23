// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.content.Context
import android.util.Log
import app.pocketspectra.sdr.Engine
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * The app's own protocol file (Kotlin "K" and native "N" lines, plus librtlsdr/libusb messages).
 * Unlike logcat it survives restarts, so a hang from an earlier session still shows up in the report.
 */
object AppLog {
    private const val TAG = "PocketSpectra"
    private var file: File? = null
    private val fmt = SimpleDateFormat("MM-dd HH:mm:ss.SSS", Locale.US)

    /**
     * Removes the rtl_tcp server address ("rtl_tcp 192.168.1.20:1234" -> "rtl_tcp (Server)") from
     * everything that can end up in the shared error report.
     */
    fun redact(s: String): String {
        var r = s.replace(Regex("rtl_tcp [^,\\s)]+"), "rtl_tcp (Server)")
            .replace(Regex("\\b\\d{1,3}(\\.\\d{1,3}){3}(:\\d+)?\\b"), "(Adresse)")  // also lines of older versions
            .replace(Regex("\\[[0-9A-Fa-f:.]*:[0-9A-Fa-f:.]*\\](:\\d+)?"), "(Adresse)")  // IPv6 in brackets
        // the configured server by name (DNS name, bare IPv6), wherever it appears
        serverHost?.takeIf { it.length >= 3 }?.let { r = r.replace(it, "(Server)", ignoreCase = true) }
        return r
    }

    /** Host of the rtl_tcp server in the settings, removed from every line (see [redact]). */
    @Volatile var serverHost: String? = null

    /** Opens the log file in the app's files folder and tells the native engine to log into it as well. */
    fun init(ctx: Context) {
        val f = File(ctx.filesDir, "pocketspectra.log")
        trim(f)
        file = f
        Engine.setLogFile(f.absolutePath)
    }

    /** Info line; also goes to logcat. */
    fun i(msg: String) = write('I', msg)
    /** Warning line. */
    fun w(msg: String) = write('W', msg)
    /** Error line. */
    fun e(msg: String) = write('E', msg)

    /** Appends one time-stamped line (Kotlin lines are marked "K"). */
    @Synchronized
    private fun write(level: Char, text: String) {
        val msg = redact(text)
        when (level) {
            'E' -> Log.e(TAG, msg)
            'W' -> Log.w(TAG, msg)
            else -> Log.i(TAG, msg)
        }
        runCatching { file?.appendText("${fmt.format(Date())} K $level $msg\n") }
        // also while the app runs (a receiver left on for days), not only at the next start
        if (++lines % TRIM_EVERY == 0) file?.let { trim(it) }
    }

    private var lines = 0
    private const val TRIM_EVERY = 500

    /**
     * Keeps the file small: over [max] bytes only the last [keep] characters stay. The native
     * engine appends to the same file (opened for appending), so it goes on at the new end.
     */
    internal fun trim(f: File, max: Long = 1_000_000, keep: Int = 400_000) {
        runCatching { if (f.length() > max) f.writeText(f.readText().takeLast(keep)) }
    }

    /** The last [maxChars] characters of the log, for the error report. */
    fun tail(maxChars: Int): String = runCatching { file?.readText()?.takeLast(maxChars) }.getOrNull() ?: ""
}
