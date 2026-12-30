// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** One entry of a P25 site's channel plan (identifier update): channel number -> frequency. */
data class P25Iden(
    val iden: Int,
    val kind: Int,
    val baseHz: Long,
    val offsetHz: Long,
    val spacingHz: Int,
    val bandwidthHz: Int,
    val slots: Int,
    val tdma: Boolean,
)

/** A neighbouring site as the control channel announces it (adjacent status broadcast). */
data class P25Neighbour(val sysid: Int, val rfss: Int, val site: Int, val lra: Int, val channel: Int, val ssc: Int, val flags: Int, val freqHz: Long)

/** What a P25 site broadcasts about itself on its control channel; null fields were not (yet) received twice alike. */
data class P25Site(
    val valid: Boolean = false,
    val nac: Int = -1,
    val wacn: Int? = null,
    val sysid: Int? = null,
    val lra: Int? = null,
    val channel: Int? = null,
    val ssc: Int? = null,
    val rfss: Int? = null,
    val site: Int? = null,
    val netActive: Boolean = false,
    val svcAvail: Int? = null,
    val svcSupp: Int? = null,
    val prio: Int? = null,
    val ccHz: Long = 0,
    val plan: List<P25Iden> = emptyList(),
    val neighbours: List<P25Neighbour> = emptyList(),
) {
    /** A phase 2 (TDMA) channel is in the plan. */
    val hasTdma: Boolean get() = plan.any { it.tdma }
}

data class P25Stats(
    val syncs: Long = 0,
    val nids: Long = 0,
    /** Data units by kind: header, terminator, voice (LDU), trunking (TSDU), packet data, terminator with link control. */
    val du: List<Long> = List(6) { 0L },
    val tsbks: Long = 0,
    val crcErrors: Long = 0,
    val parsed: Long = 0,
    /** Trunking blocks dropped before their fields were read: other opcodes, vendor blocks, protected blocks. */
    val dropped: List<Long> = List(3) { 0L },
    val locked: Boolean = false,
    val inverted: Boolean = false,
    val freqErrHz: Int = 0,
) {
    val controlChannel: Boolean get() = du[3] > 0
    val voice: Boolean get() = du[0] + du[2] + du[1] + du[5] > 0
    val data: Boolean get() = du[4] > 0
}

/** A site seen during this session, one entry per NAC and tuned frequency; forgotten after [P25Runner.KEEP_MS]. */
data class P25Seen(val nac: Int, val wacn: Int?, val sysid: Int?, val rfss: Int?, val site: Int?, val tunedHz: Long, val first: Long, val last: Long)

/** Polls the native P25 decoder while the function runs. Nothing is stored beyond this session. */
class P25Runner(private val scope: CoroutineScope) {
    private val _site = MutableStateFlow(P25Site())
    val site: StateFlow<P25Site> = _site
    private val _stats = MutableStateFlow(P25Stats())
    val stats: StateFlow<P25Stats> = _stats
    private val _seen = MutableStateFlow<List<P25Seen>>(emptyList())
    val seen: StateFlow<List<P25Seen>> = _seen
    private var job: Job? = null
    private var freq = 0L

    /**
     * Which start a poll belongs to. Cancelling the poll loop does not stop a read already in the
     * engine: without this, a late record of the carrier before would land after the reset and
     * could give the next carrier its neighbour's site (the spectrum search checks one carrier
     * after the other). Changed and compared under [lock] with the state it guards.
     */
    private var generation = 0
    private val lock = Any()

