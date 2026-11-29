// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra

import android.content.Context
import android.util.Log
import app.pocketspectra.sdr.NativeSdr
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
    fun redact(s: String): String = s.replace(Regex("rtl_tcp [^,\\s)]+"), "rtl_tcp (Server)")
        .replace(Regex("\\b\\d{1,3}(\\.\\d{1,3}){3}(:\\d+)?\\b"), "(Adresse)")  // also lines of older versions

    /** Opens the log file in the app's files folder and tells the native engine to log into it as well. */
    fun init(ctx: Context) {
        val f = File(ctx.filesDir, "pocketspectra.log")
        runCatching {  // keep the file small: last ~400 KB
            if (f.length() > 1_000_000) f.writeText(f.readText().takeLast(400_000))
        }
        file = f
        NativeSdr.setLogFile(f.absolutePath)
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
    }

    /** The last [maxChars] characters of the log, for the error report. */
    fun tail(maxChars: Int): String = runCatching { file?.readText()?.takeLast(maxChars) }.getOrNull() ?: ""
}
