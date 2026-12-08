// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** One VDL2 frame: AVLC addresses and, for ACARS over VDL2, the message fields. */
data class Vdl2Message(
    val time: Long,
    val freq: Long,
    val src: String,          // 24-bit address as hex
    val srcAircraft: Boolean,
    val dst: String,
    val kind: Char,           // I, S, U (U = link management, e.g. XID)
    val acars: Boolean,
    val registration: String,
    val label: String,
    val flight: String,
    val text: String,
    val levelDb: Float,
) {
    /** Downlink = sent by the aircraft. */
    val downlink: Boolean get() = srcAircraft
    /** The aircraft's ICAO address (source or destination). */
    val aircraft: String get() = if (srcAircraft) src else dst
}

/** Polls the native VDL2 decoder while the function runs. */
class Vdl2Runner(private val scope: CoroutineScope) {
    private val _messages = MutableStateFlow<List<Vdl2Message>>(emptyList())
    val messages: StateFlow<List<Vdl2Message>> = _messages
    private var job: Job? = null
    private var freq = 0L

    /** Starts polling the native VDL2 decoder on [freqHz]. */
    fun start(freqHz: Long) {
        stop()
        freq = freqHz
        Engine.setVdl2Decoder(true)
        job = scope.launch {
            while (isActive) {
                pollRound("VDL2") { handle(Engine.vdl2Poll()) }
                delay(300)
            }
        }
    }

    /** Stops polling. */
    fun stop() {
        job?.cancel()
        job = null
        if (Engine.loaded) Engine.setVdl2Decoder(false)
    }

    /** Forgets all messages. */
    fun clear() {
        _messages.value = emptyList()
    }

    /** Records separated by 0x1E, fields by 0x1F (see jni.cpp vdl2Poll). */
    internal fun handle(raw: ByteArray) {
        if (raw.isEmpty()) return
        val now = System.currentTimeMillis()
        val list = String(raw, Charsets.ISO_8859_1).split('\u001e').filter { it.isNotEmpty() }.mapNotNull { r ->
            val f = r.split('\u001f')
            if (f.size < 11) return@mapNotNull null
            Vdl2Message(
                now, freq, f[0], f[1] == "1", f[2], f[4].firstOrNull() ?: '?', f[5] == "1",
                f[6].trim(), f[7], f[8].trim(), f[9].trim(), f[10].toFloatOrNull() ?: 0f,
            )
        }
        if (list.isNotEmpty()) _messages.value = (list.reversed() + _messages.value).take(1000)
    }
}
