// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.i18n.tr

/**
 * The app's own gain control with "Automatisch", one profile per kind of signal. The tuner's AGC is made
 * for continuous signals: a strong station nearby or the gaps between ADS-B bursts make it pick a
 * gain that buries weak signals. Here the gain is fixed and moved in tuner steps from what the
 * stick delivers (clipped samples, input level), measured before any software processing.
 *
 * Tracking is slow on purpose: it must not follow the envelope of AM or speech, and must not turn
 * the gain up in the pauses of intermittent transmissions (PMR, packets), or the next transmission
 * starts overloaded and the noise pumps. So:
 * - **Acquisition** ([acquire]) only after an event that makes the old gain meaningless (another
 *   function, band, sample rate, stick or front end): a short measurement, then a jump of several
 *   steps computed from the level, repeated until the level is inside the window (at most
 *   [ACQUIRE_ROUNDS] rounds, about one to three seconds).
 * - **Down, promptly** only on sustained clipping: each of [CLIP_PARTS] consecutive parts of
 *   [CLIP_PART_MS] clips. A loud syllable or a single burst lands in one or two parts, not in all.
 * - **Down, slowly** when the level over [Profile.intervalMs] lies above the window, or clipping
 *   over it exceeds [Profile.clipDown] (as before). The level is the median of the 150 ms readings:
 *   the level between bursts, not raised by them or by AM peaks.
 * - **Up, slowly and held**: one step per [Profile.settleMs] + [Profile.intervalMs], and only when
 *   no reading of the last [Profile.holdMs] was strong (clipping, or loud enough that the step up
 *   would bring it into the window). The strong moments are the reference, not the average over
 *   the pauses. That a reading counts as strong when it would only reach the window after the
 *   step is the hysteresis: a step up never lands where the window's upper edge takes it back.
 *   And never back to a gain at which clipping forced a step down, until no strong reading has
 *   come for [CEILING_MS]: pauses longer than the hold do not make the gain pump.
 *
 * A pure state machine: one [step] per reading, no clock and no engine; the caller sets the gain.
 */
class AutoGain(val profile: Profile) {
    /**
     * [startTenthDb]: first gain without a stored value. The input level is kept between
     * [lowDbfs] and [highDbfs] (RMS of the samples, full scale = 0 dBFS); [clipDown] is the share
     * of samples at the ADC's ends above which the gain goes down regardless of the level.
     * A step up is taken only if clipping stays under [clipUpMax]. One slow decision per
     * [intervalMs] after [settleMs]; no step up for [holdMs] after the last strong reading;
     * [acquireMs]: length of one acquisition measurement.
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
        val holdMs: Long = 60_000,
        val acquireMs: Long = 600,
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
         * The block is steady, so 300 ms measure it during acquisition (the channel scan acquires
         * on every channel). A shorter hold: there are no pauses to wait for, only fading.
         */
        val DAB = Profile("DAB+", startTenthDb = 300, lowDbfs = -23.0, highDbfs = -16.0, clipDown = 2e-4, clipUpMax = 2e-5, intervalMs = 4_000, settleMs = 1_500, holdMs = 30_000, acquireMs = 300)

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
         * minutes. Held at the noise floor like ADS-B, with quick steps so a high pass does not clip,
         * and a shorter hold so the gain follows the falling signal at the end of the pass.
         */
        val SAT = Profile("Satellit", startTenthDb = 400, lowDbfs = -31.0, highDbfs = -22.0, clipDown = 2e-4, clipUpMax = 2e-5, intervalMs = 2_500, settleMs = 1_000, holdMs = 20_000)

        /**
         * Analog listening and the audio decoders (SSTV, fax, RTTY, FT8, DCF77): a band full of
         * stations of every strength, where the tuner's AGC turns down for the loudest one. Kept in
         * a wide window so a single strong station does not make the gain jump.
         */
        val ANALOG = Profile("Analog", startTenthDb = 300, lowDbfs = -30.0, highDbfs = -17.0, clipDown = 3e-4, clipUpMax = 3e-5, intervalMs = 5_000, settleMs = 1_500)

        /** Prompt step down: so many consecutive parts of [CLIP_PART_MS] must each clip more than [Profile.clipDown]. */
        const val CLIP_PARTS = 3
        const val CLIP_PART_MS = 500L

