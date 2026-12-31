// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.AppLog
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlin.math.roundToInt

/**
 * FT8 (15 s time slots) and FT4 (7.5 s), both starting at the full minute UTC, and the slow modes for long
 * and medium wave, FST4 (contacts) and FST4W (beacons like WSPR), whose stations agree on one of several
 * slot lengths ([periods], s; [slotMs] is the one offered first). All slots count from midnight UTC.
 * [id] is the engine's number of the mode.
 */
enum class Ft8Mode(val label: String, val slotMs: Long, val id: Int, val periods: List<Int> = emptyList()) {
    FT8("FT8", 15_000, 0),
    FT4("FT4", 7_500, 1),
    FST4("FST4", 60_000, 6, listOf(15, 30, 60, 120, 300, 900, 1800)),
    FST4W("FST4W", 120_000, 7, listOf(120, 300, 900, 1800));

    /** Length of a slot with the chosen period ([periodS], only for a mode that has several). */
    fun slotMs(periodS: Int): Long = if (periodS in periods) periodS * 1000L else slotMs

    /** Start (UTC ms) of the slot [nowMs] lies in. */
    fun slotStart(nowMs: Long, periodS: Int = 0): Long = nowMs - Math.floorMod(nowMs, slotMs(periodS))

    /** How far the slot of [nowMs] has run, 0..1. */
    fun slotProgress(nowMs: Long, periodS: Int = 0): Float = Math.floorMod(nowMs, slotMs(periodS)).toFloat() / slotMs(periodS)
}

/** Dial frequencies (USB) of one amateur band; FT4 has none on 160 m, FST4 and FST4W only have the lowest three bands. */
data class Ft8Band(val name: String, val ft8: Long?, val ft4: Long?, val fst4: Long? = null, val fst4w: Long? = null) {
    fun freq(mode: Ft8Mode): Long? = when (mode) {
        Ft8Mode.FT8 -> ft8
        Ft8Mode.FT4 -> ft4
        Ft8Mode.FST4 -> fst4
        Ft8Mode.FST4W -> fst4w
    }
}

/**
 * Standard working frequencies 160 m to 6 m and 2 m, for FST4 and FST4W 2200 m to 160 m: the default frequency list of WSJT-X
 * (models/FrequencyList.cpp, FrequencyList_v2_101, entries for all IARU regions; of the two
 * FT8 frequencies on 6 m the general one).
 */
val FT8_BANDS = listOf(
    Ft8Band("2200 m", null, null, 136_000, 136_000),
    Ft8Band("630 m", null, null, 474_200, 474_200),
    Ft8Band("160 m", 1_840_000, null, 1_839_000, 1_836_800),
    Ft8Band("80 m", 3_573_000, 3_575_000),
    Ft8Band("40 m", 7_074_000, 7_047_500),
    Ft8Band("30 m", 10_136_000, 10_140_000),
    Ft8Band("20 m", 14_074_000, 14_080_000),
    Ft8Band("17 m", 18_100_000, 18_104_000),
    Ft8Band("15 m", 21_074_000, 21_140_000),
    Ft8Band("12 m", 24_915_000, 24_919_000),
    Ft8Band("10 m", 28_074_000, 28_180_000),
    Ft8Band("6 m", 50_313_000, 50_318_000),
    Ft8Band("2 m", 144_174_000, 144_170_000),
)

/** One decoded message: [time] is the start of its slot, [freq] the audio frequency above the dial frequency. */
data class Ft8Message(
    val time: Long,
    val snr: Int,
    val dt: Float,
    val freq: Int,
    val text: String,
    val call: String? = null,   // the sending station, when the message names it
    val grid: String? = null,   // its locator, when the message carries one
    val cq: Boolean = false,
    val distanceKm: Double? = null,
    val bearing: Int? = null,
)

/** A station heard in this session. */
data class Ft8Station(
    val call: String,
    val grid: String? = null,
    val lastHeard: Long = 0,
    val bestSnr: Int = 0,
    val count: Int = 0,
    val distanceKm: Double? = null,
    val bearing: Int? = null,
)

