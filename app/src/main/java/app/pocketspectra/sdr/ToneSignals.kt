// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.AppLog
import app.pocketspectra.i18n.tr
import java.io.File
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.updateAndGet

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

    /**
     * The set's repeat tone as multimon-ng prints it, null for DTMF and the dual tones. A digit
     * sent twice in a row would be one long tone, so the second one is sent as the repeat tone:
     * ZVEI1 12245 goes on air as 12E45. In multimon-ng's tables (demod_zvei1.c to demod_eia.c)
     * the repeat tone is E in every set: ZVEI1 2600 Hz, ZVEI2 and ZVEI3 970 Hz, DZVEI 2400 Hz,
     * CCIR and EEA 2110 Hz, EIA 459 Hz. Published charts agree for most sets but not all (some
     * give ZVEI3 another layout with the repeat tone at 2400 Hz); multimon-ng's tables are what
     * the app decodes with. PZVEI's table has 2400 Hz at E as well as at 0 (charts give E
     * 2600 Hz), so it never decodes either.
     */
    val repeatDigit: Char? get() = if (this == DTMF || this == DUALTONE) null else 'E'
}

/**
 * [digits] as dialled: each repeat tone of [system] becomes the digit before it (ZVEI1 12E45 ->
 * 12245, 1E1E1 -> 11111). A repeat tone at the start has no digit before it and stays.
 */
fun expandRepeatTone(system: ToneSystem, digits: String): String {
    val rep = system.repeatDigit ?: return digits
    val out = StringBuilder(digits.length)
    for (c in digits) out.append(if (c == rep && out.isNotEmpty()) out.last() else c)
    return out.toString()
}

/**
 * One decoded sequence: first and last tone ([time], [last]), channel, system and the digits as
 * multimon-ng printed them ([text]); [digits] is what is shown.
 */
data class ToneEntry(val time: Long, val last: Long, val freqHz: Long, val system: ToneSystem, val text: String) {
    /** The digits as dialled, the repeat tone expanded ([expandRepeatTone]). */
    val digits: String get() = expandRepeatTone(system, text)
}

/**
 * Selcall sequences shorter than this are dropped: multimon-ng prints every tone it hears, also
 * single ones out of speech or out of another set's sequence (CCIR hears "3" in a ZVEI call).
 */
const val SELCALL_MIN_TONES = 3

/**
 * Reads one output line of a multimon-ng running [system] alone: "DTMF: 5" (one line per key),
 * "ZVEI1: 12E45" (one line per sequence, one hex digit per tone as in the set's table; E is the
 * repeat tone, see [ToneSystem.repeatDigit]) or "DUALTONE: fs4,fs5". Returns the digits, null for anything else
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

/**
 * Lines that end this soon (ms) after the scanner moved the label to another channel are dropped:
 * multimon-ng ends a sequence 60 ms after its last tone, so such a line was mostly heard on the
 * channel before.
 */
const val TONE_RELABEL_GUARD_MS = 150L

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

/** Characters of a selcall address or DTMF code, at most this many. */
const val TONE_CALL_MAX = 16

/** What may be typed as own address: the digits of the sets and DTMF keys, upper case, at most [TONE_CALL_MAX]. */
fun normalizeToneCall(s: String): String = s.uppercase().filter { it in "0123456789ABCDEF*#" }.take(TONE_CALL_MAX)

/**
 * Whether [e] is the own call [code]: a selcall sequence that has the code in it, as dialled
 * ([ToneEntry.digits]) or as sent (repeat tone as E); a DTMF sequence (the keys of one entry) that
 * has it in it. multimon-ng may put a tone heard before the call in front of it, so a part is
 * enough. The dual tones carry no address.
 */
fun toneCallMatches(e: ToneEntry, code: String): Boolean = when {
    code.isEmpty() || e.system == ToneSystem.DUALTONE -> false
    else -> code in e.digits || code in e.text
}

/**
 * The characters a decoder of [system] can print: DTMF keys, the 16 tones of a selcall set (PZVEI
 * never decodes 0 or E, multimon-ng's table has 2400 Hz at both), nothing for the dual tones.
 */
fun toneAlphabet(system: ToneSystem): String = when (system) {
    ToneSystem.DTMF -> "0123456789ABCD*#"
    ToneSystem.DUALTONE -> ""
    ToneSystem.PZVEI -> "123456789ABCDF"
    else -> "0123456789ABCDEF"
}

