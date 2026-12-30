// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.rtty.AudioBaseband
import app.pocketspectra.rtty.RttyDecoder
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

/**
 * What the RTTY decoder listens for. [freq] is the centre frequency of the signal (half way between
 * mark and space, as the DWD schedule lists it); [polarity] is RttyDecoder.AUTO/NORMAL/REVERSE.
 */
data class RttySettings(
    val freq: Long = 10_100_800,
    val baud: Double = 50.0,
    val shift: Int = 450,
    val polarity: Int = RttyDecoder.AUTO,
    val unshiftOnSpace: Boolean = true,
)

/** A station from a published schedule; [freq] is its listed (centre) frequency. */
data class RttyStation(val call: String, val freq: Long, val baud: Double, val shift: Int)

/** An amateur band segment for digital modes; a preset tunes to its lower edge. */
data class RttySegment(val band: String, val from: Long, val to: Long)

object RttyStations {
    /**
     * Deutscher Wetterdienst, "Funkfernschreibausstrahlungen des Seewetterdienstes für die
     * Schifffahrt", sendeplan_rtty_01_092023.pdf (1. Programm) and sendeplan_rtty_02_092023.pdf
     * (2. Programm), September 2023: F1B, 50 Baud, "Hub +/- 225 Hz" around the listed frequency
     * (147,3 kHz: +/- 42,5 Hz), 00.00-24.00 UTC. Polarity is not given; the decoder finds it.
     */
    val DWD = listOf(
        RttyStation("DDK2", 4_583_000, 50.0, 450),
        RttyStation("DDH7", 7_646_000, 50.0, 450),
        RttyStation("DDK9", 10_100_800, 50.0, 450),
        RttyStation("DDH9", 11_039_000, 50.0, 450),
        RttyStation("DDH8", 14_467_300, 50.0, 450),
        RttyStation("DDH47", 147_300, 50.0, 85),
    )

    /**
     * IARU Region 1 HF Band Plan, effective 16 October 2020: the "Narrow band modes / Digimodes"
     * segments (500 Hz, RTTY is named among the digimodes) without those for unattended stations.
     * The plan lists transmitted frequencies, as the frequency here is.
     */
    val HAM = listOf(
        RttySegment("80 m", 3_580_000, 3_590_000),
        RttySegment("40 m", 7_040_000, 7_047_000),
        RttySegment("30 m", 10_130_000, 10_150_000),
        RttySegment("20 m", 14_070_000, 14_089_000),
        RttySegment("17 m", 18_095_000, 18_105_000),
        RttySegment("15 m", 21_070_000, 21_090_000),
        RttySegment("12 m", 24_915_000, 24_925_000),
        RttySegment("10 m", 28_070_000, 28_120_000),
    )

    const val BANDWIDTH = TextRunner.BANDWIDTH

    fun dialHz(center: Long): Long = TextRunner.dialHz(center)

    /** Station with this frequency, or null. */
    fun stationAt(freq: Long): RttyStation? = DWD.firstOrNull { it.freq == freq }

    /** Amateur segment containing this frequency, or null. */
    fun segmentAt(freq: Long): RttySegment? = HAM.firstOrNull { freq in it.from..it.to }
}

/** Tuning display: spectrum around the tones (dB over its median), tones found, decoder state. */
class RttyTuning(
    val spectrum: FloatArray = FloatArray(0),
    val markHz: Double = Double.NaN,
    val spaceHz: Double = Double.NaN,
    val offsetHz: Double = 0.0,
    val reversed: Boolean = false,
    val quality: Float = 0f,
    val open: Boolean = false,
)

/** RTTY reception with [RttyDecoder]. */
class RttyRunner(scope: CoroutineScope) : TextRunner<RttyDecoder>(scope) {
    private val _tuning = MutableStateFlow(RttyTuning())
    val tuning: StateFlow<RttyTuning> = _tuning

    fun start(s: RttySettings) = run {
        applied = null
        RttyDecoder(RATE.toDouble()).also { apply(it, s) }
    }

    /** New settings for the running decoder; after a new frequency ([retuned]) the tones are searched afresh. */
    fun configure(s: RttySettings, retuned: Boolean) = change {
        if (retuned) it.setCenter(AudioBaseband.CENTER)
        apply(it, s)
    }

    override fun show(d: RttyDecoder) {
        _tuning.value = RttyTuning(spectrumOf(d), d.markHz(), d.spaceHz(), d.offsetHz(), d.reversed(), d.quality(), d.open())
    }

    override fun showIdle() {
        _tuning.value = RttyTuning()
    }

    private var applied: Pair<Double, Int>? = null  // baud rate and shift the decoder has (worker thread)

    private fun apply(d: RttyDecoder, s: RttySettings) {
        if (applied != s.baud to s.shift) d.configure(s.baud, s.shift.toDouble())
        applied = s.baud to s.shift
        d.setPolarity(s.polarity)
        d.setUnshiftOnSpace(s.unshiftOnSpace)
    }
}