/** Maidenhead locators ("JN48", "JN48PT"). */
object Maidenhead {
    /** Centre of the 4 or 6 character square as latitude and longitude, null if it is no locator. */
    fun toLatLon(grid: String): Pair<Double, Double>? {
        val g = grid.uppercase()
        if (g.length != 4 && g.length != 6) return null
        if (g[0] !in 'A'..'R' || g[1] !in 'A'..'R' || !g[2].isDigit() || !g[3].isDigit()) return null
        var lon = (g[0] - 'A') * 20.0 - 180 + (g[2] - '0') * 2.0
        var lat = (g[1] - 'A') * 10.0 - 90 + (g[3] - '0')
        if (g.length == 6) {
            if (g[4] !in 'A'..'X' || g[5] !in 'A'..'X') return null
            lon += (g[4] - 'A' + 0.5) / 12
            lat += (g[5] - 'A' + 0.5) / 24
        } else {
            lon += 1.0
            lat += 0.5
        }
        return lat to lon
    }
}

/**
 * Who sent a message and from where, for the standard messages: "CQ [DX] CALL GRID",
 * "CALL1 CALL2 GRID" (reply), "CALL1 CALL2 [R]-12 / RRR / RR73 / 73" (report, end). The sender
 * is the second callsign. Free text, telemetry and contest messages stay text only.
 */
object Ft8Parser {
    data class Parsed(val call: String?, val grid: String?, val cq: Boolean)

    // prefix, digit, up to four letters, with an optional prefix or suffix after a stroke
    private val callRe = Regex("""^([A-Z0-9]{1,4}/)?[A-Z0-9]{0,6}[0-9][A-Z]{1,4}(/[A-Z0-9]{1,4})?$""")
    private val gridRe = Regex("""^[A-R]{2}[0-9]{2}$""")

    /** A callsign in full; one known only by its hash comes as "<CALL>", an unknown one as "<...>". */
    private fun call(token: String): String? =
        token.removeSurrounding("<", ">").takeIf { it.length in 3..11 && callRe.matches(it) }

    /** "RR73" has the form of a locator but ends a contact. */
    private fun grid(token: String): String? = token.takeIf { gridRe.matches(it) && it != "RR73" }

    /** A beacon of FST4W: "CALL GRID dBm", "PREFIX/CALL dBm" or "<CALL> GRID6"; [Pair.second]: the text with the unit of the power. */
    fun parseBeacon(text: String): Pair<Parsed, String> {
        val t = text.split(' ')
        val grid = t.getOrNull(1)?.takeIf { Maidenhead.toLatLon(it) != null }
        return Parsed(t[0].removeSurrounding("<", ">").takeIf { it != "..." }, grid, false) to if (t.last().toIntOrNull() != null) "$text dBm" else text
    }

    fun parse(text: String): Parsed {
        val t = text.trim().split(' ').filter { it.isNotEmpty() }
        if (t.size !in 2..4) return Parsed(null, null, false)
        val cq = t[0] == "CQ"
        // after CQ an optional word ("DX", "TEST", "POTA", three digits), then the caller
        val at = if (cq && t.size > 2 && call(t[1]) == null) 2 else 1
        val sender = call(t[at]) ?: return Parsed(null, null, cq)
        if (!cq && t[0] != "DE" && t[0] != "QRZ" && t[0] != "<...>" && call(t[0]) == null) return Parsed(null, null, false)
        return Parsed(sender, t.getOrNull(t.size - 1)?.takeIf { t.size > at + 1 }?.let(::grid), cq)
    }
}

/**
 * FT8/FT4/FST4 reception: the native side collects the audio of the USB receiver per time slot
 * and decodes it with ft8_lib or, for FST4 and FST4W, its own decoder (Engine.ft8Pump / ft8Decode). This class runs the pump, turns
 * the decoder's lines into messages and keeps the list of stations heard. [clock] is the
 * phone's UTC time: the slots follow it.
 */
