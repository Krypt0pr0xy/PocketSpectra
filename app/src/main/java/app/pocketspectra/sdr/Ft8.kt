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
 * FT8 (15 s time slots) and FT4 (7.5 s), both starting at the full minute UTC, and Q65, whose slots have the
 * length the stations agree on ([Q65Setup]). [id] is the engine's number of the mode.
 */
enum class Ft8Mode(val label: String, val slotMs: Long, val id: Int) {
    FT8("FT8", 15_000, 0),
    FT4("FT4", 7_500, 1),
    Q65("Q65", 30_000, 4);

    /** Start (UTC ms) of the slot [nowMs] lies in. */
    fun slotStart(nowMs: Long): Long = nowMs - Math.floorMod(nowMs, slotMs)

    /** How far the slot of [nowMs] has run, 0..1. */
    fun slotProgress(nowMs: Long): Float = progress(nowMs, slotMs)

    companion object {
        /** The same for slots of [slotMs]. */
        fun progress(nowMs: Long, slotMs: Long): Float = Math.floorMod(nowMs, slotMs).toFloat() / slotMs
    }
}

/** Q65: length of the time slots in s and submode A to E, the spacing of the tones: "30A". */
data class Q65Setup(val period: Int = 30, val submode: Char = 'A') {
    val label get() = "$period$submode"
    val slotMs get() = period * 1000L
    /** For Engine.ft8Start. */
    val id get() = Ft8Mode.Q65.id + 16 * (submode - 'A') + 256 * period

    companion object {
        val PERIODS = listOf(15, 30, 60, 120)

        /** The submodes whose 65 tones fit into the audio of an SSB receiver; the ones in use are among them. */
        fun submodes(period: Int): CharRange = 'A'..when (period) { 15 -> 'C'; 30 -> 'D'; else -> 'E' }

        /** Another slot length with the submode kept as far as it goes. */
        fun of(period: Int, submode: Char) = Q65Setup(period, submode.coerceIn('A', submodes(period).last))

        fun parse(s: String): Q65Setup? {
            val period = s.dropLast(1).toIntOrNull()?.takeIf { it in PERIODS } ?: return null
            return if (s.last() in submodes(period)) Q65Setup(period, s.last()) else null
        }
    }
}

/** Dial frequencies (USB) of one amateur band; FT4 has none on 160 m, Q65 only from 6 m up. */
data class Ft8Band(val name: String, val ft8: Long?, val ft4: Long?, val q65: Long? = null) {
    fun freq(mode: Ft8Mode): Long? = when (mode) {
        Ft8Mode.FT8 -> ft8
        Ft8Mode.FT4 -> ft4
        Ft8Mode.Q65 -> q65
    }
}

/**
 * Standard working frequencies 160 m to 6 m and 2 m: the default frequency list of WSJT-X
 * (models/FrequencyList.cpp, FrequencyList_v2_101, entries for all IARU regions; of the two
 * FT8 frequencies on 6 m the general one). Q65: the same list, up to where the usual sticks receive.
 */
val FT8_BANDS = listOf(
    Ft8Band("160 m", 1_840_000, null),
    Ft8Band("80 m", 3_573_000, 3_575_000),
    Ft8Band("40 m", 7_074_000, 7_047_500),
    Ft8Band("30 m", 10_136_000, 10_140_000),
    Ft8Band("20 m", 14_074_000, 14_080_000),
    Ft8Band("17 m", 18_100_000, 18_104_000),
    Ft8Band("15 m", 21_074_000, 21_140_000),
    Ft8Band("12 m", 24_915_000, 24_919_000),
    Ft8Band("10 m", 28_074_000, 28_180_000),
    Ft8Band("6 m", 50_313_000, 50_318_000, 50_275_000),
    Ft8Band("2 m", 144_174_000, 144_170_000, 144_116_000),
    Ft8Band("70 cm", null, null, 432_065_000),
    Ft8Band("23 cm", null, null, 1_296_065_000),
)

/**
 * One decoded message: [time] is the start of its slot, [freq] the audio frequency above the dial frequency.
 * [slots] (Q65): how many time slots were averaged for it.
 */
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
    val slots: Int = 1,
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
 * FT8/FT4/Q65 reception: the native side collects the audio of the USB receiver per time slot
 * and decodes it with ft8_lib or, for Q65, its own receiver (Engine.ft8Pump / ft8Decode). This class runs the pump, turns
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

    /** Starts collecting slots, of Q65 with [q65]; [home] (the phone's position) gives distance and bearing. */
    fun start(mode: Ft8Mode, home: Pair<Double, Double>?, q65: Q65Setup = Q65Setup()) {
        stop()
        this.home = home
        this.mode = mode
        val slotMs = if (mode == Ft8Mode.Q65) q65.slotMs else mode.slotMs
        _slots.value = 0
        Engine.ft8Start(if (mode == Ft8Mode.Q65) q65.id else mode.id)
        Engine.setAudioTap(true)
        job = scope.launch(Dispatchers.Default) {
            while (isActive) {
                // a finished slot is decoded beside the pump: the next slot keeps filling
                if (Engine.ft8Pump(clock())) launch {
                    val t0 = System.nanoTime()
                    val n = handle(Engine.ft8Decode())
                    val ms = (System.nanoTime() - t0) / 1_000_000
                    // the first slot shows what the phone needs; later only a decode that takes too long
                    if (n >= 0 && (_slots.value == 1 || ms > slotMs / 4)) AppLog.i("${mode.label}: Slot mit $n Nachrichten in $ms ms dekodiert")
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
     * "snr|dt|freq|text" per message, for Q65 "snr|dt|freq|slots averaged|text". Returns the number of messages, -1 if no slot was decoded.
     */
    @Synchronized
    internal fun handle(out: String): Int {
        val lines = out.lines().filter { it.isNotEmpty() }
        val time = lines.firstOrNull()?.toLongOrNull() ?: return -1
        _slots.value++
        val msgs = lines.drop(1).mapNotNull { line ->
            val n = if (mode == Ft8Mode.Q65) 5 else 4
            val f = line.split('|', limit = n)
            if (f.size < n) return@mapNotNull null
            val p = Ft8Parser.parse(f[n - 1])
            val pos = p.grid?.let(Maidenhead::toLatLon)
            val db = if (pos != null) home?.let { AdsbRunner.distanceBearing(it.first, it.second, pos.first, pos.second) } else null
            Ft8Message(
                time, f[0].toIntOrNull() ?: return@mapNotNull null, f[1].toFloatOrNull() ?: 0f, f[2].toFloatOrNull()?.roundToInt() ?: 0,
                f[n - 1], p.call, p.grid, p.cq, db?.first, db?.second?.roundToInt(), if (n == 5) f[3].toIntOrNull() ?: 1 else 1,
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
