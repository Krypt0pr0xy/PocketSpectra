// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.rtty.AudioBaseband
import app.pocketspectra.rtty.PskDecoder
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

/** What the PSK decoder listens for: [freq] is the middle of the signal, [baud] 31.25, 62.5 or 125. */
data class PskSettings(val freq: Long = 14_071_000, val baud: Double = 31.25)

/** A band's usual PSK31 frequency as the dial of a USB receiver; the signals lie up to 3 kHz above it. */
data class PskBand(val band: String, val dial: Long)

object PskBands {
    /**
     * Usual frequencies of the bands in Europe, from the table of the Wikipedia article "PSK31" and,
     * for 40 m and 15 m, where it names several, the one in the digimode segment of IARU Region 1.
     */
    val HAM = listOf(
        PskBand("160 m", 1_838_000),
        PskBand("80 m", 3_580_000),
        PskBand("40 m", 7_040_000),
        PskBand("30 m", 10_142_000),
        PskBand("20 m", 14_070_000),
        PskBand("17 m", 18_097_000),
        PskBand("15 m", 21_080_000),
        PskBand("12 m", 24_920_000),
        PskBand("10 m", 28_120_000),
    )

    /** Frequency a preset sets: the receiver's dial then stands on the usual frequency. */
    fun freqOf(b: PskBand): Long = b.dial + TextRunner.AUDIO_CENTER

    /** Band whose usual stretch (3 kHz) holds this frequency, or null. */
    fun bandAt(freq: Long): PskBand? = HAM.firstOrNull { freq in it.dial..it.dial + 3_000 }

    /**
     * Where to tune for a tap [hz] from the middle of the tuning display: onto the strongest signal
     * within 40 Hz, as a finger is wider than a PSK31 signal.
     */
    fun snap(spectrum: FloatArray, hz: Double): Double {
        val n = spectrum.size
        if (n == 0) return hz
        val bin = AudioBaseband.SPEC_SPAN / n
        val at = ((hz + AudioBaseband.SPEC_SPAN / 2) / bin).toInt().coerceIn(0, n - 1)
        val reach = (40 / bin).toInt()
        val best = (maxOf(0, at - reach)..minOf(n - 1, at + reach)).maxBy { spectrum[it] }
        return if (spectrum[best] < 6f) hz else (best + 0.5) * bin - AudioBaseband.SPEC_SPAN / 2
    }
}

/** Tuning display: spectrum around the signal (dB over its median), offset found, decoder state. */
class PskTuning(
    val spectrum: FloatArray = FloatArray(0),
    val found: Boolean = false,
    val offsetHz: Double = 0.0,
    val quality: Float = 0f,
    val open: Boolean = false,
)

/** PSK31, PSK63 and PSK125 reception with [PskDecoder]. */
class PskRunner(scope: CoroutineScope) : TextRunner<PskDecoder>(scope) {
    private val _tuning = MutableStateFlow(PskTuning())
    val tuning: StateFlow<PskTuning> = _tuning

    fun start(s: PskSettings) = run { PskDecoder(RATE.toDouble()).also { it.configure(s.baud) } }

    /** New settings for the running decoder: it searches the signal afresh. */
    fun configure(s: PskSettings) = change { it.configure(s.baud) }

    override fun show(d: PskDecoder) {
        _tuning.value = PskTuning(spectrumOf(d), d.found(), d.offsetHz(), d.quality(), d.open())
    }

    override fun showIdle() {
        _tuning.value = PskTuning()
    }
}