class Ft8Runner(private val scope: CoroutineScope, val clock: () -> Long = System::currentTimeMillis) {
    private val _messages = MutableStateFlow<List<Ft8Message>>(emptyList())
    /** Newest slot first, within a slot by audio frequency. */
    val messages: StateFlow<List<Ft8Message>> = _messages
    private val _stations = MutableStateFlow<List<Ft8Station>>(emptyList())
    /** Last heard first. */
    val stations: StateFlow<List<Ft8Station>> = _stations
    private val _slots = MutableStateFlow(0)
    /** Slots decoded since the start. */
    val slots: StateFlow<Int> = _slots
    private val _paused = MutableStateFlow(false)
    /** The lists stand still (reception goes on, what is decoded meanwhile is dropped). */
    val paused: StateFlow<Boolean> = _paused
    var home: Pair<Double, Double>? = null
        internal set
    /** What is received; [start] sets it. */
    internal var mode = Ft8Mode.FT8
    private var job: Job? = null

    /** Starts collecting slots; [home] (the phone's position) gives distance and bearing, [periodS] is the slot length of FST4 and FST4W. */
    fun start(mode: Ft8Mode, home: Pair<Double, Double>?, periodS: Int = 0) {
        stop()
        this.home = home
        this.mode = mode
        _slots.value = 0
        Engine.ft8Start(mode.id, periodS)
        Engine.setAudioTap(true)
        job = scope.launch(Dispatchers.Default) {
            while (isActive) {
                // a finished slot is decoded beside the pump: the next slot keeps filling
                if (Engine.ft8Pump(clock())) launch {
                    val t0 = System.nanoTime()
                    val n = handle(Engine.ft8Decode())
                    val ms = (System.nanoTime() - t0) / 1_000_000
                    // the first slot shows what the phone needs; later only a decode that takes too long
                    if (n >= 0 && (_slots.value == 1 || ms > mode.slotMs(periodS) / 4)) AppLog.i("${mode.label}: Slot mit $n Nachrichten in $ms ms dekodiert")
                }
                delay(PUMP_MS)
            }
        }
    }

    /** Stops the pump and the audio tap; the lists stay. */
    fun stop() {
        job?.cancel()
        job = null
        Engine.setAudioTap(false)
    }

    fun setPaused(on: Boolean) {
        _paused.value = on
    }

    /** Forgets all messages and stations. */
    fun clear() {
        _messages.value = emptyList()
        _stations.value = emptyList()
    }

    /**
     * Takes the text of Engine.ft8Decode: the slot start (UTC ms) in the first line, then
     * "snr|dt|freq|text" per message. Returns the number of messages, -1 if no slot was decoded.
     */
    @Synchronized
    internal fun handle(out: String): Int {
        val lines = out.lines().filter { it.isNotEmpty() }
        val time = lines.firstOrNull()?.toLongOrNull() ?: return -1
        _slots.value++
        val msgs = lines.drop(1).mapNotNull { line ->
            val f = line.split('|', limit = 4)
            if (f.size < 4) return@mapNotNull null
            val (p, text) = if (mode == Ft8Mode.FST4W) Ft8Parser.parseBeacon(f[3]) else Ft8Parser.parse(f[3]) to f[3]
            val pos = p.grid?.let(Maidenhead::toLatLon)
            val db = if (pos != null) home?.let { AdsbRunner.distanceBearing(it.first, it.second, pos.first, pos.second) } else null
            Ft8Message(
                time, f[0].toIntOrNull() ?: return@mapNotNull null, f[1].toFloatOrNull() ?: 0f, f[2].toFloatOrNull()?.roundToInt() ?: 0,
                text, p.call, p.grid, p.cq, db?.first, db?.second?.roundToInt(),
            )
        }.sortedBy { it.freq }
        if (_paused.value) return msgs.size
        _messages.value = (msgs + _messages.value).take(MAX_MESSAGES)
        var list = _stations.value
        for (m in msgs) {
            val call = m.call ?: continue
            val old = list.firstOrNull { it.call == call }
            // a message without locator keeps the one heard before
            val st = Ft8Station(
                call, m.grid ?: old?.grid, time, maxOf(m.snr, old?.bestSnr ?: Int.MIN_VALUE), (old?.count ?: 0) + 1,
                m.distanceKm ?: old?.distanceKm, m.bearing ?: old?.bearing,
            )
            list = listOf(st) + list.filter { it.call != call }
        }
        _stations.value = list.take(MAX_STATIONS)
        return msgs.size
    }

    private companion object {
        const val PUMP_MS = 50L
        const val MAX_MESSAGES = 400
        const val MAX_STATIONS = 500
    }
}
