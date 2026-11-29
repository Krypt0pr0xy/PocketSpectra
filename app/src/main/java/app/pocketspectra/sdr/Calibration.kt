// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import kotlin.math.abs
import kotlin.math.roundToLong

/**
 * Automatic stick calibration from broadcast stations, without internet or station lists.
 *
 * UKW stations sit exactly on a 50/100 kHz raster, while a stick is off by only a few kHz
 * (±100 ppm at 100 MHz is ±10 kHz). So the raster point next to where the station appears is
 * its true frequency; the rest is the stick's error. RDS must be received cleanly, so it really is
 * a broadcast station. DAB+ is even better: welle.io measures the ensemble's offset to a few Hz
 * and DAB channels have exactly defined frequencies.
 *
 * Values are "ppm to add" to the current correction (same convention as the AFC suggestion):
 * a station that appears too high means the stick's oscillator runs slow, so the correction
 * goes down. Every change of the correction makes the collected values stale: [reset].
 */
class PpmCalibrator {
    /** One station that gave a stable value. */
    data class Station(val label: String, val ppm: Double, val dab: Boolean, val values: Int)

    /** Result: correction to add (rounded later) and the stations it is based on. */
    data class Result(val deltaPpm: Double, val stations: List<Station>)

    private class Track(val label: String, val dab: Boolean) {
        val values = ArrayDeque<Double>()
    }

    private val tracks = LinkedHashMap<String, Track>()

    /** Forgets all values (after every change of the correction). */
    fun reset() = tracks.clear()

    /**
     * One 2-second carrier estimate of a UKW station. [tunedHz] is the frequency the receiver is
     * tuned to, [carrierHz] where the station's carrier lies against it. Returns false when the
     * value cannot be used (no raster point near enough).
     */
    fun addFm(tunedHz: Long, carrierHz: Float, label: String): Boolean {
        if (carrierHz.isNaN() || tunedHz < 64_000_000 || tunedHz > 108_000_000) return false
        val apparent = tunedHz + carrierHz.toDouble()
        val nominal = (apparent / RASTER).roundToLong() * RASTER
        val err = apparent - nominal
        if (abs(err) > MAX_FM_ERR) return false  // too far from any raster point: not trustworthy
        add("fm:$nominal", label, false, -err / nominal * 1e6, FM_KEEP)
        return true
    }

    /** One DAB+ reading: welle.io's correction (Hz) for the channel at [channelHz]. */
    fun addDab(channelHz: Long, corrHz: Int, label: String): Boolean {
        if (channelHz <= 0 || abs(corrHz) > MAX_DAB_ERR) return false
        add("dab:$channelHz", label, true, -corrHz.toDouble() / channelHz * 1e6, DAB_KEEP)
        return true
    }

    private fun add(key: String, label: String, dab: Boolean, ppm: Double, keep: Int) {
        val t = tracks.getOrPut(key) { Track(label, dab) }
        t.values.addLast(ppm)
        while (t.values.size > keep) t.values.removeFirst()
    }

    /** Stations whose recent values agree; FM needs 3 values within 1 ppm, DAB 10 within 0.3 ppm. */
    fun stableStations(): List<Station> = tracks.values.mapNotNull { t ->
        val need = if (t.dab) DAB_NEED else FM_NEED
        val spread = if (t.dab) 0.3 else 1.0
        if (t.values.size < need) return@mapNotNull null
        val recent = t.values.toList().takeLast(need)
        if (recent.max() - recent.min() > spread) return@mapNotNull null
        Station(t.label, median(t.values.toList()), t.dab, t.values.size)
    }

    /**
     * Correction to apply, or null while the evidence is too thin: one DAB ensemble, two UKW
     * stations that agree within 1.5 ppm, or one UKW station that stayed stable for ~16 s.
     */
    fun result(): Result? {
        val st = stableStations()
        if (st.isEmpty()) return null
        val dab = st.filter { it.dab }
        val fm = st.filter { !it.dab }
        val ok = dab.isNotEmpty() ||
            (fm.size >= 2 && fm.maxOf { it.ppm } - fm.minOf { it.ppm } <= 1.5) ||
            (fm.size == 1 && fm[0].values >= FM_SINGLE)
        if (!ok) return null
        // DAB is far more precise: it counts three times
        val all = st.flatMap { s -> List(if (s.dab) 3 else 1) { s.ppm } }
        return Result(median(all), st)
    }

    companion object {
        const val RASTER = 50_000.0
        const val MAX_FM_ERR = 12_000.0
        const val MAX_DAB_ERR = 35_000
        const val FM_NEED = 3
        const val FM_KEEP = 10
        const val FM_SINGLE = 8
        const val DAB_NEED = 10
        const val DAB_KEEP = 20

        /** Rounded correction step to apply, 0 when the stick is already within 0.8 ppm. */
        fun step(deltaPpm: Double): Int = if (abs(deltaPpm) < 0.8) 0 else Math.round(deltaPpm).toInt()

        /** Median of a non-empty list. */
        fun median(v: List<Double>): Double {
            val s = v.sorted()
            return if (s.size % 2 == 1) s[s.size / 2] else (s[s.size / 2 - 1] + s[s.size / 2]) / 2
        }
    }
}
