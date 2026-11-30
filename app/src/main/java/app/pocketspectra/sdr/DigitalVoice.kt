// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** Digital voice standard. M17: open amateur radio mode, speech with Codec 2. */
enum class VoiceMode(val label: String) { DMR("DMR"), DPMR("dPMR"), M17("M17") }

/** One call: who called whom, when, on which slot; [end] = 0 while it is running. */
data class VoiceCall(
    val mode: VoiceMode,
    val start: Long,
    val end: Long = 0,
    val slot: Int = 0,
    val colorCode: Int = -1,
    val source: String = "",   // DMR radio ID / dPMR calling ID ("" = not received)
    val target: String = "",   // DMR talk group or target ID / dPMR called ID
    val group: Boolean = true,
    val freq: Long = 0,        // channel the call was heard on
    val encrypted: Boolean = false,  // DMR: announced as encrypted (privacy); the decoder plays nothing
    val alias: String = "",    // DMR talker alias ("" = none sent)
    val position: String = "", // DMR, M17: "latitude, longitude" in degrees the radio sent with its voice
    val text: String = "",     // M17: text message of the transmission
    val via: List<String> = emptyList(),  // M17 repeated stream: the station that sent it, the reflector
    val streamType: Char = ' ', // M17: V voice (3200), W voice + data (1600), D data, P packet, ' ' not yet known
    val can: Int = -1,         // M17 channel access number
    val signed: Boolean = false, // M17: signed stream (the signature is not checked)
) {
    val running: Boolean get() = end == 0L
    val seconds: Long get() = ((if (end == 0L) System.currentTimeMillis() else end) - start) / 1000
}

/** Turns the engine's events into a call log; keeps the IDs of the last header per slot. */
class DigitalVoiceRunner(private val scope: CoroutineScope) {
    private val _calls = MutableStateFlow<List<VoiceCall>>(emptyList())
    val calls: StateFlow<List<VoiceCall>> = _calls
    private var job: Job? = null
    private var mode = VoiceMode.DMR
    private val lastHeader = mutableMapOf<Int, VoiceCall>()
    /** Frequency new calls are logged with (the channel scan changes it). */
    @Volatile var freq: Long = 0

    /** Starts polling the native DMR/dPMR decoder for [m]. */
    fun start(m: VoiceMode) {
        stop()
        mode = m
        NativeSdr.setDmrDecoder(m == VoiceMode.DMR)
        NativeSdr.setDpmrDecoder(m == VoiceMode.DPMR)
        NativeSdr.setM17Decoder(m == VoiceMode.M17)
        job = scope.launch {
            while (isActive) {
                NativeSdr.digitalVoicePoll().lineSequence().filter { it.isNotBlank() }.forEach { handle(it) }
                delay(200)
            }
        }
    }

    /** Stops polling. */
    fun stop() {
        job?.cancel()
        job = null
        if (NativeSdr.loaded) {
            NativeSdr.setDmrDecoder(false)
            NativeSdr.setDpmrDecoder(false)
            NativeSdr.setM17Decoder(false)
        }
        val now = System.currentTimeMillis()
        _calls.value = _calls.value.map { if (it.running) it.copy(end = now) else it }
    }

    /** Forgets the call list. */
    fun clear() {
        _calls.value = _calls.value.filter { it.running }
    }

