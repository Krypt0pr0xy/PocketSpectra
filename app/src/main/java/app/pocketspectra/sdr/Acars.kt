// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.i18n.tr

import app.pocketspectra.AppLog
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** One ACARS block (ARINC 618). */
data class AcarsMessage(
    val time: Long,
    val freq: Long,
    val levelDb: Int,
    val mode: Char,
    val registration: String,
    val ack: Char?,
    val label: String,
    val blockId: Char,
    val msgNo: String?,
    val flight: String?,
    val text: String,
    val more: Boolean,
    val parityErrors: Int,
) {
    /** Messages from the aircraft carry a digit as block id, ground uplinks a letter. */
    val downlink get() = blockId.isDigit()
}

/** Splits an ACARS block into its fields (mode, registration, label, block id, flight, text). */
object AcarsParser {
    /** [b]: 7-bit characters from the mode character up to (excluding) ETX/ETB. */
    fun parse(b: ByteArray, freq: Long, level: Int, more: Boolean, parity: Int, time: Long = System.currentTimeMillis()): AcarsMessage? {
        if (b.size < 12) return null
        fun ch(i: Int) = (b[i].toInt() and 0x7F).toChar()
        val reg = String(CharArray(7) { ch(1 + it) }).trimStart('.').trim()
        val ack = ch(8).takeIf { it != '\u0015' }
        val label = String(charArrayOf(ch(9), if (b[10].toInt() == 0x7F) 'd' else ch(10)))
        val bid = ch(11)
        var text = ""
        if (b.size > 12 && b[12].toInt() == 0x02) {
            text = String(CharArray(b.size - 13) { ch(13 + it) })
        }
        var msgNo: String? = null
        var flight: String? = null
        if (bid.isDigit() && text.length >= 10) {
            msgNo = text.substring(0, 4)
            flight = text.substring(4, 10).trim().ifEmpty { null }
            text = text.substring(10)
        }
        // printable text: keep line breaks, drop other control characters
        text = text.map { c -> if (c == '\r' || c == '\n' || c >= ' ') c else ' ' }.joinToString("").replace("\r\n", "\n").replace('\r', '\n').trim()
        return AcarsMessage(time, freq, level, ch(0), reg, ack, label, bid, msgNo, flight, text, more, parity)
    }

    /** German description of common ACARS labels (message types). */
    fun labelName(l: String): String? = when (l) {
        "_d" -> tr("Leermeldung (Verbindung halten)")
        "Q0" -> tr("Verbindungstest")
        "SQ" -> tr("Kennung der Bodenstation")
        "SA" -> tr("Systemmeldung (Datenlink-Status)")
        "H1" -> tr("Bordsystem / Crew-Nachricht")
        "5Z" -> tr("Airline-Nachricht")
        "C1" -> tr("Nachricht an das Cockpit")
        "B6" -> tr("Flugsicherung (ADS-C)")
        "A6" -> tr("Flugsicherung (ADS-C-Anfrage)")
        "B9", "A9" -> tr("ATIS-Anfrage")
        "BA", "AA" -> tr("Flugsicherung (CPDLC)")
        else -> null
    }
}

/** European ACARS channels; all fit into the 960 kHz the stick delivers. */
val ACARS_CHANNELS_EU = longArrayOf(131_525_000, 131_725_000, 131_825_000, 131_850_000)
const val ACARS_CENTER_EU = 131_675_000L

/** Collects ACARS messages from the native receiver while the ACARS function runs. */
class AcarsRunner(private val scope: CoroutineScope) {
    private val _messages = MutableStateFlow<List<AcarsMessage>>(emptyList())
    val messages: StateFlow<List<AcarsMessage>> = _messages
    private val _levels = MutableStateFlow(FloatArray(0))
    val levels: StateFlow<FloatArray> = _levels
    private var job: Job? = null

    /** Starts polling the native receiver (the engine is already in ACARS mode). */
    fun start() {
        job?.cancel()
        job = scope.launch {
            while (isActive) {
                pollRound("ACARS") {
                    poll()
                    _levels.value = Engine.acarsLevels()
                }
                delay(500)
            }
        }
        AppLog.i("ACARS-Empfang gestartet")
    }

    /** Stops polling; collected messages stay visible. */
    fun stop() {
        job?.cancel()
        job = null
        _levels.value = FloatArray(0)
    }

    /** Deletes all collected messages. */
    fun clear() {
        _messages.value = emptyList()
    }

    /** Reads the byte records from Engine.acarsPoll() (layout in jni.cpp) and parses them. */
    private fun poll() {
        val raw = Engine.acarsPoll()
        var i = 0
        val add = ArrayList<AcarsMessage>()
        while (i + 13 <= raw.size) {
            var freq = 0L
            for (k in 0 until 8) freq = freq or ((raw[i + k].toLong() and 0xFF) shl (8 * k))
            val level = raw[i + 8].toInt()
            val parity = raw[i + 9].toInt() and 0xFF
            val more = raw[i + 10].toInt() != 0
            val len = (raw[i + 11].toInt() and 0xFF) or ((raw[i + 12].toInt() and 0xFF) shl 8)
            if (i + 13 + len > raw.size) break
            AcarsParser.parse(raw.copyOfRange(i + 13, i + 13 + len), freq, level, more, parity)?.let { add += it }
            i += 13 + len
        }
        if (add.isEmpty()) return
        // only the count: registrations and message texts do not belong in a shareable log
        if (add.isNotEmpty()) AppLog.i("ACARS: ${add.size} neue Meldung(en)")
        _messages.value = (add.reversed() + _messages.value).take(500)
    }
}
