// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.i18n.tr
import java.io.File
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update

/**
 * Audio tone signalling that multimon-ng decodes on the NFM discriminator: DTMF, the five-tone
 * selective calling sets (selcall) and the TR-BOS dual tones. [id] is multimon-ng's demodulator
 * name, which is also the start of each line it prints.
 */
enum class ToneSystem(val id: String) {
    DTMF("DTMF"),
    ZVEI1("ZVEI1"),
    ZVEI2("ZVEI2"),
    ZVEI3("ZVEI3"),
    DZVEI("DZVEI"),
    PZVEI("PZVEI"),
    CCIR("CCIR"),
    EEA("EEA"),
    EIA("EIA"),
    DUALTONE("DUALTONE");

    /** Name shown in the app: the standard's name, the dual tones in words. */
    val label: String get() = if (this == DUALTONE) tr("Doppelton") else id
}

/** One decoded sequence: first and last tone ([time], [last]), channel, system and the digits. */
data class ToneEntry(val time: Long, val last: Long, val freqHz: Long, val system: ToneSystem, val text: String)

/**
 * Selcall sequences shorter than this are dropped: multimon-ng prints every tone it hears, also
 * single ones out of speech or out of another set's sequence (CCIR hears "3" in a ZVEI call).
 */
const val SELCALL_MIN_TONES = 3

/**
 * Reads one output line of a multimon-ng running [system] alone: "DTMF: 5" (one line per key),
 * "ZVEI1: 12E45" (one line per sequence, one hex digit per tone as in the set's table; E is the
 * repeat tone in most sets) or "DUALTONE: fs4,fs5". Returns the digits, null for anything else
 * and for selcall sequences shorter than [SELCALL_MIN_TONES].
 */
fun parseToneLine(system: ToneSystem, line: String): String? {
    val prefix = system.id + ": "
    if (!line.startsWith(prefix)) return null
    val v = line.substring(prefix.length).trim()
    val ok = when (system) {
        ToneSystem.DTMF -> v.length == 1 && v[0] in "0123456789ABCD*#"
        ToneSystem.DUALTONE -> v == "fs4,fs5" || v == "fs4,fs7"
        else -> v.length >= SELCALL_MIN_TONES && v.all { it in "0123456789ABCDEF" }
    }
    return if (ok) v else null
}

/** multimon-ng arguments for one tone system reading 22050 Hz s16 PCM from [fifo]. */
fun toneArgs(system: ToneSystem, fifo: String): List<String> = listOf("-q", "-t", "raw", "-a", system.id, fifo)

/** The log keeps this many sequences, newest first. */
const val TONE_LOG_MAX = 50

/** DTMF keys this close together (ms) on one channel belong to one sequence. */
const val DTMF_GAP_MS = 2_000L

/**
 * Adds a decoded [text] to [log] (newest first, at most [max] entries). DTMF comes key by key:
 * a key within [DTMF_GAP_MS] of the newest DTMF entry on the same channel is appended to it.
 */
fun addToneEntry(log: List<ToneEntry>, time: Long, freqHz: Long, system: ToneSystem, text: String, max: Int = TONE_LOG_MAX): List<ToneEntry> {
    val top = log.firstOrNull()
    if (system == ToneSystem.DTMF && top != null && top.system == system && top.freqHz == freqHz && time - top.last in 0..DTMF_GAP_MS) {
        return listOf(top.copy(last = time, text = top.text + text)) + log.drop(1)
    }
    return (listOf(ToneEntry(time, time, freqHz, system, text)) + log).take(max)
}

/** Stored choice of tone systems ("DTMF,ZVEI1"); unknown names are left out. */
fun parseToneSystems(s: String?): Set<ToneSystem> =
    (s ?: "").split(',').mapNotNull { n -> ToneSystem.entries.firstOrNull { it.name == n.trim() } }.toSet()

fun joinToneSystems(v: Set<ToneSystem>): String = ToneSystem.entries.filter { it in v }.joinToString(",") { it.name }

/**
 * Tone signalling decoders of the radio: one multimon-ng per chosen system (in one process the
 * lines of two systems that hear the same tones would mix), all fed with the same NFM discriminator
 * samples through their own FIFO (Engine.setPcmTaps). The audio output is not touched. Each run
 * belongs to one frequency: a new frequency starts new processes, and lines a stopped process
 * still prints are dropped. [newTool] makes the process (a stand-in in tests).
 */
class ToneSignalRunner(private val newTool: () -> ToolProcess) {
    private val lock = Any()
    private val tools = mutableListOf<ToolProcess>()  // under lock
    private val fifos = mutableListOf<String>()       // under lock
    private var running: Pair<Long, Set<ToneSystem>>? = null  // under lock
    @Volatile private var gen = 0
    private val _log = MutableStateFlow<List<ToneEntry>>(emptyList())
    /** Decoded sequences, newest first, at most [TONE_LOG_MAX]. */
    val log: StateFlow<List<ToneEntry>> = _log
    private val _error = MutableStateFlow<String?>(null)
    val error: StateFlow<String?> = _error

    /** True while the decoders for exactly these [systems] run on [freqHz]. */
    fun isRunning(freqHz: Long, systems: Set<ToneSystem>): Boolean = synchronized(lock) { running == freqHz to systems }

    /**
     * Starts one multimon-ng per system on [freqHz] (stops the old ones first). [wanted] is asked
     * under the same lock as [stop]: a start that comes late (after the radio stopped or retuned)
     * starts nothing, and a stop never runs in the middle of a start.
     */
    fun start(freqHz: Long, systems: Set<ToneSystem>, wanted: () -> Boolean = { true }) = synchronized(lock) {
        stopLocked()
        if (systems.isEmpty() || !wanted()) return@synchronized
        _error.value = null
        val g = gen
        for (s in ToneSystem.entries.filter { it in systems }) {
            val t = newTool()
            val fifo = try {
                t.makeFifo("tone$g-${s.name}.fifo")
            } catch (e: Exception) {
                _error.value = tr("FIFO konnte nicht angelegt werden: {0}", e.message)
                stopLocked()
                return@synchronized
            }
            fifos += fifo
            val err = t.start(
                toneArgs(s, fifo),
                onStdout = { line -> if (gen == g) parseToneLine(s, line.trim())?.let { add(freqHz, s, it) } },
                onExit = { msg -> if (msg != null && gen == g) _error.value = msg },
            )
            if (err != null) {
                _error.value = err
                stopLocked()
                return@synchronized
            }
            tools += t
        }
        Engine.setPcmTaps(fifos.toTypedArray())
        running = freqHz to systems
    }

    /** Ends all decoder processes and the taps; nothing to do when none runs. */
    fun stop() = synchronized(lock) { stopLocked() }

    private fun stopLocked() {
        running = null
        if (tools.isEmpty() && fifos.isEmpty()) return
        gen++  // lines still on their way belong to the old run
        tools.forEach { it.stop() }  // first: the end that follows is then not taken for a crash
        tools.clear()
        Engine.setPcmTaps(emptyArray())  // EOF: each multimon-ng ends
        fifos.forEach { File(it).delete() }
        fifos.clear()
    }

    /** Deletes the log. */
    fun clear() { _log.value = emptyList() }

    private fun add(freqHz: Long, s: ToneSystem, text: String) {
        val now = System.currentTimeMillis()
        _log.update { addToneEntry(it, now, freqHz, s, text) }  // several reader threads: update is atomic
    }
}
