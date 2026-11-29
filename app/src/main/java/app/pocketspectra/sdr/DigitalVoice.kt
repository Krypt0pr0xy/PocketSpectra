// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** Digital voice standard. */
enum class VoiceMode(val label: String) { DMR("DMR"), DPMR("dPMR") }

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
    val position: String = "", // DMR: "latitude, longitude" in degrees the radio sent with its voice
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
        }
        val now = System.currentTimeMillis()
        _calls.value = _calls.value.map { if (it.running) it.copy(end = now) else it }
    }

    /** Forgets the call list. */
    fun clear() {
        _calls.value = _calls.value.filter { it.running }
    }

    /** Takes one native record (D|… for DMR, P|… for dPMR) and updates the call list. */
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
        }
        _calls.value = list.take(300)
    }
}
