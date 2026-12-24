// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.AppLog
import app.pocketspectra.i18n.tr

import android.content.Context
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.flow.updateAndGet
import org.json.JSONObject

/** A sensor/remote seen by rtl_433, keyed by model + id + channel. */
data class IsmDevice(
    val key: String,
    val model: String,
    val id: String?,
    val channel: String?,
    val fields: Map<String, Any>,
    val firstSeen: Long,
    val lastSeen: Long,
    val count: Int,
)

/** Radio packets seen ([received]) and how many of them a decoder recognised ([decoded]). */
data class IsmPackets(val received: Int = 0, val decoded: Int = 0)

/** One burst examined by the rtl_433 pulse analyzer (-A). */
data class SignalCapture(
    val id: Int,
    val time: Long,
    val freqHz: Long,
    val modulation: String,        // "OOK" or "FSK"
    val pulses: Int = 0,
    val durationMs: Double = 0.0,
    val rssi: Double? = null,
    val snr: Double? = null,
    val freqOffsetKhz: Double? = null,
    val guess: String = "",
    val flex: String? = null,      // suggested rtl_433 flex decoder
    val triqUrl: String? = null,   // pulse viewer link
    val file: File? = null,        // saved raw signal (cu8, 250 kS/s) for unknown signals
    val report: String = "",       // full analyzer text
    val decodedAs: String? = null, // model name if a decoder recognised it
)

/**
 * rtl_433 as child process. The native engine writes raw samples into a FIFO that rtl_433
 * reads with "-r cu8:<fifo>". Decoded messages arrive as JSON on stdout; in analysis mode the
 * pulse analyzer report arrives on stderr and unknown signals are saved as .cu8 files.
 */
class Rtl433Runner(private val ctx: Context, private val tool: ToolProcess = ToolProcess(ctx, "rtl_433")) {

    private val _devices = MutableStateFlow<List<IsmDevice>>(emptyList())
    val devices: StateFlow<List<IsmDevice>> = _devices
    private val _messages = MutableStateFlow(0)
    val messages: StateFlow<Int> = _messages
    private val _packets = MutableStateFlow(IsmPackets())
    /** Radio packets rtl_433 found since the start and how many a decoder recognised (every 10 s). */
    val packets: StateFlow<IsmPackets> = _packets
    private val _captures = MutableStateFlow<List<SignalCapture>>(emptyList())
    val captures: StateFlow<List<SignalCapture>> = _captures
    private val _error = MutableStateFlow<String?>(null)
    val error: StateFlow<String?> = _error

    val capturesRoot: File get() = File(ctx.filesDir, "captures").apply { mkdirs() }

    // analyzer parse state (stderr thread only)
    private var block: MutableList<String>? = null
    private var blockMod = "OOK"
    private var blockTime = 0L
    private var sessionDir: File? = null
    private var freq = 0L
    private var captureId = 0
    /**
     * Which start the output lines belong to. An rtl_433 that was stopped may write for a while
     * yet (it ends on the FIFO's EOF, or is killed seconds later): its lines after the next start
     * must not land in that run's analyzer report, folder or device list.
     */
    @Volatile private var run = 0
    @Volatile private var lastDecodedModel: String? = null
    @Volatile private var lastDecodedTime = 0L