/** Whether one of [systems] can decode [code] at all ([toneCallMatches] could ever be true). */
fun toneCallPossible(systems: Set<ToneSystem>, code: String): Boolean =
    code.isNotEmpty() && systems.any { s -> code.all { it in toneAlphabet(s) } && toneAlphabet(s).isNotEmpty() }

/** What the selcall/DTMF squelch does: off, silent until the call, open after it, or open because it cannot work. */
enum class ToneCallState { OFF, WAITING, OPEN, NO_MATCH, NO_DECODER }

/** The level squelch at or below this (dB) is off: the slider's lowest value is -100. */
const val SQUELCH_OFF_DB = -99.5f

/** The call squelch closes this long (ms) after the carrier of the call ended; fading gaps do not close it. */
const val CALL_HANG_MS = 2_000L

/**
 * A carrier without speech for this long (ms) closes the call squelch too: a steady unmodulated
 * carrier or a spur on the channel would keep it open after one call otherwise.
 */
const val CALL_IDLE_MS = 30_000L

/**
 * Selcall/DTMF squelch, as radios with selective calling do it: the speaker stays silent until
 * the own address (or DTMF code) is heard, then stays open for the rest of that transmission on
 * that channel. It closes [CALL_HANG_MS] after the carrier ended, after [CALL_IDLE_MS] of a carrier
 * without speech, and at once on another channel.
 * [clockMs] is a monotonic clock in ms (tests move it by hand). Any thread.
 */
class CallSquelch(private val clockMs: () -> Long = { System.nanoTime() / 1_000_000 }) {
    private var openHz: Long? = null  // channel of the call heard, null: closed
    private var carrierAt = 0L
    private var idleSince: Long? = null  // since when the carrier carries no speech

    /** A decoded sequence: opens for its channel when it is the call [code]. True if it opened. */
    @Synchronized fun heard(e: ToneEntry, code: String): Boolean {
        if (!toneCallMatches(e, code)) return false
        openHz = e.freqHz
        carrierAt = clockMs()
        idleSince = null
        return true
    }

    /**
     * Whether the speaker may play on [freqHz] now (null: between two channels of the scanner);
     * [carrier]: a carrier is on the channel; [idle]: a clear carrier without speech. Closes after
     * the carrier, after a long idle carrier or on another channel.
     */
    @Synchronized fun update(freqHz: Long?, carrier: Boolean, idle: Boolean = false): Boolean {
        val f = openHz ?: return false
        val now = clockMs()
        idleSince = if (idle) idleSince ?: now else null
        val stale = idleSince?.let { now - it >= CALL_IDLE_MS } == true
        if (f != freqHz || stale || (!carrier && now - carrierAt >= CALL_HANG_MS)) {
            openHz = null
            return false
        }
        if (carrier) carrierAt = now
        return true
    }

    /** Closes (the call squelch was switched off, or the radio stopped). */
    @Synchronized fun reset() { openHz = null }
}

/**
 * A multimon-ng that ended by itself is started again after these waits (ms), one per try; the
 * error shows only once they are used up. A process that ran [TONE_RESTART_STABLE_MS] since its
 * last start has its tries back.
 */
val TONE_RESTART_DELAYS_MS = longArrayOf(1_000, 3_000, 10_000)

/** A restarted multimon-ng that runs this long (ms) counts as recovered: the next end starts the tries afresh. */
const val TONE_RESTART_STABLE_MS = 60_000L

/** Stored choice of tone systems ("DTMF,ZVEI1"); unknown names are left out. */
fun parseToneSystems(s: String?): Set<ToneSystem> =
    (s ?: "").split(',').mapNotNull { n -> ToneSystem.entries.firstOrNull { it.name == n.trim() } }.toSet()

fun joinToneSystems(v: Set<ToneSystem>): String = ToneSystem.entries.filter { it in v }.joinToString(",") { it.name }