        /** A gain that clipped stays barred this long after the last strong reading. */
        const val CEILING_MS = 600_000L

        /** Acquisition rounds at most (measure, jump); then tracking takes over from wherever it is. */
        const val ACQUIRE_ROUNDS = 4

        /** Acquisition on heavy clipping, where the compressed level says little: so much lower, then measure again. */
        const val ACQUIRE_CLIP_DROP_TENTH = 200

        /** Acquisition from below puts the level this far above [Profile.lowDbfs], where the slow control would leave it too. */
        const val ACQUIRE_ABOVE_LOW_DB = 1.0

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

        /** The highest step at or below [tenthDb], the lowest step if there is none. */
        private fun floorStep(sorted: List<Int>, tenthDb: Int): Int = sorted.lastOrNull { it <= tenthDb } ?: sorted.first()

        /**
         * One slow decision from a window: down on clipping or a level over the window (two steps on
         * heavy clipping); up one step only when [quiet] (no strong reading during the hold),
         * nothing clips and the step stays under [ceiling].
         */
        fun decide(p: Profile, clip: Double, levelDbfs: Double, gains: List<Int>, current: Int, quiet: Boolean, ceiling: Int = Int.MAX_VALUE): Int {
            if (gains.isEmpty()) return current
            val sorted = gains.sorted()
            val i = sorted.indexOf(nearest(sorted, current))
            return when {
                clip > p.clipDown * 10 -> sorted[maxOf(0, i - 2)]
                clip > p.clipDown || levelDbfs > p.highDbfs -> sorted[maxOf(0, i - 1)]
                quiet && i + 1 < sorted.size && clip <= p.clipUpMax && sorted[i + 1] < ceiling -> sorted[i + 1]
                else -> current
            }
        }

