// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.i18n.N
import app.pocketspectra.i18n.tr
import app.pocketspectra.rtty.NavtexDecoder
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

object NavtexFreqs {
    const val INTERNATIONAL = 518_000L
    const val NATIONAL = 490_000L
    /** NAVTEX on short wave, for tropical waters. */
    const val HF = 4_209_500L

    /** Maritime safety information in SITOR-B on short wave (Radio Regulations, Appendix 15). */
    val MSI = listOf(4_210_000L, 6_314_000L, 8_416_500L, 12_579_000L, 16_806_500L, 19_680_500L, 22_376_000L, 26_100_500L)
}

/**
 * A NAVTEX message (Rec. ITU-R M.540): [station] (B1) and [subject] (B2) are letters, [number] two
 * digits (B3, B4); null or empty where unreadable. [errors] characters could not be read ('*').
 * [complete]: its end (NNNN) was received.
 */
data class NavtexMessage(
    val time: Long,
    val freq: Long,
    val station: Char?,
    val subject: Char?,
    val number: String,
    val text: String,
    val complete: Boolean,
) {
    val errors: Int get() = text.count { it == NavtexDecoder.ERROR }
    val id: String get() = "${station ?: '?'}${subject ?: '?'}${number.ifEmpty { "??" }}"

    /** What the subject letter stands for. */
    fun subjectName(): String = SUBJECTS[subject]?.let { tr(it) } ?: tr("Sonstiges")

    companion object {
        /** Subject indicators (Rec. ITU-R M.540, IMO NAVTEX Manual). */
        private val SUBJECTS = mapOf(
            'A' to N("Navigationswarnung"), 'B' to N("Wetterwarnung"), 'C' to N("Eisbericht"), 'D' to N("Suche und Rettung"),
            'E' to N("Wettervorhersage"), 'F' to N("Lotsendienst"), 'G' to N("AIS-Dienst"), 'H' to N("LORAN"),
            'J' to N("Satellitennavigation"), 'K' to N("Andere Funknavigation"), 'L' to N("Navigationswarnung (Zusatz)"),
            'Z' to N("Keine Nachricht vorhanden"),
        )

        /** Subjects a ship's receiver may not suppress: warnings and distress. */
        const val VITAL = "ABDL"
    }
}

/** Cuts the messages (ZCZC B1B2B3B4 … NNNN) out of the received text. */
class NavtexFramer {
    private val line = StringBuilder()
    private val body = StringBuilder()
    private var header: Triple<Char?, Char?, String>? = null
    private var start = 0L

    /** Adds received text; gives the messages that ended with it. */
    fun add(t: String, now: Long, freq: Long): List<NavtexMessage> {
        val done = ArrayList<NavtexMessage>()
        for (c in t) {
            line.append(c)
            // the start may follow anything on the same line; one of its four letters may be unreadable
            val z = if (line.length < 4) -1 else line.length - 4
            if (z >= 0 && like(line.substring(z), "ZCZC")) {
                line.setLength(z)
                end(freq, false)?.let(done::add)
                pending = true
                start = now
                line.setLength(0)
                continue
            }
            if (header != null && z >= 0 && like(line.substring(z), "NNNN")) {
                line.setLength(z)
                end(freq, true)?.let(done::add)
                continue
            }
            if (c == '\n' || line.length > 200) {
                if (pending) {
                    pending = false
                    header = parse(line.toString())
                } else if (header != null && body.length < 8_000) body.append(line)
                line.setLength(0)
            }
        }
        return done
    }

    /** The signal is gone: what there is of a message. */
    fun lost(freq: Long): NavtexMessage? = end(freq, false)

    private var pending = false  // ZCZC was there, the rest of its line is still coming

    private fun end(freq: Long, complete: Boolean): NavtexMessage? {
        val h = header
        if (h != null) body.append(line)
        val text = body.toString().replace(Regex("\n{2,}"), "\n").trim()
        header = null
        pending = false
        body.setLength(0)
        line.setLength(0)
        if (h == null || text.isEmpty()) return null
        return NavtexMessage(start, freq, h.first, h.second, h.third, text, complete)
    }

    /** B1 to B4 from the rest of the line after ZCZC. */
    private fun parse(rest: String): Triple<Char?, Char?, String> {
        val s = rest.filter { !it.isWhitespace() }
        return Triple(
            s.getOrNull(0)?.takeIf { it in 'A'..'Z' }, s.getOrNull(1)?.takeIf { it in 'A'..'Z' },
            s.drop(2).take(2).takeIf { n -> n.length == 2 && n.all { it.isDigit() } } ?: "",
        )
    }

    private fun like(s: String, want: String): Boolean {
        var bad = 0
        for (i in want.indices) if (s[i] != want[i]) if (s[i] == NavtexDecoder.ERROR) bad++ else return false
        return bad <= 1
    }
}

/** State of the reception for the screen. */
class NavtexTuning(
    val spectrum: FloatArray = FloatArray(0),
    val tones: Boolean = false,
    val offsetHz: Double = 0.0,
    val quality: Float = 0f,
    val open: Boolean = false,
)

/** NAVTEX reception with [NavtexDecoder]: the running text and the messages, the newest first (memory only). */
class NavtexRunner(scope: CoroutineScope, private val freq: () -> Long) : TextRunner<NavtexDecoder>(scope) {
    private val _tuning = MutableStateFlow(NavtexTuning())
    val tuning: StateFlow<NavtexTuning> = _tuning
    private val _messages = MutableStateFlow<List<NavtexMessage>>(emptyList())
    val messages: StateFlow<List<NavtexMessage>> = _messages
    private var framer = NavtexFramer()
    private var quiet = 0

    fun start() = run {
        framer = NavtexFramer()
        quiet = 0
        NavtexDecoder(RATE.toDouble())
    }

    /** Another frequency: search the signal afresh. */
    fun retuned() = change {
        framer = NavtexFramer()
        it.reset()
    }

    override fun received(t: String, d: NavtexDecoder) {
        val f = freq()
        framer.add(t, System.currentTimeMillis(), f).forEach(::add)
        // gone for some 10 s in the middle of a message: keep what there is
        quiet = if (d.open()) 0 else quiet + 1
        if (quiet == 10 * RATE / BLOCK) framer.lost(f)?.let(::add)
    }

    /** A message is sent again in the next slots: the best copy stays, where the first one was. */
    private fun add(m: NavtexMessage) {
        _messages.value = merge(_messages.value, m)
    }

    override fun show(d: NavtexDecoder) {
        _tuning.value = NavtexTuning(spectrumOf(d), !d.markHz().isNaN(), d.offsetHz(), d.quality(), d.open())
    }

    override fun showIdle() {
        _tuning.value = NavtexTuning()
    }

    override fun clear() {
        super.clear()
        onWorker { _messages.value = emptyList() }
    }

    companion object {
        const val MAX_MESSAGES = 200

        internal fun merge(list: List<NavtexMessage>, m: NavtexMessage): List<NavtexMessage> {
            // the same number on the same frequency within three days is the same message (Rec. ITU-R M.540: 72 h)
            val old = if (m.station == null || m.subject == null || m.number.isEmpty() || m.number == "00") null
            else list.firstOrNull { it.id == m.id && it.freq == m.freq && m.time - it.time < 72 * 3_600_000L }
            if (old == null) return (listOf(m) + list).take(MAX_MESSAGES)
            val better = m.complete && !old.complete || m.complete == old.complete && m.errors < old.errors
            return if (better) list.map { if (it === old) m.copy(time = old.time) else it } else list
        }
    }
}