    /** Starts the decoder (fresh state) on [freqHz]; reads its state every [pollMs]. */
    fun start(freqHz: Long, pollMs: Long = POLL_MS) {
        stop()
        val gen = synchronized(lock) {
            freq = freqHz
            _site.value = P25Site()
            _stats.value = P25Stats()
            ++generation
        }
        Engine.setP25Decoder(true)
        job = scope.launch {
            while (isActive) {
                pollRound("P25") {
                    val raw = String(Engine.p25Poll(), Charsets.ISO_8859_1)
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
        if (Engine.loaded) Engine.setP25Decoder(false)
    }

    /** Forgets the list of seen sites. */
    fun clear() {
        _seen.value = emptyList()
    }

    /** One state record from jni.cpp p25Poll. */
    internal fun handle(raw: String, now: Long) {
        val records = raw.split('\u001e')
        val f = records[0].split('\u001f')
        if (f.size < 38) return
        fun i(k: Int) = f[k].toIntOrNull() ?: 0
        fun l(k: Int) = f[k].toLongOrNull() ?: 0L
        fun b(k: Int) = i(k) == 1
        val nsb = b(2)
        val rfss = b(8)
        val ssb = b(16)
        val plan = mutableListOf<P25Iden>()
        val neighbours = mutableListOf<P25Neighbour>()
        for (r in records.drop(1)) {
            val g = r.split('\u001f')
            fun gi(k: Int) = g.getOrNull(k)?.toIntOrNull() ?: 0
            fun gl(k: Int) = g.getOrNull(k)?.toLongOrNull() ?: 0L
            when {
                g[0] == "I" && g.size >= 9 -> plan += P25Iden(gi(1), gi(2), gl(3), gl(4), gi(5), gi(6), gi(7), gi(8) == 1)
                g[0] == "A" && g.size >= 9 -> neighbours += P25Neighbour(gi(1), gi(2), gi(3), gi(4), gi(5), gi(6), gi(7), gl(8))
            }
        }
        val s = P25Site(
            valid = b(0), nac = i(1),
            wacn = if (nsb) i(3) else null, sysid = if (nsb) i(4) else if (rfss) i(11) else null, lra = if (nsb) i(5) else if (rfss) i(12) else null,
            channel = if (nsb) i(6) else if (rfss) i(13) else null, ssc = if (nsb) i(7) else if (rfss) i(14) else null,
            rfss = if (rfss) i(9) else null, site = if (rfss) i(10) else null, netActive = rfss && b(15),
            svcAvail = if (ssb) i(17) else null, svcSupp = if (ssb) i(18) else null, prio = if (ssb) i(19) else null,
            ccHz = l(20), plan = plan, neighbours = neighbours,
        )
        _site.value = s
        _stats.value = P25Stats(
            l(21), l(22), listOf(l(23), l(24), l(25), l(26), l(27), l(28)), l(29), l(30), l(31), listOf(l(32), l(33), l(34)),
            b(35), b(36), f[37].toFloatOrNull()?.toInt() ?: 0,
        )
        val list = _seen.value.filter { now - it.last < KEEP_MS }
        _seen.value = if (!s.valid) {
            list
        } else {
            // one entry per NAC and channel: the same NAC tuned up to [CARRIER_MERGE_HZ] away (the
            // spectrum search checks at the measured centre, then tunes the listed frequency) is the
            // same entry, at the frequency tuned last; every entry it merges with becomes this one
            fun same(it: P25Seen) = it.nac == s.nac && kotlin.math.abs(it.tunedHz - freq) <= CARRIER_MERGE_HZ
            val idx = list.indexOfFirst { same(it) }
            if (idx >= 0) {
                val merged = list[idx].copy(
                    wacn = s.wacn, sysid = s.sysid, rfss = s.rfss, site = s.site, first = list.filter { same(it) }.minOf { it.first }, last = now, tunedHz = freq,
                )
                list.filterIndexed { i, it -> i == idx || !same(it) }.map { if (it === list[idx]) merged else it }
            } else {
                listOf(P25Seen(s.nac, s.wacn, s.sysid, s.rfss, s.site, freq, now, now)) + list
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
 * How long the spectrum search gives the decoder on one carrier ([P25Check]), in ms from the
 * decoder's start (host test `p25`, read every 100 ms):
 *  - [lockMs] for a frame sync: a control channel sends one every 75 ms, a voice carrier every
 *    180 ms; measured up to 0.5 s at 12 dB and 1 kHz beside the centre;
 *  - after it [tsduMs] for trunking data (a TSDU): on a control channel it comes with the first
 *    sync, a voice or data carrier sends none;
 *  - after the first TSDU [siteMs] for the site: the decoder shows it when its network or RFSS
 *    status came twice alike, 2 s on a control channel that sends each broadcast once a second
 *    (up to 4.1 s at 12 dB, one broadcast missed).
 * A carrier without P25 frames so costs [lockMs], a voice carrier [lockMs] + [tsduMs] at most, a
 * control channel about 2 to 4 s.
 * [pollMs]: how often the decoder's state is read meanwhile.
 */
data class P25CheckTiming(val lockMs: Long = 600, val tsduMs: Long = 1_000, val siteMs: Long = 3_500, val pollMs: Long = 100)

/**
 * The check of one carrier: fed the decoder's state as it comes in ([step]), it decides as soon as
 * it can. No frame sync within [P25CheckTiming.lockMs]: [CarrierState.NO_SYNC]. Frames, no
 * trunking data within [P25CheckTiming.tsduMs] of the first: [CarrierState.IN_SYNC] (a voice or
 * data carrier). A site shown: [CarrierState.CONTROL] with it; trunking data, no site in time:
 * CONTROL without one.
 */
class P25Check(private val t: P25CheckTiming = P25CheckTiming()) {
    private var lockedAt = -1L
    private var tsduAt = -1L

    /** The verdict at [elapsedMs] after the decoder's start, or null while it is still open. */
    fun step(elapsedMs: Long, st: P25Stats, site: P25Site): CarrierCheck<P25Site>? {
        if (site.valid) return CarrierCheck(CarrierState.CONTROL, site, st.freqErrHz)
        if (lockedAt < 0 && (st.locked || st.syncs > 0)) lockedAt = elapsedMs
        if (tsduAt < 0 && st.controlChannel) tsduAt = elapsedMs
        return when {
            lockedAt < 0 -> if (elapsedMs >= t.lockMs) CarrierCheck(CarrierState.NO_SYNC) else null
            tsduAt >= 0 -> if (elapsedMs - tsduAt >= t.siteMs) CarrierCheck(CarrierState.CONTROL, null, st.freqErrHz) else null
            else -> if (elapsedMs - lockedAt >= t.tsduMs) CarrierCheck(CarrierState.IN_SYNC, null, st.freqErrHz) else null
        }
    }
}
