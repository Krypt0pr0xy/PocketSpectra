// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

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
) {
    /** BS service details (table 18.26), bit 11 first. */
    fun service(bit: Int) = (bsService shr bit) and 1 == 1
    val encrypted: Boolean get() = sysinfo && service(TetraService.ENCRYPTION.bit)
    /** Minimum receive level for access: -125 dBm in 5 dB steps (table 21.65). */
    val rxlevMinDbm: Int get() = -125 + 5 * rxlevMin
    /** Mobile transmit power limit (table 21.65): 1 = 15 dBm ... 7 = 45 dBm, 0 reserved. */
    val txMaxDbm: Int? get() = if (txMax in 1..7) 10 + 5 * txMax else null
}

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
)

/** A cell seen during this session, one entry per network, colour code and frequency. */
data class TetraSeen(val mcc: Int, val mnc: Int, val colour: Int, val la: Int, val tunedHz: Long, val dlHz: Long, val encrypted: Boolean, val first: Long, val last: Long)

/** Polls the native TETRA decoder while the function runs. */
class TetraRunner(private val scope: CoroutineScope) {
    private val _cell = MutableStateFlow(TetraCell())
    val cell: StateFlow<TetraCell> = _cell
    private val _stats = MutableStateFlow(TetraStats())
    val stats: StateFlow<TetraStats> = _stats
    private val _seen = MutableStateFlow<List<TetraSeen>>(emptyList())
    val seen: StateFlow<List<TetraSeen>> = _seen
    private var job: Job? = null
    private var freq = 0L

    /** Starts the decoder (fresh state) on [freqHz]. */
    fun start(freqHz: Long) {
        stop()
        freq = freqHz
        _cell.value = TetraCell()
        _stats.value = TetraStats()
        Engine.setTetraDecoder(true)
        job = scope.launch {
            while (isActive) {
                pollRound("TETRA") { handle(String(Engine.tetraPoll(), Charsets.ISO_8859_1), System.currentTimeMillis()) }
                delay(400)
            }
        }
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

    /** One state record from jni.cpp tetraPoll (fields separated by 0x1F). */
    internal fun handle(raw: String, now: Long) {
        val f = raw.split('\u001f')
        if (f.size < 28) return
        fun i(k: Int) = f[k].toIntOrNull() ?: 0
        fun l(k: Int) = f[k].toLongOrNull() ?: 0L
        val c = TetraCell(
            i(0) == 1, i(1), i(2), i(3), i(4), i(5), i(6), i(7), i(8) == 1, i(9), i(10), i(11), i(12) == 1, l(13), i(14),
            i(15), i(16), i(17), i(18) == 1, i(19),
        )
        _cell.value = c
        _stats.value = TetraStats(l(20), l(21), l(22), l(23), i(24) == 1, f[25].toFloatOrNull()?.toInt() ?: 0, f[26].toFloatOrNull() ?: 0f, f[27])
        if (c.valid && c.sysinfo) {
            val list = _seen.value
            val idx = list.indexOfFirst { it.mcc == c.mcc && it.mnc == c.mnc && it.colour == c.colour && it.tunedHz == freq }
            _seen.value = if (idx >= 0) {
                list.toMutableList().also { it[idx] = it[idx].copy(last = now, la = c.la, dlHz = c.dlHz, encrypted = c.encrypted) }
            } else {
                listOf(TetraSeen(c.mcc, c.mnc, c.colour, c.la, freq, c.dlHz, c.encrypted, now, now)) + list
            }
        }
    }
}
