// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/**
 * What a Tetrapol base station broadcasts about itself on its broadcast channel: D_SYSTEM_INFO
 * (TETRAPOL PAS 0001-3-2 4.4.76). Fields not sent in BSC-disconnected mode are -1.
 */
data class TetrapolCell(
    val valid: Boolean = false,
    val mode: Int = 0,
    val ncsKo: Boolean = false,
    val homeOnly: Boolean = false,
    val experimental: Boolean = false,
    val countryCode: Int = -1,
    val network: Int = -1,
    val version: Int = -1,
    val laMode: Int = -1,
    val locId: Int = -1,
    val bnId: Int = 0,
    val cellFormat: Int = 0,
    val rswId: Int = 0,
    val bsId: Int = 0,
    val cellBn: Int = -1,
    val txMax: Int = 0,
    val linkTimeout: Int = 0,
    val pwrTxAdjust: Int = 0,
    val rxlevAccess: Int = 0,
    val systemTime: Int = -1,
    val minRegClass: Int = -1,
    val minServiceClass: Int = -1,
    val superframeCpt: Int = -1,
    val muxType: Int = 0,
    val simulcast: Boolean = false,
    val doubleCoverage: Boolean = false,
    val channelId: Int = -1,
    val band: Int = -1,
    val scr: Int = -1,
) {
    /** BSC-disconnected mode (CELL_STATE MODE 100): the cell works on its own, with fewer fields. */
    val isolated: Boolean get() = mode == 4
    /** RXLEV_ACCESS (PAS 0001-3-2 5.3.22): -92 dBm in 4 dB steps. */
    val rxlevAccessDbm: Int get() = -92 + 4 * rxlevAccess
    /** PWR_TX_ADJUST (5.3.22): -76 dBm in 4 dB steps; terminal power = this minus the received level. */
    val pwrTxAdjustDbm: Int get() = -76 + 4 * pwrTxAdjust
    /** Location area (5.3.43): by MODE the RSW and BS numbers, the BS number or LOC_ID; null if reserved or not sent. */
    val locationArea: String? get() = when (laMode) {
        0 -> "$rswId-$bsId"
        1 -> "$bsId"
        2 -> "$locId"
        else -> null
    }
    /** CELL_BN (5.3.19): the three quartets R1 R2 R3. */
    val cellBnText: String? get() = if (cellBn < 0) null else "%X%X%X".format((cellBn shr 8) and 15, (cellBn shr 4) and 15, cellBn and 15)
    /** Superframes of 4 s since the cell started (SUPERFRAME_CPT, 5.3.75). */
    val uptimeSeconds: Int? get() = if (superframeCpt < 0) null else superframeCpt * 4
}

data class TetrapolStats(
    val frames: Long = 0,
    val syncs: Long = 0,
    val sysinfos: Long = 0,
    val crcErrors: Long = 0,
    /** Frames dropped before channel decoding: searching, PCH, RCH, SDCH; and decoded BCH blocks that were not D_SYSTEM_INFO. */
    val dropped: List<Long> = listOf(0, 0, 0, 0, 0),
    val decodedFrames: Long = 0,
    val locked: Boolean = false,
    val superframe: Boolean = false,
    val freqErrHz: Int = 0,
)

/** A cell seen during this session, one entry per identity and tuned frequency; forgotten after [TetrapolRunner.KEEP_MS]. */
data class TetrapolSeen(
    val countryCode: Int,
    val network: Int,
    val bnId: Int,
    val rswId: Int,
    val bsId: Int,
    val la: String?,
    val tunedHz: Long,
    val first: Long,
    val last: Long,
)

/** Polls the native Tetrapol decoder while the function runs. Nothing is stored beyond this session. */
class TetrapolRunner(private val scope: CoroutineScope) {
    private val _cell = MutableStateFlow(TetrapolCell())
    val cell: StateFlow<TetrapolCell> = _cell
    private val _stats = MutableStateFlow(TetrapolStats())
    val stats: StateFlow<TetrapolStats> = _stats
    private val _seen = MutableStateFlow<List<TetrapolSeen>>(emptyList())
    val seen: StateFlow<List<TetrapolSeen>> = _seen
    private var job: Job? = null
    private var freq = 0L

    /** Starts the decoder (fresh state) on [freqHz]. */
    fun start(freqHz: Long) {
        stop()
        freq = freqHz
        _cell.value = TetrapolCell()
        _stats.value = TetrapolStats()
        NativeSdr.setTetrapolDecoder(true)
        job = scope.launch {
            while (isActive) {
                handle(String(NativeSdr.tetrapolPoll(), Charsets.ISO_8859_1), System.currentTimeMillis())
                delay(400)
            }
        }
    }

    /** Stops polling. */
    fun stop() {
        job?.cancel()
        job = null
        if (NativeSdr.loaded) NativeSdr.setTetrapolDecoder(false)
    }

    /** Forgets the list of seen cells. */
    fun clear() {
        _seen.value = emptyList()
    }

    /** One state record from jni.cpp tetrapolPoll (fields separated by 0x1F). */
    internal fun handle(raw: String, now: Long) {
        val f = raw.split('\u001f')
        if (f.size < 42) return
        fun i(k: Int) = f[k].toIntOrNull() ?: 0
        fun l(k: Int) = f[k].toLongOrNull() ?: 0L
        fun b(k: Int) = i(k) == 1
        val c = TetrapolCell(
            b(0), i(1), b(2), b(3), b(4), i(5), i(6), i(7), i(8), i(9), i(10), i(11), i(12), i(13), i(14), i(15), i(16), i(17), i(18),
            i(19), i(20), i(21), i(22), i(23), b(24), b(25), i(26), i(27), i(28),
        )
        _cell.value = c
        _stats.value = TetrapolStats(
            l(29), l(30), l(31), l(32), listOf(l(33), l(34), l(35), l(36), l(37)), l(38), b(39), b(40), f[41].toFloatOrNull()?.toInt() ?: 0,
        )
        val list = _seen.value.filter { now - it.last < KEEP_MS }
        _seen.value = if (!c.valid) {
            list
        } else {
            val idx = list.indexOfFirst {
                it.countryCode == c.countryCode && it.network == c.network && it.bnId == c.bnId && it.rswId == c.rswId && it.bsId == c.bsId && it.tunedHz == freq
            }
            if (idx >= 0) {
                list.toMutableList().also { it[idx] = it[idx].copy(last = now, la = c.locationArea) }
            } else {
                listOf(TetrapolSeen(c.countryCode, c.network, c.bnId, c.rswId, c.bsId, c.locationArea, freq, now, now)) + list
            }
        }
    }

    companion object {
        /** Entries not heard for 30 minutes leave the list. */
        const val KEEP_MS = 30 * 60_000L
    }
}