    /** Starts rtl_433 at [freqHz]; with [analyze] it runs the pulse analyzer and saves unknown signals. */
    fun start(freqHz: Long, analyze: Boolean) {
        stop()
        _error.value = null
        freq = freqHz
        val fifo = try {
            tool.makeFifo("rtl433.fifo")
        } catch (e: Exception) {
            _error.value = tr("FIFO konnte nicht angelegt werden: {0}", e.message)
            return
        }
        val args = mutableListOf(
            "-r", "cu8:${fifo}", "-s", "250k", "-f", freqHz.toString(),
            "-F", "json", "-M", "level", "-C", "si",
            // a report every 10 s: how many packets arrived at all, even of unknown devices
            "-M", "stats:1:10",
            // detection level from the measured noise (noise + 3 dB) instead of the fixed -12 dB:
            // with the app's gain control the noise sits near -30 dBFS, where the fixed level
            // misses every sensor that is not close by
            "-Y", "autolevel",
        )
        var cwd = ctx.cacheDir
        val mine = synchronized(this) {
            block = null
            sessionDir = null
            ++run
        }
        if (analyze) {
            // one folder per session: rtl_433 numbers its files from g001 on every start
            val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
            cwd = File(capturesRoot, stamp).apply { mkdirs() }
            sessionDir = cwd
            args += listOf("-A", "-S", "unknown")
        }
        _packets.value = IsmPackets()
        _error.value = tool.start(
            args, cwd,
            onStdout = { if (mine == run && it.startsWith("{")) handleJson(it) },
            onStderr = { if (analyze) handleAnalyzer(it, mine) },
            onExit = { msg -> if (msg != null && mine == run) _error.value = msg },
        )
        if (_error.value == null) Engine.rawSetFifo(fifo)
        kotlin.concurrent.thread(name = "rtl_433 prune") { pruneOldCaptures() }  // not on the main thread
    }

    /** Ends rtl_433. */
    fun stop() {
        tool.stop()  // first: its end is then not taken for a crash
        Engine.rawSetFifo(null)  // EOF makes rtl_433 exit
        finishBlock(null)
    }

    /** Forgets all devices seen. */
    fun clear() {
        _devices.value = emptyList()
        _messages.value = 0
        _packets.value = IsmPackets()
    }

    /** Deletes all analysed signals and their saved sample files; a running analysis keeps its folder (rtl_433 writes there). */
    fun clearCaptures() {
        _captures.value = emptyList()
        val keep = sessionDir.takeIf { tool.isRunning }
        capturesRoot.listFiles()?.forEach { if (it != keep) it.deleteRecursively() }
    }

    /** One decoded message: updates the device it belongs to (model + id + channel). */
    internal fun handleJson(line: String) {
        val o = runCatching { JSONObject(line) }.getOrNull() ?: return
        o.optJSONObject("frames")?.let { handleReport(it); return }
        val model = o.optString("model").ifEmpty { return }
        lastDecodedModel = model
        lastDecodedTime = System.currentTimeMillis()
        val id = if (o.has("id")) o.get("id").toString() else null
        val channel = if (o.has("channel")) o.get("channel").toString() else null
        val key = "$model|${id ?: ""}|${channel ?: ""}"
        val fields = linkedMapOf<String, Any>()
        o.keys().forEach { k ->
            if (k !in setOf("time", "model", "id", "channel", "mod", "freq", "freq1", "freq2")) fields[k] = o.get(k)
        }
        val now = System.currentTimeMillis()
        _messages.update { it + 1 }
        _devices.update { list ->
            val old = list.firstOrNull { it.key == key }
            val dev = IsmDevice(
                key, model, id, channel, fields,
                firstSeen = old?.firstSeen ?: now, lastSeen = now, count = (old?.count ?: 0) + 1,
            )
            // newest first, at most 300 (tyre pressure sensors next to a road add new ones all day)
            (listOf(dev) + list.filter { it.key != key }).take(300)
        }
    }

    /** A statistics report: the packets since the last one ("count" OOK, "fsk"; "events" decoded). */
    private fun handleReport(f: JSONObject) {
        val got = f.optInt("count") + f.optInt("fsk")
        if (got == 0) return
        // a frame that two decoders know gives two events: never more decoded than received
        val ok = f.optInt("events").coerceAtMost(got)
        val total = _packets.updateAndGet { IsmPackets(it.received + got, it.decoded + ok) }
        AppLog.i("rtl_433: $got Funkpakete in 10 s, $ok erkannt (gesamt ${total.received}/${total.decoded})")
    }

    // ------------------------------------------------------------------ analyzer

