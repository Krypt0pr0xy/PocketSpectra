// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlin.math.abs
import kotlin.math.log10

/** What a TETRA base station broadcasts about itself (SYNC and SYSINFO, ETSI EN 300 392-2). */
data class TetraCell(
    val valid: Boolean = false,
    val mcc: Int = 0,
    val mnc: Int = 0,
    val colour: Int = 0,
    val systemCode: Int = 0,
    val sharing: Int = 0,
    val cellLoad: Int = 0,
    val neighbourBcast: Int = 0,
    val lateEntry: Boolean = false,
    val tn: Int = 0,
    val fn: Int = 0,
    val mn: Int = 0,
    val sysinfo: Boolean = false,
    val dlHz: Long = 0,
    val la: Int = 0,
    val bsService: Int = 0,
    val rxlevMin: Int = 0,
    val txMax: Int = 0,
    val ccFlag: Boolean = false,
    val hyperframe: Int = 0,
    // further SYSINFO fields (table 21.65): codes as broadcast
    val band: Int = 0,
    val carrier: Int = 0,
    val offset: Int = 0,
    val duplex: Int = 0,
    val reverse: Boolean = false,
    val secondaryCch: Int = 0,
    val accessParam: Int = 0,
    val dlTimeout: Int = 0,
    // the first three flags of the security information in the extended services broadcast
    // (optional field 11 of SYSINFO, EN 300 392-7 A.8.77); nothing about keys is read
    val extServices: Boolean = false,
    val authRequired: Boolean = false,
    val class1: Boolean = false,
    val class3: Boolean = false,
) {
    /** BS service details (table 18.26), bit 11 first. */
    fun service(bit: Int) = (bsService shr bit) and 1 == 1
    val encrypted: Boolean get() = sysinfo && service(TetraService.ENCRYPTION.bit)
    /** Minimum receive level for access: -125 dBm in 5 dB steps (table 21.65). */
    val rxlevMinDbm: Int get() = -125 + 5 * rxlevMin
    /** Mobile transmit power limit (table 21.65): 1 = 15 dBm ... 7 = 45 dBm, 0 reserved. */
    val txMaxDbm: Int? get() = if (txMax in 1..7) 10 + 5 * txMax else null
    /** Carrier offset of [offset] (table 21.65): 0, +6.25, -6.25 or +12.5 kHz. */
    val offsetHz: Int get() = intArrayOf(0, 6250, -6250, 12500)[offset and 3]
    /** Duplex spacing of the band (ETSI TS 100 392-15, table 2), null for a reserved code. */
    val duplexHz: Long? get() = TETRA_DUPLEX_KHZ.getOrNull(duplex)?.getOrNull(band)?.takeIf { it >= 0 }?.let { it * 1000L }
    /** Uplink of the main carrier: the duplex spacing below the downlink, above it in reverse operation. */
    val ulHz: Long? get() = if (!sysinfo || dlHz <= 0) null else duplexHz?.let { if (reverse) dlHz + it else dlHz - it }
    /** ACCESS_PARAMETER for the terminals' open-loop power control: -53 dBm in 2 dB steps. */
    val accessDbm: Int get() = -53 + 2 * accessParam
    /** RADIO_DOWNLINK_TIMEOUT: n x 144 timeslots (about 2 s each step), null = off. */
    val dlTimeoutS: Float? get() = if (dlTimeout == 0) null else dlTimeout * 144 * TETRA_SLOT_S
    /**
     * Security class the cell announces: 1 without air interface encryption (BS service bit off),
     * 2 or 3 from the extended services broadcast; null while it is not known (no SYSINFO yet, or
     * encryption offered but no extended services broadcast received).
     */
    val securityClass: Int? get() = when {
        !sysinfo -> null
        !encrypted -> 1
        !extServices -> null
        class3 -> 3
        else -> 2
    }
    /** Whether [tunedHz] is this cell's main carrier (within half a 25 kHz channel of the announced one). */
    fun isMainCarrier(tunedHz: Long) = sysinfo && sameTetraCarrier(tunedHz, dlHz)
}

/** One timeslot: 255 symbols at 18 kSym/s. */
const val TETRA_SLOT_S = 255f / 18000f

