// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** How the 4800 bit/s line signal moves the carrier (jni.cpp hdlc4800Poll). */
enum class Hdlc4800Modulation { NONE, PHASE, FREQUENCY }

/**
 * Counts of the HDLC 4800 data recogniser (hdlc4800.h). Frame contents, addresses and fields are
 * never read: only how many frames had a good FCS, how long they were, when they started and the SNR.
 */
data class Hdlc4800Stats(
    /** Good frames in the last 10 s. */
    val recognised: Boolean = false,
    /** Not [recognised], but good frames in the last 60 s: a sparse link (bursts every 10-30 s). */
    val sparse: Boolean = false,
    val modulation: Hdlc4800Modulation = Hdlc4800Modulation.NONE,
    val frames: Long = 0,
    val perSecond: Float = 0f,
    /** Shortest and longest frame in octets with the FCS; 0 before the first. */
    val minOctets: Int = 0,
    val maxOctets: Int = 0,
    /** Period of the grid the frame starts lie on, ms; null while there is none. */
    val gridMs: Float? = null,
    val snrDb: Float? = null,
    val minSnrDb: Float? = null,
    val maxSnrDb: Float? = null,
    /** Frames per length in octets 0..63 (the last: 63 and more). */
    val lengths: List<Long> = List(LENGTH_BINS) { 0L },
) {
    /** The most frequent lengths, most frequent first: (octets, frames). */
    fun commonLengths(n: Int = 3): List<Pair<Int, Long>> =
        lengths.withIndex().filter { it.value > 0 }.sortedByDescending { it.value }.take(n).map { it.index to it.value }

    companion object {
        const val LENGTH_BINS = 64
    }
}

/** Polls the native HDLC 4800 recogniser while the function runs. Nothing is stored. */
class Hdlc4800Runner(private val scope: CoroutineScope) {
    private val _stats = MutableStateFlow(Hdlc4800Stats())
    val stats: StateFlow<Hdlc4800Stats> = _stats
    private var job: Job? = null

    /** Starts the recogniser with fresh counts. */
    fun start() {
        stop()
        _stats.value = Hdlc4800Stats()
        Engine.setHdlc4800Decoder(true)
        job = scope.launch {
            while (isActive) {
                pollRound("HDLC4800") { handle(String(Engine.hdlc4800Poll(), Charsets.ISO_8859_1)) }
                delay(400)
            }
        }
    }

    /** Stops polling. */
    fun stop() {
        job?.cancel()
        job = null
        if (Engine.loaded) Engine.setHdlc4800Decoder(false)
    }

    /** One state record from jni.cpp hdlc4800Poll (fields separated by 0x1F). */
    internal fun handle(raw: String) {
        val f = raw.split('\u001f')
        if (f.size < 10 + Hdlc4800Stats.LENGTH_BINS) return
        fun i(k: Int) = f[k].toIntOrNull() ?: 0
        fun l(k: Int) = f[k].toLongOrNull() ?: 0L
        fun x(k: Int) = f[k].toFloatOrNull()?.takeIf { it.isFinite() }
        _stats.value = Hdlc4800Stats(
            recognised = i(0) == 1,
            sparse = i(0) == 2,
            modulation = Hdlc4800Modulation.entries.getOrElse(i(1)) { Hdlc4800Modulation.NONE },
            frames = l(2),
            perSecond = x(3) ?: 0f,
            minOctets = i(4),
            maxOctets = i(5),
            gridMs = x(6)?.takeIf { it > 0f },
            snrDb = x(7),
            minSnrDb = x(8),
            maxSnrDb = x(9),
            lengths = List(Hdlc4800Stats.LENGTH_BINS) { l(10 + it) },
        )
    }
}