    // stderr thread and stop() (main thread) both touch the parse state
    @Synchronized
    private fun handleAnalyzer(line: String, of: Int) {
        if (of != run) return
        val l = line.trimEnd()
        when {
            l.startsWith("Detected OOK package") || l.startsWith("Detected FSK package") -> {
                finishBlock(null)
                block = mutableListOf(l)
                blockMod = if (l.contains("FSK")) "FSK" else "OOK"
                blockTime = System.currentTimeMillis()
            }
            l.startsWith("*** Saving signal to file") -> {
                val name = Regex("file (\\S+\\.cu8)").find(l)?.groupValues?.get(1)
                block?.add(l)
                finishBlock(name?.let { File(sessionDir, it) })
            }
            else -> block?.add(l)
        }
    }

    /** End of one analyzer report on stderr: turns its text into a [SignalCapture]. */
    @Synchronized
    private fun finishBlock(file: File?) {
        val b = block ?: return
        block = null
        val text = b.joinToString("\n")
        fun num(re: String) = Regex(re).find(text)?.groupValues?.get(1)?.toDoubleOrNull()
        val total = Regex("Total count:\\s*(\\d+),\\s*width:\\s*([\\d.]+) ms").find(text)
        // a decoder matched shortly before? then it is not "unknown"
        val decoded = lastDecodedModel.takeIf { System.currentTimeMillis() - lastDecodedTime < 1500 && file == null }
        val cap = SignalCapture(
            id = ++captureId,
            time = blockTime,
            freqHz = freq,
            modulation = blockMod,
            pulses = total?.groupValues?.get(1)?.toIntOrNull() ?: 0,
            durationMs = total?.groupValues?.get(2)?.toDoubleOrNull() ?: 0.0,
            rssi = num("RSSI:\\s*(-?[\\d.]+) dB"),
            snr = num("SNR:\\s*(-?[\\d.]+) dB"),
            freqOffsetKhz = num("\\(([+-]?[\\d.]+) kHz,"),
            guess = Regex("Guessing modulation: (.*)").find(text)?.groupValues?.get(1)?.trim() ?: "",
            flex = Regex("-X '([^']+)'").find(text)?.groupValues?.get(1),
            triqUrl = Regex("(https://triq\\.org/\\S+)").find(text)?.groupValues?.get(1),
            file = file,
            report = text,
            decodedAs = decoded,
        )
        _captures.update { (listOf(cap) + it).take(200) }
        // a busy band saves one file per unknown burst: keep the folder bounded during the session too
        if (file != null && ++savedSincePrune >= PRUNE_EVERY) {
            savedSincePrune = 0
            pruneOldCaptures()
        }
    }

    private var savedSincePrune = 0

    /** Keeps the capture folder bounded (newest [MAX_CAPTURE_FILES] files). */
    internal fun pruneOldCaptures() {
        val files = capturesRoot.walkTopDown().filter { it.isFile }.sortedByDescending { it.lastModified() }.toList()
        files.drop(MAX_CAPTURE_FILES).forEach { it.delete() }
    }

    companion object {
        const val MAX_CAPTURE_FILES = 300
        /** Pruned again after this many new files. */
        const val PRUNE_EVERY = 50
    }
}

/** German short name for the modulation guessed by the rtl_433 analyzer. */
fun modulationLabel(guess: String): String = when {
    guess.contains("Pulse Position", true) -> tr("PPM (Pulsabstand)")
    guess.contains("Pulse Width", true) -> tr("PWM (Pulsbreite)")
    guess.contains("Manchester", true) -> tr("Manchester")
    guess.contains("Pulse Code", true) || guess.contains("Return to Zero", true) -> "PCM / NRZ"
    guess.contains("Un-modulated", true) -> tr("Unmoduliert (Präambel?)")
    guess.contains("Single pulse", true) -> tr("Einzelpuls (FSK oder Rauschen?)")
    guess.contains("clue", true) -> tr("Unbekannt")
    guess.isBlank() -> "–"
    else -> guess
}
