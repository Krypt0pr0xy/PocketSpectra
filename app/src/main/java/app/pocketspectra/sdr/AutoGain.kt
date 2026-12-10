// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

/**
 * The app's own gain control for modes where the tuner's AGC does badly. The tuner's AGC is made
 * for continuous signals: a strong station nearby or the gaps between ADS-B bursts make it pick a
 * gain that buries weak signals. Here the gain is fixed and moved one tuner step at a time from
 * what the stick delivers (clipped samples, mean input level), slowly and with a pause after each
 * change so the measurement sees only the new gain.
 */
class AutoGain(val profile: Profile) {
    /**
     * [startTenthDb]: first gain without a stored value. The input level is kept between
     * [lowDbfs] and [highDbfs] (RMS of the samples, full scale = 0 dBFS); [clipDown] is the share
     * of samples at the ADC's ends above which the gain goes down regardless of the level.
     * A step up is taken only if clipping stays under [clipUpMax].
     */
    data class Profile(
        val name: String,
        val startTenthDb: Int,
        val lowDbfs: Double,
        val highDbfs: Double,
        val clipDown: Double,
        val clipUpMax: Double,
        val intervalMs: Long,
        val settleMs: Long,
    )

    companion object {
        /**
         * ADS-B: what the stick delivers is mostly noise with short bursts. As in dump1090-fa's
         * adaptive gain the noise floor is raised to about 30 dB below full scale (its default
         * dynamic range target for RTL-SDR): the stick's own noise then dominates and weak
         * aircraft are not lost behind the ADC, while near ones still have room. Loud bursts that
         * clip push it down.
         */
        val ADSB = Profile("ADS-B", startTenthDb = 400, lowDbfs = -31.0, highDbfs = -26.0, clipDown = 5e-4, clipUpMax = 5e-5, intervalMs = 10_000, settleMs = 2_000)

        /**
         * DAB+: a continuous OFDM block whose peaks lie about 10 dB over its mean. The mean is kept
         * near -20 dBFS: peaks stay under full scale, the signal stays well above the ADC's noise.
         */
        val DAB = Profile("DAB+", startTenthDb = 300, lowDbfs = -23.0, highDbfs = -16.0, clipDown = 2e-4, clipUpMax = 2e-5, intervalMs = 4_000, settleMs = 1_500)

        /** Profile of [f], null where the tuner's AGC stays in charge. */
        fun profileFor(f: Function): Profile? = when (f) {
            Function.ADSB -> ADSB
            Function.DAB -> DAB
            else -> null
        }

        /** The tuner step nearest to [tenthDb]. */
        fun nearest(gains: List<Int>, tenthDb: Int): Int = gains.minByOrNull { kotlin.math.abs(it - tenthDb) } ?: tenthDb

        /**
         * One decision from a measurement: the new gain, or [current] to stay. Down on clipping or
         * a level over the window (two steps on heavy clipping), up when the level stays under it
         * even after the step and nothing clips.
         */
        fun decide(p: Profile, clip: Double, rmsDbfs: Double, gains: List<Int>, current: Int): Int {
            if (gains.isEmpty()) return current
            val sorted = gains.sorted()
            val i = sorted.indexOf(nearest(sorted, current))
            return when {
                clip > p.clipDown * 10 -> sorted[maxOf(0, i - 2)]
                clip > p.clipDown || rmsDbfs > p.highDbfs -> sorted[maxOf(0, i - 1)]
                i + 1 < sorted.size && clip <= p.clipUpMax && rmsDbfs + (sorted[i + 1] - sorted[i]) / 10.0 < p.lowDbfs -> sorted[i + 1]
                else -> current
            }
        }
    }

    private var clipSum = 0.0
    private var powSum = 0.0
    private var samples = 0.0
    private var since = 0L

    /** Starts measuring anew (after a gain change or a retune): the next [Profile.settleMs] are skipped. */
    fun restart(now: Long) {
        clipSum = 0.0; powSum = 0.0; samples = 0.0
        since = now
    }

    /** Adds one reading of the engine ([clipped share, RMS dBFS, samples]). */
    fun add(level: DoubleArray, now: Long) {
        if (level.size < 3 || level[2] <= 0 || now - since < profile.settleMs) return
        val n = level[2]
        clipSum += level[0] * n
        powSum += Math.pow(10.0, level[1] / 10) * n
        samples += n
    }

    /** The gain to set now, or null while the interval runs or nothing changes. */
    fun next(now: Long, gains: List<Int>, current: Int): Int? {
        if (now - since < profile.settleMs + profile.intervalMs || samples <= 0) return null
        val g = decide(profile, clipSum / samples, 10 * Math.log10(powSum / samples + 1e-12), gains, current)
        restart(now)
        return g.takeIf { it != current }
    }
}