/**
 * Tone signalling decoders of the radio: one multimon-ng per chosen system (in one process the
 * lines of two systems that hear the same tones would mix), all fed with the same NFM discriminator
 * samples through their own FIFO (Engine.setPcmTaps). The audio output is not touched. Lines are put
 * down for the channel set by [start] or [relabel] (none: dropped), and lines a stopped process
 * still prints are dropped. A process that ends by itself is started again on its FIFO (the engine
 * reconnects the tap by itself), after [TONE_RESTART_DELAYS_MS]. [newTool] makes the process (a
 * stand-in in tests); [clockMs] is a monotonic clock in ms (tests move it by hand); [later] runs a
 * task after a wait in ms (tests run it by hand).
 */
class ToneSignalRunner(
    private val clockMs: () -> Long = { System.nanoTime() / 1_000_000 },
    private val later: (Long, () -> Unit) -> Unit = ::runLater,
    private val newTool: () -> ToolProcess,
) {
    /** One set of running processes with their FIFOs. */
    private class Run(val systems: Set<ToneSystem>) {
        val tools = mutableListOf<ToolProcess>()
        val fifos = mutableListOf<String>()
        /** Per system: its FIFO, its tries used since it last ran stably, when it last started. Under the runner's lock once running. */
        val fifoOf = mutableMapOf<ToneSystem, String>()
        val tries = mutableMapOf<ToneSystem, Int>()
        val startedAt = mutableMapOf<ToneSystem, Long>()
        /** Ends that came while the run was still starting (before it took over), under the runner's lock. */
        val early = mutableMapOf<ToneSystem, String>()
        var settled = false  // took over or thrown away, under the runner's lock
    }

    private val lock = Any()
    @Volatile private var run: Run? = null      // written under lock
    @Volatile private var label: Long? = null   // channel the lines are put down for; null: none; written under lock
    @Volatile private var labelSince = Long.MIN_VALUE / 2  // clockMs of the last relabel to a channel
    private val runs = java.util.concurrent.atomic.AtomicInteger()
    private val _log = MutableStateFlow<List<ToneEntry>>(emptyList())
    /** Decoded sequences, newest first, at most [TONE_LOG_MAX]. */
    val log: StateFlow<List<ToneEntry>> = _log
    private val _error = MutableStateFlow<String?>(null)
    val error: StateFlow<String?> = _error
    /** Gets every new or grown entry (a DTMF key joined to the one before), on the reader thread. */
    @Volatile var onEntry: (ToneEntry) -> Unit = {}

    /** True while the decoders for exactly these [systems] run and put their lines down for [freqHz]. No lock: any thread. */
    fun isRunning(freqHz: Long?, systems: Set<ToneSystem>): Boolean = run?.systems == systems && label == freqHz

    /** The channel the lines are put down for now; null while nothing runs or between two channels of the scanner. */
    fun channel(): Long? = label

    /** The systems decoded now, null when nothing runs. */
    fun runningSystems(): Set<ToneSystem>? = run?.systems

    /**
     * Lines from now on belong to [freqHz]; null drops them (the scanner between two channels). A
     * line that ends within [TONE_RELABEL_GUARD_MS] after a move to another channel is dropped.
     */
    fun relabel(freqHz: Long?) = synchronized(lock) {
        if (freqHz != null && freqHz != label) labelSince = clockMs()
        label = freqHz
    }

    /**
     * Starts one multimon-ng per system and then replaces the running ones with them. The processes
     * start outside the lock (a [stop] from the UI thread does not wait for them); [wanted] is asked
     * again under the lock before they take over: a start that comes late (the radio stopped or
     * retuned meanwhile) is thrown away instead. [freqHz] becomes the channel of the lines; null
     * keeps what [relabel] set.
     */
    fun start(systems: Set<ToneSystem>, freqHz: Long?, wanted: () -> Boolean = { true }) {
        if (systems.isEmpty() || !wanted()) return
        val r = Run(systems)
        val n = runs.incrementAndGet()
        var err: String? = null
        for (s in ToneSystem.entries.filter { it in systems }) {
            val t = newTool()
            val fifo = try {
                t.makeFifo("tone$n-${s.name}.fifo")
            } catch (e: Exception) {
                err = tr("FIFO konnte nicht angelegt werden: {0}", e.message)
                break
            }
            r.fifos += fifo
            r.fifoOf[s] = fifo
            r.startedAt[s] = clockMs()
            err = startTool(t, r, s, fifo)
            if (err != null) break
            r.tools += t
        }
        synchronized(lock) {
            if (wanted()) {
                val kept = label
                stopLocked()  // the old run (another channel or choice), also when this one failed
                if (err == null) {
                    _error.value = null
                    label = freqHz ?: kept
                    run = r
                    r.settled = true
                    Engine.setPcmTaps(r.fifos.toTypedArray())
                    // a process that ended while the others were still starting is restarted now
                    r.early.forEach { (s, msg) -> endedLocked(r, s, msg) }
                    r.early.clear()
                    return
                }
                _error.value = err
            }
            r.settled = true
        }
        discard(r)
    }

    private fun startTool(t: ToolProcess, r: Run, s: ToneSystem, fifo: String): String? = t.start(
        toneArgs(s, fifo),
        onStdout = { line -> if (run === r) parseToneLine(s, line.trim())?.let { add(s, it) } },
        onExit = { msg -> if (msg != null) ended(r, s, msg) },
    )

    /**
     * A process of [r] ended by itself ([msg]): started again after the next wait of
     * [TONE_RESTART_DELAYS_MS], on its FIFO; once the tries are used up the error shows.
     */
    private fun ended(r: Run, s: ToneSystem, msg: String) = synchronized(lock) {
        if (run !== r) {
            if (!r.settled) r.early[s] = msg  // still starting: handled once it takes over
            return@synchronized  // else stopped or replaced meanwhile: an end we caused
        }
        endedLocked(r, s, msg)
    }

    private fun endedLocked(r: Run, s: ToneSystem, msg: String) {
        if (clockMs() - (r.startedAt[s] ?: 0L) >= TONE_RESTART_STABLE_MS) r.tries[s] = 0
        val n = r.tries[s] ?: 0
        if (n >= TONE_RESTART_DELAYS_MS.size) {
            _error.value = msg
            return
        }
        r.tries[s] = n + 1
        AppLog.w("Tonsignale: ${s.id} neu starten (${n + 1}/${TONE_RESTART_DELAYS_MS.size}): $msg")
        later(TONE_RESTART_DELAYS_MS[n]) { restart(r, s) }
    }

    /** Starts the process of [s] in [r] again, outside the lock; it takes over only if [r] still runs. */
    private fun restart(r: Run, s: ToneSystem) {
        if (run !== r) return
        val fifo = r.fifoOf[s] ?: return
        val t = newTool()
        val started = clockMs()
        val err = startTool(t, r, s, fifo)
        synchronized(lock) {
            if (run === r) {
                if (err == null) {
                    r.tools += t
                    r.startedAt[s] = started
                } else {
                    _error.value = err
                }
                return
            }
        }
        t.stop()  // stopped meanwhile: stopLocked has already closed the tap, this one ends at once
    }

    /** Ends all decoder processes and the taps; nothing to do when none runs. */
    fun stop() = synchronized(lock) { stopLocked() }

    private fun stopLocked() {
        val r = run ?: return
        run = null  // lines still on their way belong to the old run
        label = null
        _error.value = null  // an end we caused (the engine closed the tap first) is no error
        r.tools.forEach { it.stop() }  // first: the end that follows is then not taken for a crash
        Engine.setPcmTaps(emptyArray())  // EOF: each multimon-ng ends
        r.fifos.forEach { File(it).delete() }
    }

    /** Ends processes that never got the tap (ToolProcess.stop kills one still waiting in open()). */
    private fun discard(r: Run) {
        r.tools.forEach { it.stop() }
        r.fifos.forEach { File(it).delete() }
    }

    /** Deletes the log. */
    fun clear() { _log.value = emptyList() }

    private fun add(s: ToneSystem, text: String) {
        val f = label ?: return  // between two channels of the scanner
        if (clockMs() - labelSince < TONE_RELABEL_GUARD_MS) return  // most of it was the channel before
        val now = System.currentTimeMillis()
        // several reader threads: update is atomic
        val log = _log.updateAndGet { addToneEntry(it, now, f, s, text) }
        log.firstOrNull { it.system == s && it.freqHz == f }?.let { onEntry(it) }
    }
}

/** Runs [task] on a daemon thread after [ms]. */
private fun runLater(ms: Long, task: () -> Unit) {
    kotlin.concurrent.thread(isDaemon = true, name = "tone-restart") {
        Thread.sleep(ms)
        task()
    }
}