/** A carrier tuned to [tunedHz] is the one at [dlHz] (announced): within half a 25 kHz channel. */
fun sameTetraCarrier(tunedHz: Long, dlHz: Long) = dlHz > 0 && abs(tunedHz - dlHz) < 12_500

/** Duplex spacing in kHz by duplex code (rows) and frequency band (columns), -1 reserved (TS 100 392-15, table 2). */
private val TETRA_DUPLEX_KHZ = arrayOf(
    intArrayOf(-1, 1600, 10000, 10000, 10000, 10000, 10000, -1, -1, -1, -1, -1, -1, -1, -1, -1),
    intArrayOf(-1, 4500, -1, 36000, 7000, -1, -1, -1, 45000, 45000, -1, -1, -1, -1, -1, -1),
    intArrayOf(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
    intArrayOf(-1, -1, -1, 8000, 8000, -1, -1, -1, 18000, 18000, -1, -1, -1, -1, -1, -1),
    intArrayOf(-1, -1, -1, 18000, 5000, -1, 30000, 30000, -1, 39000, -1, -1, -1, -1, -1, -1),
    intArrayOf(-1, -1, -1, -1, 9500, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1),
    IntArray(16) { -1 },
    IntArray(16) { -1 },
)

/** The 12 BS service flags (table 18.26), [bit] counted from the last one. */
enum class TetraService(val bit: Int) {
    REGISTRATION(11), DEREGISTRATION(10), PRIORITY_CELL(9), MINIMUM_MODE(8), MIGRATION(7), SYSTEM_WIDE(6),
    VOICE(5), CIRCUIT_DATA(4), PACKET_DATA(2), ENCRYPTION(1), ADVANCED_LINK(0),
}

data class TetraStats(
    val syncs: Long = 0,
    val sysinfos: Long = 0,
    val crcErrors: Long = 0,
    val bursts: Long = 0,
    val locked: Boolean = false,
    val freqErrHz: Int = 0,
    val quality: Float = 0f,
    val slots: String = "----",
    val burstSlots: Long = 0,           // timeslots passed while locked (the downlink sends a burst in each)
    val syncDue: Long = 0,              // positions where the shown cell must send its SYNC
    val syncHit: Long = 0,              // of them with the SYNC decoded
    val bschBlocks: Long = 0,
    val bschBad: Long = 0,
    val bnchBlocks: Long = 0,
    val bnchBad: Long = 0,
    val evm: Float = 0f,                // RMS error vector magnitude of the symbols, 0..1
)

/**
 * Signal and decoding quality of the tuned carrier over one window of [TetraRunner.WINDOW_MS]:
 * channel level (dBFS at the gain set) and SNR from the receiver, the symbols' error vector
 * magnitude, the share of timeslots with a burst, of SYNC positions with a decoded SYNC and of
 * broadcast blocks (BSCH, BNCH) with a bad CRC. Null where the window had nothing to count.
 */
data class TetraQuality(
    val t: Long,
    val levelDb: Float? = null,
    val snrDb: Float? = null,
    val evm: Float? = null,
    val burstRate: Float? = null,
    val syncRate: Float? = null,
    val crcRate: Float? = null,
) {
    /** Modulation error ratio from the EVM. */
    val merDb: Float? get() = evm?.takeIf { it > 0f }?.let { -20f * log10(it) }

    companion object {
        /** The rates over what was counted from [a] to [b] (both from the same decoder run). */
        fun between(a: TetraStats, b: TetraStats, t: Long, levelDb: Float?, snrDb: Float?): TetraQuality {
            fun rate(n: Long, d: Long) = if (d > 0) (n.toFloat() / d).coerceIn(0f, 1f) else null
            val blocks = b.bschBlocks - a.bschBlocks + b.bnchBlocks - a.bnchBlocks
            return TetraQuality(
                t, levelDb, snrDb,
                evm = b.evm.takeIf { b.bursts > a.bursts },
                burstRate = rate(b.bursts - a.bursts, b.burstSlots - a.burstSlots),
                syncRate = rate(b.syncHit - a.syncHit, b.syncDue - a.syncDue),
                crcRate = rate(b.bschBad - a.bschBad + b.bnchBad - a.bnchBad, blocks),
            )
        }
    }
}

/**
 * A carrier seen during this session, one entry per network, colour code and tuned frequency, with
 * the main carrier its cell announces ([dlHz]) and its quality when it was last measured.
 */
data class TetraSeen(
    val mcc: Int, val mnc: Int, val colour: Int, val la: Int, val tunedHz: Long, val dlHz: Long, val encrypted: Boolean, val first: Long, val last: Long,
    val levelDb: Float? = null, val evm: Float? = null, val syncRate: Float? = null,
)

/** A cell of the list (network, colour code and announced main carrier) with the carriers it was received on. */
data class TetraSeenCell(val mcc: Int, val mnc: Int, val colour: Int, val la: Int, val dlHz: Long, val encrypted: Boolean, val last: Long, val carriers: List<TetraSeen>) {
    /** The announced main carrier was itself received; false: announced, not seen (yet). */
    val mainSeen: Boolean get() = carriers.any { sameTetraCarrier(it.tunedHz, dlHz) }
    fun isMain(c: TetraSeen) = sameTetraCarrier(c.tunedHz, dlHz)
}

/**
 * The seen carriers by cell: those of the same network and colour code that announce the same main
 * carrier belong together. Newest cell first; in a cell the main carrier first, then by frequency.
 */
fun tetraCellsOnAir(seen: List<TetraSeen>): List<TetraSeenCell> =
    seen.groupBy { listOf(it.mcc.toLong(), it.mnc.toLong(), it.colour.toLong(), it.dlHz) }.values.map { g ->
        val newest = g.maxBy { it.last }
        TetraSeenCell(
            newest.mcc, newest.mnc, newest.colour, newest.la, newest.dlHz, newest.encrypted, newest.last,
            g.sortedWith(compareBy<TetraSeen> { !sameTetraCarrier(it.tunedHz, it.dlHz) }.thenBy { it.tunedHz }),
        )
    }.sortedByDescending { it.last }

/** Polls the native TETRA decoder while the function runs. */
class TetraRunner(private val scope: CoroutineScope) {
    private val _cell = MutableStateFlow(TetraCell())
    val cell: StateFlow<TetraCell> = _cell
    private val _stats = MutableStateFlow(TetraStats())
    val stats: StateFlow<TetraStats> = _stats
    private val _seen = MutableStateFlow<List<TetraSeen>>(emptyList())
    val seen: StateFlow<List<TetraSeen>> = _seen
    private val _quality = MutableStateFlow<List<TetraQuality>>(emptyList())
    /** The tuned carrier's quality, one point per [WINDOW_MS], the last [HISTORY]; empty after a retune. */
    val quality: StateFlow<List<TetraQuality>> = _quality
    private var job: Job? = null
    private var freq = 0L
    private var windowT = 0L                  // start of the current window, 0 = none yet
    private var windowStats = TetraStats()
    private var levelSum = 0.0
    private var levelN = 0
    private var snrSum = 0.0
    private var snrN = 0

    /** Starts the decoder (fresh state) on [freqHz]. */
    fun start(freqHz: Long) {
        stop()
        retune(freqHz)
        Engine.setTetraDecoder(true)
        job = scope.launch {
            while (isActive) {
                pollRound("TETRA") {
                    handle(String(Engine.tetraPoll(), Charsets.ISO_8859_1), System.currentTimeMillis(), Engine.signalDb(), Engine.channelSnr().takeIf { !it.isNaN() })
                }
                delay(400)
            }
        }
    }

    /** Fresh state for the carrier [freqHz]: no cell, no counts, no history (the list stays). */
    internal fun retune(freqHz: Long) {
        freq = freqHz
        _cell.value = TetraCell()
        _stats.value = TetraStats()
        _quality.value = emptyList()
        windowT = 0
    }

    /** Stops polling. */
    fun stop() {
        job?.cancel()
        job = null
        if (Engine.loaded) Engine.setTetraDecoder(false)
    }

    /** Forgets the list of seen cells. */
    fun clear() {
        _seen.value = emptyList()
    }

    /**
     * One state record from jni.cpp tetraPoll (fields separated by 0x1F), with the receiver's channel
     * level [levelDb] and SNR [snrDb] at the time of the poll.
     */
    internal fun handle(raw: String, now: Long, levelDb: Float? = null, snrDb: Float? = null) {
        val f = raw.split('\u001f')
        if (f.size < 48) return
        fun i(k: Int) = f[k].toIntOrNull() ?: 0
        fun l(k: Int) = f[k].toLongOrNull() ?: 0L
        val c = TetraCell(
            i(0) == 1, i(1), i(2), i(3), i(4), i(5), i(6), i(7), i(8) == 1, i(9), i(10), i(11), i(12) == 1, l(13), i(14),
            i(15), i(16), i(17), i(18) == 1, i(19),
            band = i(28), carrier = i(29), offset = i(30), duplex = i(31), reverse = i(32) == 1, secondaryCch = i(33), accessParam = i(34),
            dlTimeout = i(35), extServices = i(36) == 1, authRequired = i(37) == 1, class1 = i(38) == 1, class3 = i(39) == 1,
        )
        _cell.value = c
        val st = TetraStats(
            l(20), l(21), l(22), l(23), i(24) == 1, f[25].toFloatOrNull()?.toInt() ?: 0, f[26].toFloatOrNull() ?: 0f, f[27],
            l(40), l(41), l(42), l(43), l(44), l(45), l(46), f[47].toFloatOrNull() ?: 0f,
        )
        _stats.value = st
        if (c.valid && c.sysinfo) {
            val list = _seen.value
            val idx = list.indexOfFirst { it.mcc == c.mcc && it.mnc == c.mnc && it.colour == c.colour && it.tunedHz == freq }
            _seen.value = if (idx >= 0) {
                list.toMutableList().also { it[idx] = it[idx].copy(last = now, la = c.la, dlHz = c.dlHz, encrypted = c.encrypted) }
            } else {
                listOf(TetraSeen(c.mcc, c.mnc, c.colour, c.la, freq, c.dlHz, c.encrypted, now, now)) + list
            }
        }
        window(c, st, now, levelDb, snrDb)
    }

    /** Collects the poll into the current window; a full window becomes a point of [quality]. */
    private fun window(c: TetraCell, st: TetraStats, now: Long, levelDb: Float?, snrDb: Float?) {
        if (windowT == 0L || st.burstSlots < windowStats.burstSlots || st.syncDue < windowStats.syncDue) {
            windowT = now  // first poll, or the decoder started afresh
            windowStats = st
            levelSum = 0.0; levelN = 0; snrSum = 0.0; snrN = 0
        }
        levelDb?.takeIf { it.isFinite() }?.let { levelSum += it; levelN++ }
        snrDb?.takeIf { it.isFinite() }?.let { snrSum += it; snrN++ }
        if (windowT == now) return
        if (now - windowT < WINDOW_MS) return
        val q = TetraQuality.between(
            windowStats, st, now, if (levelN > 0) (levelSum / levelN).toFloat() else null, if (snrN > 0) (snrSum / snrN).toFloat() else null,
        )
        _quality.value = (_quality.value + q).takeLast(HISTORY)
        windowT = now
        windowStats = st
        levelSum = 0.0; levelN = 0; snrSum = 0.0; snrN = 0
        // the carrier's entry in the list keeps its last measurement
        if (c.valid && c.sysinfo) {
            val list = _seen.value
            val idx = list.indexOfFirst { it.mcc == c.mcc && it.mnc == c.mnc && it.colour == c.colour && it.tunedHz == freq }
            if (idx >= 0) {
                _seen.value = list.toMutableList().also {
                    it[idx] = it[idx].copy(levelDb = q.levelDb ?: it[idx].levelDb, evm = q.evm ?: it[idx].evm, syncRate = q.syncRate ?: it[idx].syncRate)
                }
            }
        }
    }

    companion object {
        /** One point of the quality history: about two multiframes' worth of SYNC positions. */
        const val WINDOW_MS = 2_000L
        /** Points kept: two minutes. */
        const val HISTORY = 60
    }
}
