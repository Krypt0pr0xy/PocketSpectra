// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.i18n.tr

/**
 * The app's own gain control with "Automatisch", one profile per kind of signal. The tuner's AGC is made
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

        /**
         * Short packets between silence (433 MHz, AIS, ACARS, APRS, VDL2, pager, sondes): the same
         * problem as ADS-B, the tuner's AGC follows the gaps. The noise floor is held a little
         * lower than for ADS-B, VHF/UHF bands often carry strong broadcast nearby.
         */
        val PACKET = Profile("Pakete", startTenthDb = 330, lowDbfs = -32.0, highDbfs = -25.0, clipDown = 5e-4, clipUpMax = 5e-5, intervalMs = 8_000, settleMs = 1_500)

        /** Continuous digital channels (TETRA, TETRAPOL, P25, DMR/dPMR): like DAB+, a little more headroom. */
        val DIGITAL = Profile("Digital", startTenthDb = 330, lowDbfs = -26.0, highDbfs = -18.0, clipDown = 2e-4, clipUpMax = 2e-5, intervalMs = 4_000, settleMs = 1_500)

        /**
         * Weather satellites: mostly noise until the pass, then a signal that rises and falls within
         * minutes. Held at the noise floor like ADS-B, with quick steps so a high pass does not clip.
         */
        val SAT = Profile("Satellit", startTenthDb = 400, lowDbfs = -31.0, highDbfs = -22.0, clipDown = 2e-4, clipUpMax = 2e-5, intervalMs = 2_500, settleMs = 1_000)

        /**
         * Analog listening and the audio decoders (SSTV, fax, RTTY, FT8, DCF77): a band full of
         * stations of every strength, where the tuner's AGC turns down for the loudest one. Kept in
         * a wide window so a single strong station does not make the gain jump.
         */
        val ANALOG = Profile("Analog", startTenthDb = 300, lowDbfs = -30.0, highDbfs = -17.0, clipDown = 3e-4, clipUpMax = 3e-5, intervalMs = 5_000, settleMs = 1_500)

        /** [Profile.name] for the screen. */
        fun label(name: String): String = when (name) {
            "Pakete" -> tr("Pakete")
            "Digital" -> tr("Digital")
            "Satellit" -> tr("Satellit")
            "Analog" -> tr("Analog")
            else -> name
        }

        /** Profile of [f], null where nothing is received. */
        fun profileFor(f: Function): Profile? = when (f) {
            Function.IDLE -> null
            Function.ADSB -> ADSB
            Function.DAB -> DAB
            Function.ISM, Function.AIS, Function.ACARS, Function.APRS, Function.VDL2, Function.PAGER, Function.SONDE -> PACKET
            Function.TETRA, Function.TETRAPOL, Function.P25, Function.DIGIVOICE -> DIGITAL
            Function.WXSAT, Function.LRPT -> SAT
            Function.RADIO, Function.SSTV, Function.FAX, Function.RTTY, Function.FT8, Function.DCF77 -> ANALOG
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
