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

/** A cell seen during this session, one entry per identity and channel (tuned frequencies within [CARRIER_MERGE_HZ] are one); forgotten after [TetrapolRunner.KEEP_MS]. */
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
    /**
     * Which start a poll belongs to. Cancelling the poll loop does not stop a read already in the
     * engine: without this, a late record of the carrier before would land after the reset and
     * could give the next carrier its neighbour's cell or sync (the spectrum search checks one
     * carrier after the other). Changed and compared under [lock] with the state it guards.
     */
    private var generation = 0
    private val lock = Any()

    /** Starts the decoder (fresh state) on [freqHz]; reads its state every [pollMs]. */
    fun start(freqHz: Long, pollMs: Long = POLL_MS) {
        stop()
        val gen = synchronized(lock) {
            freq = freqHz
            _cell.value = TetrapolCell()
            _stats.value = TetrapolStats()
            ++generation
        }
        Engine.setTetrapolDecoder(true)
        job = scope.launch {
            while (isActive) {
                pollRound("Tetrapol") {
                    val raw = String(Engine.tetrapolPoll(), Charsets.ISO_8859_1)
                    synchronized(lock) { if (gen == generation) handle(raw, System.currentTimeMillis()) }
                }
                delay(pollMs)
            }
        }
    }

    /** Stops polling; a read still running is dropped. */
    fun stop() {
        job?.cancel()
        job = null
        synchronized(lock) { generation++ }
        if (Engine.loaded) Engine.setTetrapolDecoder(false)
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
            // one entry per cell and channel: the same identity tuned up to [CARRIER_MERGE_HZ] away
            // (the search checks at the measured centre, then tunes the listed frequency) is the
            // same entry, which keeps the frequency tuned last (a tap on the row tunes there)
            fun same(it: TetrapolSeen) =
                it.countryCode == c.countryCode && it.network == c.network && it.bnId == c.bnId && it.rswId == c.rswId && it.bsId == c.bsId &&
                    kotlin.math.abs(it.tunedHz - freq) <= CARRIER_MERGE_HZ
            val idx = list.indexOfFirst { same(it) }
            if (idx >= 0) {
                // every entry it merges with becomes this one: two of them would otherwise end on
                // the same frequency (one identity twice in the list, the same key twice on the screen)
                val merged = list[idx].copy(first = list.filter { same(it) }.minOf { it.first }, last = now, la = c.locationArea, tunedHz = freq)
                list.filterIndexed { i, it -> i == idx || !same(it) }.map { if (it === list[idx]) merged else it }
            } else {
                listOf(TetrapolSeen(c.countryCode, c.network, c.bnId, c.rswId, c.bsId, c.locationArea, freq, now, now)) + list
            }
        }
    }

    companion object {
        /** Entries not heard for 30 minutes leave the list. */
        const val KEEP_MS = 30 * 60_000L
        /** The decoder's state is read this often while it runs on a carrier the user chose. */
        const val POLL_MS = 400L
    }
}

/**
 * How long the spectrum search gives the decoder on one carrier ([TetrapolCheck]), in ms from
 * the decoder's start:
 *  - [lockMs] for frame synchronisation (the decoder locks after 8 frames in a row, 160 ms, plus
 *    its search; the host test `tetrapol` measured up to 1.1 s on a weak carrier checked 600 Hz
 *    beside its centre, 0.2 s on a strong one; weak carriers on a stick over rtl_tcp locked after
 *    up to 1.6 s);
 *  - after the lock [bchMs] for the broadcast channel: on a control channel the BCH comes every
 *    2 s (frames 0-3 and 100-103 of the 4 s superframe), a traffic channel never sends it; two
 *    chances, as a weak or off-centre carrier misses one now and then (3.4 s measured at 18 dB,
 *    1 kHz beside the centre);
 *  - after the first D_SYSTEM_INFO [cellMs] for the second one with the same identity (the
 *    decoder shows a cell only then; 2 s apart).
 * A carrier without sync so costs [lockMs], a traffic channel [lockMs] + [bchMs] at most, a control
 * channel about 2.5 to 8 s.
 * [pollMs]: how often the decoder's state is read meanwhile.
 */
data class TetrapolCheckTiming(val lockMs: Long = 2_000, val bchMs: Long = 4_500, val cellMs: Long = 2_500, val pollMs: Long = 100)

/**
 * The check of one carrier: fed the decoder's state as it comes in ([step]), it decides as soon as
 * it can. No sync within [TetrapolCheckTiming.lockMs]: [CarrierState.NO_SYNC]. In sync, no
 * broadcast within [TetrapolCheckTiming.bchMs] of the lock: [CarrierState.IN_SYNC] (a traffic
 * channel, or a control channel whose broadcast the decoder does not read). A confirmed cell:
 * [CarrierState.CONTROL] with it; a broadcast seen but not confirmed in time: CONTROL without one.
 */
class TetrapolCheck(private val t: TetrapolCheckTiming = TetrapolCheckTiming()) {
    private var lockedAt = -1L
    private var bchAt = -1L

    /** The verdict at [elapsedMs] after the decoder's start, or null while it is still open. */
    fun step(elapsedMs: Long, st: TetrapolStats, cell: TetrapolCell): CarrierCheck<TetrapolCell>? {
        if (cell.valid) return CarrierCheck(CarrierState.CONTROL, cell, st.freqErrHz)
        if (lockedAt < 0 && (st.locked || st.syncs > 0)) lockedAt = elapsedMs
        if (bchAt < 0 && st.sysinfos > 0) bchAt = elapsedMs
        return when {
            lockedAt < 0 -> if (elapsedMs >= t.lockMs) CarrierCheck(CarrierState.NO_SYNC) else null
            bchAt >= 0 -> if (elapsedMs - bchAt >= t.cellMs) CarrierCheck(CarrierState.CONTROL, null, st.freqErrHz) else null
            else -> if (elapsedMs - lockedAt >= t.bchMs) CarrierCheck(CarrierState.IN_SYNC, null, st.freqErrHz) else null
        }
    }
}
