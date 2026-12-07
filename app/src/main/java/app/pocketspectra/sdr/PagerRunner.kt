// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.i18n.tr

import android.content.Context
import java.io.File
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import org.json.JSONObject

/** One decoded page (POCSAG or FLEX). */
data class PagerMessage(
    val time: Long,
    val freqHz: Long,
    val protocol: String,   // POCSAG512/1200/2400, FLEX
    val address: String,
    val function: Int?,
    val type: String,       // Alpha, Numeric, Ton
    val text: String,
)

/**
 * multimon-ng as child process. The native NFM demodulator writes the raw discriminator output
 * (22050 Hz s16 mono) into a FIFO; decoded pages arrive as text lines on stdout.
 * Messages are kept in a small local log (JSON lines) in the app's private storage.
 */
class PagerRunner(private val ctx: Context) {
    private val tool = ToolProcess(ctx, "multimon")
    private val logFile = File(ctx.filesDir, "pager_log.jsonl")
    private val _messages = MutableStateFlow(loadLog())
    val messages: StateFlow<List<PagerMessage>> = _messages
    private val _error = MutableStateFlow<String?>(null)
    val error: StateFlow<String?> = _error
    private var freq = 0L

    private val pocsag = Regex("^(POCSAG\\d+): Address:\\s*(\\d+)\\s+Function:\\s*(\\d+)\\s*(?:(Alpha|Numeric|Skyper):\\s*(.*))?$")

    /** The channel was retuned: messages from now on carry [freqHz]; multimon-ng keeps running. */
    fun retune(freqHz: Long) { freq = freqHz }

    /** Starts multimon-ng on a fresh FIFO (POCSAG 512/1200/2400 and FLEX at once). */
    fun start(freqHz: Long) {
        stop()
        freq = freqHz
        _error.value = null
        val fifo = try {
            tool.makeFifo("pager.fifo")
        } catch (e: Exception) {
            _error.value = tr("FIFO konnte nicht angelegt werden: {0}", e.message)
            return
        }
        _error.value = tool.start(
            listOf(
                "-q", "-t", "raw",
                "-a", "POCSAG512", "-a", "POCSAG1200", "-a", "POCSAG2400", "-a", "FLEX",
                "-e", "-u", "-C", pagerCharset(), fifo,
            ),
            onStdout = ::handleLine,
            onExit = { msg -> if (msg != null) _error.value = msg },
        )
        if (_error.value == null) Engine.setPcmTap(fifo)
    }

    /** Ends multimon-ng. */
    fun stop() {
        tool.stop()  // first: its end is then not taken for a crash
        Engine.setPcmTap(null)
    }

    /** Deletes all messages including the local log. */
    fun clear() {
        _messages.value = emptyList()
        logFile.delete()
    }

    /** Parses one output line of multimon-ng ("POCSAG1200: Address: ... Alpha: ..." or "FLEX|..."). */
    private fun handleLine(raw: String) {
        val line = raw.trim()
        if (line.isEmpty()) return
        val msg = pocsag.find(line)?.let { m ->
            val type = m.groupValues[4].ifEmpty { tr("Ton") }
            PagerMessage(
                System.currentTimeMillis(), freq, m.groupValues[1], m.groupValues[2],
                m.groupValues[3].toIntOrNull(),
                when (type) { "Alpha" -> tr("Text"); "Numeric" -> tr("Ziffern"); else -> type },
                clean(m.groupValues[5]),
            )
        } ?: if (line.startsWith("FLEX")) {
            // FLEX|time|baud/phase|cycle.frame|capcode|type|message
            val parts = line.split('|')
            PagerMessage(
                System.currentTimeMillis(), freq, "FLEX", parts.getOrNull(4) ?: "?", null,
                parts.getOrNull(5) ?: "", clean(parts.drop(6).joinToString("|")),
            )
        } else return
        _messages.update { (listOf(msg) + it).take(500) }
        appendLog(msg)
    }

    /** Removes the control character tags multimon-ng prints. */
    private fun clean(s: String) = s.replace(Regex("<(NUL|EOT|ETX|ETB|EOM)>"), "").trim()

    /** Appends a message to the local log (trimmed to the newest entries). */
    private fun appendLog(m: PagerMessage) {
        runCatching {
            logFile.appendText(
                JSONObject().put("t", m.time).put("f", m.freqHz).put("p", m.protocol).put("a", m.address)
                    .put("fn", m.function ?: -1).put("ty", m.type).put("x", m.text).toString() + "\n",
            )
            if (logFile.length() > 512_000) { // keep the log small
                val keep = logFile.readLines().takeLast(500)
                logFile.writeText(keep.joinToString("\n", postfix = "\n"))
            }
        }
    }

    /** Reads the local log at start-up. */
    private fun loadLog(): List<PagerMessage> = runCatching {
        logFile.readLines().takeLast(500).mapNotNull { l ->
            runCatching {
                val o = JSONObject(l)
                PagerMessage(
                    o.getLong("t"), o.getLong("f"), o.getString("p"), o.getString("a"),
                    o.getInt("fn").takeIf { it >= 0 }, o.getString("ty"), o.getString("x"),
                )
            }.getOrNull()
        }.reversed()
    }.getOrDefault(emptyList())
}

/**
 * Character set of the 7-bit pager texts in multimon-ng: networks map [\]{|}~ to their national
 * letters. Taken from the app language (German: ÄÖÜäöüß, French: àéùè…), otherwise plain ASCII.
 */
internal fun pagerCharset(lang: String = app.pocketspectra.i18n.I18n.locale.language): String = when (lang) {
    "de" -> "DE"
    "fr" -> "FR"
    else -> "US"
}