    /** Takes one native record (D|… DMR, P|… dPMR, M|… M17) and updates the call list. */
    internal fun handle(line: String, now: Long = System.currentTimeMillis()) {
        val p = line.split('|')
        if (p.size < 2) return
        val list = _calls.value.toMutableList()
        if (p[0] == "D" && p.size >= 7) {
            val slot = p[2].toIntOrNull() ?: 0
            val cc = p[3].toIntOrNull() ?: -1
            val src = p[4].takeIf { it != "0" } ?: ""
            val dst = p[5].takeIf { it != "0" } ?: ""
            val group = p[6] == "1"
            val enc = p.getOrNull(7) == "1"
            val position = if (p.getOrNull(8).isNullOrEmpty() || p.getOrNull(9).isNullOrEmpty()) "" else "${p[8]}, ${p[9]}"
            val alias = p.getOrNull(10) ?: ""
            val i = list.indexOfFirst { it.running && it.mode == VoiceMode.DMR && it.slot == slot }
            when (p[1]) {
                "H" -> {
                    val h = VoiceCall(VoiceMode.DMR, now, slot = slot, colorCode = cc, source = src, target = dst, group = group, encrypted = enc, alias = alias, position = position)
                    lastHeader[slot] = h
                    if (i >= 0) list[i] = list[i].copy(source = src, target = dst, group = group, colorCode = cc, encrypted = enc, alias = alias, position = position)
                }
                "V" -> if (i < 0) {
                    val h = lastHeader[slot]?.takeIf { now - it.start < 3000 }
                    list.add(0, VoiceCall(VoiceMode.DMR, now, slot = slot, colorCode = h?.colorCode ?: -1, source = h?.source ?: "", target = h?.target ?: "", group = h?.group ?: true, freq = freq, encrypted = h?.encrypted ?: false))
                }
                "E" -> if (i >= 0) list[i] = list[i].copy(end = now, source = list[i].source.ifEmpty { src }, target = list[i].target.ifEmpty { dst }, encrypted = list[i].encrypted || enc)
            }
        } else if (p[0] == "P" && p.size >= 4) {
            val i = list.indexOfFirst { it.running && it.mode == VoiceMode.DPMR }
            when (p[1]) {
                "V" -> if (i < 0) list.add(0, VoiceCall(VoiceMode.DPMR, now, target = p[2], source = p[3], freq = freq))
                "I" -> if (i >= 0) list[i] = list[i].copy(target = p[2].ifEmpty { list[i].target }, source = p[3].ifEmpty { list[i].source })
                "E" -> if (i >= 0) list[i] = list[i].copy(end = now, target = p[2].ifEmpty { list[i].target }, source = p[3].ifEmpty { list[i].source })
            }
        } else if (p[0] == "M" && p.size >= 13) {
            // Every record tells all that is known of the transmission: V starts one (a running
            // one whose end was missed ends there), H adds to it, E ends it.
            val heard = m17Call(p, now)
            val i = list.indexOfFirst { it.running && it.mode == VoiceMode.M17 }
            when (p[1]) {
                "V" -> {
                    if (i >= 0) list[i] = list[i].copy(end = now)
                    list.add(0, heard)
                }
                "H", "E" -> {
                    val done = if (p[1] == "E") heard.copy(end = now) else heard
                    if (i >= 0) list[i] = done.copy(start = list[i].start, freq = list[i].freq) else list.add(0, done)
                }
            }
        }
        _calls.value = list.take(300)
    }

    /** M|kind|source|destination|type|CAN|encrypted|signed|latitude|longitude|originator|reflector|text */
    private fun m17Call(p: List<String>, now: Long): VoiceCall {
        val src = airUtf8(p[2], 12)
        val originator = airUtf8(p[10], 12)
        val reflector = airUtf8(p[11], 12)
        val lat = p[8].toDoubleOrNull()
        val lon = p[9].toDoubleOrNull()
        val valid = lat != null && lon != null && lat in -90.0..90.0 && lon in -180.0..180.0
        return VoiceCall(
            VoiceMode.M17, now, freq = freq,
            // a repeater or gateway sends with its own callsign and names the one who talks
            source = originator.ifEmpty { src },
            target = airUtf8(p[3], 12),
            via = if (originator.isEmpty()) emptyList() else listOf(src, reflector),
            streamType = p[4].firstOrNull()?.takeIf { it in "VWDP" } ?: ' ',
            can = p[5].toIntOrNull()?.takeIf { it in 0..15 } ?: -1,
            encrypted = p[6] == "1",
            signed = p[7] == "1",
            position = if (valid) "${p[8]}, ${p[9]}" else "",
            text = airUtf8(p[12], 52),
        )
    }
}

/**
 * Text received over the air (UTF-8) for display: control and format characters (line breaks,
 * direction overrides, zero-width marks) become spaces, runs of spaces one, at most [max]
 * characters, no outer blanks.
 */
internal fun airUtf8(s: String, max: Int): String {
    val sb = StringBuilder()
    var i = 0
    while (i < s.length && sb.length < max) {
        val cp = s.codePointAt(i)
        i += Character.charCount(cp)
        val t = Character.getType(cp)
        val bad = Character.isISOControl(cp) || t == Character.FORMAT.toInt() || t == Character.SURROGATE.toInt() ||
            t == Character.PRIVATE_USE.toInt() || t == Character.UNASSIGNED.toInt() || t == Character.LINE_SEPARATOR.toInt() ||
            t == Character.PARAGRAPH_SEPARATOR.toInt()
        if (bad || Character.isWhitespace(cp)) {
            if (sb.isNotEmpty() && sb.last() != ' ') sb.append(' ')
        } else {
            sb.appendCodePoint(cp)
        }
    }
    return sb.toString().trim()
}