        /**
         * One acquisition decision: the gain that puts the level into the window in one jump.
         * Heavy clipping: [ACQUIRE_CLIP_DROP_TENTH] lower (the level is compressed and says
         * little). Light clipping or too loud: to the window's middle, on clipping at least two
         * steps. Too quiet: up to [ACQUIRE_ABOVE_LOW_DB] over the lower edge, but the loudest
         * reading ([peakDbfs]) must stay under the upper edge. Never above the step that does it.
         */
        fun acquireStep(p: Profile, clip: Double, levelDbfs: Double, peakDbfs: Double, gains: List<Int>, current: Int): Int {
            if (gains.isEmpty()) return current
            val sorted = gains.sorted()
            val i = sorted.indexOf(nearest(sorted, current))
            val mid = (p.lowDbfs + p.highDbfs) / 2
            fun by(db: Double) = floorStep(sorted, current + Math.round(db * 10).toInt())
            return when {
                clip > p.clipDown * 10 -> floorStep(sorted, current - ACQUIRE_CLIP_DROP_TENTH)
                clip > p.clipDown -> minOf(by(mid - levelDbfs), sorted[maxOf(0, i - 2)])
                levelDbfs > p.highDbfs -> by(mid - levelDbfs)
                levelDbfs < p.lowDbfs && clip <= p.clipUpMax -> {
                    val up = minOf(p.lowDbfs + ACQUIRE_ABOVE_LOW_DB - levelDbfs, p.highDbfs - peakDbfs)
                    if (up > 0) maxOf(current, by(up)) else current
                }
                else -> current
            }
        }
    }

    /** True while the gain for a new situation is being found (quickly); false while tracking (slowly). */
    var acquiring = true
        private set
    private var round = 0

    private var since = 0L        // last event or gain change
    private var first = -1L       // first reading with samples since then: dropped, the windows start there
    private var clipSum = 0.0     // slow window (acquisition: its measurement)
    private var samples = 0.0
    private val levels = ArrayList<Double>()  // RMS of each reading in the window
    private var peak = -200.0     // loudest reading of the window
    private var partStart = 0L    // prompt step down: the running part and the last finished ones
    private var partClip = 0.0
    private var partPow = 0.0
    private var partN = 0.0
    private val parts = ArrayDeque<DoubleArray>()  // [clipped share, mean power]
    private var lastStrong = Long.MIN_VALUE / 2
    private var ceiling = Int.MAX_VALUE  // lowest gain at which clipping forced a step down

    /**
     * The old gain says nothing about what comes now (another function, band, sample rate, stick
     * or front end, a channel of the DAB+ scan): find the gain anew, quickly.
     */
    fun acquire(now: Long) {
        acquiring = true
        round = 0
        lastStrong = Long.MIN_VALUE / 2
        ceiling = Int.MAX_VALUE
        restart(now)
    }

    /** Measures anew in the same situation (a small retune, a gain change): the windows start again. */
    fun restart(now: Long) {
        since = now
        first = -1
        clipSum = 0.0; samples = 0.0; peak = -200.0
        levels.clear()
        partClip = 0.0; partPow = 0.0; partN = 0.0
        parts.clear()
    }

    /**
     * One reading of the engine ([clipped share, RMS dBFS, samples]) at [now], with the tuner at
     * [current] (one of [gains]): the gain to set now, or null to stay.
     */
    fun step(level: DoubleArray, now: Long, gains: List<Int>, current: Int): Int? {
        if (gains.isEmpty() || level.size < 3 || level[2] <= 0) return null
        if (first < 0) {  // may still hold samples from before the change
            first = now
            partStart = now
            return null
        }
        val p = profile
        val sorted = gains.sorted()
        val i = sorted.indexOf(nearest(sorted, current))
        val upDb = if (i + 1 < sorted.size) (sorted[i + 1] - sorted[i]) / 10.0 else 0.0
        val clip = level[0]
        val rms = level[1]
        val n = level[2]
        val pow = Math.pow(10.0, rms / 10)
        // strong: it clips, or the step up would bring it into the window
        if (clip > p.clipUpMax || rms + upDb >= p.lowDbfs) lastStrong = now
        if (now - lastStrong >= CEILING_MS) ceiling = Int.MAX_VALUE

        if (acquiring || now - since >= p.settleMs) {
            clipSum += clip * n
            samples += n
            levels += rms
            peak = maxOf(peak, rms)
        }
        if (acquiring) {
            if (now - first < p.acquireMs) return null
            val g = acquireStep(p, clipSum / samples, level(), peak, sorted, current)
            round++
            if (g == current || round >= ACQUIRE_ROUNDS) acquiring = false
            restart(now)
            return g.takeIf { it != current }
        }

        // prompt step down: clipping in each of the last CLIP_PARTS parts
        partClip += clip * n
        partPow += pow * n
        partN += n
        if (now - partStart >= CLIP_PART_MS) {
            parts.addLast(doubleArrayOf(partClip / partN, partPow / partN))
            if (parts.size > CLIP_PARTS) parts.removeFirst()
            partClip = 0.0; partPow = 0.0; partN = 0.0
            partStart = now
            if (parts.size == CLIP_PARTS && parts.all { it[0] > p.clipDown }) {
                // heavy: down to the window's middle (at least two steps), else one step
                val heavy = parts.sumOf { it[0] } / CLIP_PARTS > p.clipDown * 10
                val mean = dbfs(parts.sumOf { it[1] } / CLIP_PARTS)
                val g = if (heavy) acquireStep(p, p.clipDown * 2, mean, mean, sorted, current) else sorted[maxOf(0, i - 1)]
                ceiling = minOf(ceiling, current)
                restart(now)
                return g.takeIf { it != current }
            }
        }

        if (now - since < p.settleMs + p.intervalMs || samples <= 0) return null
        val clipped = clipSum / samples
        val g = decide(p, clipped, level(), sorted, current, quiet = now - lastStrong >= p.holdMs, ceiling = ceiling)
        if (g < current && clipped > p.clipDown) ceiling = minOf(ceiling, current)
        restart(now)
        return g.takeIf { it != current }
    }

    private fun dbfs(pow: Double) = 10 * Math.log10(pow + 1e-12)

    /**
     * The window's level: the median of its readings. A continuous signal gives its level, a band
     * with bursts its level between them: a burst that does not clip does not turn the gain down
     * (clipping does), and AM peaks do not move it.
     */
    private fun level(): Double {
        if (levels.isEmpty()) return -200.0
        val v = levels.sorted()
        return if (v.size % 2 == 1) v[v.size / 2] else (v[v.size / 2 - 1] + v[v.size / 2]) / 2
    }
}
