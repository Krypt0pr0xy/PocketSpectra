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
 *   function, band, sample rate, stick): a short measurement, then a jump of several steps
 *   computed from the level, repeated until the level is inside the window (at most
 *   [ACQUIRE_ROUNDS] rounds, about one to three seconds). Its result is the band's own gain.
 * - **The memory of strong signals.** Every reading over the window (or clipping) is a sighting of
 *   a strong signal; its level referred to the antenna (reading minus gain) is kept as the highest
 *   step at which it fits under [FIT_DBFS] (the lowest step if it fits nowhere). A clipped reading
 *   only gives a lower bound of the level; sustained clipping adds that it fits at most one step
 *   lower; the bound tightens as the gain comes down. Each transmission (sightings less than
 *   [PRESENT_MS] apart) is kept on its own, at most [MEMORY_MS] after its last sighting: the memory
 *   follows the loudest over of the last 10 minutes, not the loudest ever, so a station whose
 *   overs vary does not ratchet the gain down. Up to [MEMORY_SIGNALS] are kept (a newer one on
 *   the same step replaces an older one; beyond that the weakest goes). While the traffic goes on
 *   (a reading at most [RENEW_DB] weaker than a kept transmission) it is kept the full time; after
 *   the traffic ends for a lifetime that depends on what protecting against it costs against the
 *   band's own gain ([lifetimeMs]): [MEMORY_MS] up to [COST_FULL_TENTH], falling smoothly to the
 *   profile's hold at [COST_HOLD_TENTH] and for a signal that fits on no step. So a one-off burst
 *   that would cost a lot is forgotten after about the hold, and a much weaker station does not
 *   keep it. While a transmission is kept the gain stays at or under its step; when the gain is
 *   above it, the next slow decision takes it there.
 * - **Down, promptly** only on sustained clipping: each of [CLIP_PARTS] consecutive parts of
 *   [CLIP_PART_MS] clips; then straight to the step where the signal fits. A loud syllable or a
 *   single burst lands in one or two parts, not in all.
 * - **Down, slowly** when the level lies above the window in [LOUD_WINDOWS] windows of
 *   [Profile.intervalMs] in a row, or clipping over one exceeds [Profile.clipDown]. The level is
 *   the median of the 150 ms readings: the level between bursts, not raised by them or by AM
 *   peaks; an over that fills one window does not count.
 * - **Back up to the band's own gain**, in one step, never above a remembered transmission's step,
 *   and only as far as every reading of the last [Profile.holdMs] would still fit under
 *   [FIT_DBFS] there ([reach]): no reading of the hold may have clipped, and the traffic that goes
 *   on (also one too weak to count as a sighting at the low gain) is among the readings checked.
 *   A signal there most of the hold is the band's level: it is kept inside the window.
 * - **Beyond the band's own gain, slowly and held**: one step per [Profile.settleMs] +
 *   [Profile.intervalMs], only when no reading of the last [Profile.holdMs] was strong (clipping,
 *   or loud enough that the step up would bring it into the window). That a reading counts as
 *   strong when it would only reach the window after the step is the hysteresis: a step up never
 *   lands where the window's upper edge takes it back. Once after each acquisition, if the band
 *   turns out quieter than it was measured (an over during the measurement), one jump up by
 *   measurement instead of single steps, under the same conditions.
 *
 * Every path that raises the gain waits for the hold (without a clipped reading on the way back,
 * without a strong one beyond); none can act at the rate of traffic, and none takes the gain
 * where a reading of the hold would not fit. The exceptions are acquisition (on events) and the
 * one correction of a blind 20 dB step down made where clipping compressed the level: the first
 * clean reading of the same transmission measures the signal, and the gain goes to where it fits
 * if that is higher. A blind step happens only when an over clips near full scale, which the
 * memory prevents for every later over of the same station.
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

        /** Continuous digital channels (TETRA, TETRAPOL, P25): like DAB+, a little more headroom. */
        val DIGITAL = Profile("Digital", startTenthDb = 330, lowDbfs = -26.0, highDbfs = -18.0, clipDown = 2e-4, clipUpMax = 2e-5, intervalMs = 4_000, settleMs = 1_500)

        /**
         * Digital voice (DMR, dPMR, NXDN, D-Star, YSF, M17): mostly simplex or repeater overs with
         * silence between them, like analog voice. The noise of a silent channel is held as low as
         * there ([ANALOG]'s lower edge), the overs keep DIGITAL's headroom.
         */
        val DIGITAL_VOICE = DIGITAL.copy(lowDbfs = -30.0)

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

        /**
         * A strong signal "fits" while its 150 ms reading stays under this: for noise-like signals
         * (OFDM, many stations, FM with noise) the share of clipped samples is then under 1e-5, 2 dB
         * away from where clipping starts to count (about -8 dBFS).
         */
        const val FIT_DBFS = -10.0

        /** A strong signal that costs little to protect against is kept this long after it was last seen: longer than the pauses of PMR, air band or a sensor. */
        const val MEMORY_MS = 600_000L

        /** Up to this cost (gain under the band's own, 0.1 dB) a signal is kept for [MEMORY_MS]. */
        const val COST_FULL_TENTH = 200

        /** From this cost on (and for a signal that fits on no step) only for the profile's hold. */
        const val COST_HOLD_TENTH = 400

        /** A reading at most this much weaker than a kept transmission renews it: the overs of a station vary by several dB. */
        const val RENEW_DB = 15.0

        /** A reading at most this much over the quietest one since acquisition is the floor (band noise or the ADC's own), not a signal. */
        const val NEAR_FLOOR_DB = 3.0

        /** Transmissions kept at most (the strongest stay). */
        const val MEMORY_SIGNALS = 8

        /** A clipping level at or over this is compressed by the ADC: it says little about the true level. */
        const val COMPRESSED_DBFS = -3.0

        /** The upward correction after an acquisition: rounds at most. */
        const val CORRECTION_ROUNDS = 2

        /** A strong signal is "there" until this long after its last loud reading: one transmission. */
        const val PRESENT_MS = 1_000L

        /** The slow "too loud" decision needs this many windows in a row over the window (13-24 s). */
        const val LOUD_WINDOWS = 2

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
            Function.TETRA, Function.TETRAPOL, Function.P25 -> DIGITAL
            Function.DIGIVOICE -> DIGITAL_VOICE
            Function.WXSAT, Function.LRPT -> SAT
            Function.RADIO, Function.SSTV, Function.FAX, Function.RTTY, Function.FT8, Function.DCF77 -> ANALOG
        }

        /** The tuner step nearest to [tenthDb]. */
        fun nearest(gains: List<Int>, tenthDb: Int): Int = gains.minByOrNull { kotlin.math.abs(it - tenthDb) } ?: tenthDb

        /** The highest step at or below [tenthDb], the lowest step if there is none. */
        private fun floorStep(sorted: List<Int>, tenthDb: Int): Int = sorted.lastOrNull { it <= tenthDb } ?: sorted.first()

        /**
         * One slow decision from a window: down on clipping (one step, two on heavy clipping) or a
         * level over the window (to the window's middle, at least one step), down to [limit] (where the remembered strong signal fits) when above it.
         * Up only when nothing clips. Back to the band's own gain [band] in one step, but not above
         * [reach] (where every reading of the hold still fits); beyond it one step and only when
         * [quiet] (no strong reading during the hold); never above [limit].
         */
        fun decide(p: Profile, clip: Double, levelDbfs: Double, gains: List<Int>, current: Int, quiet: Boolean, limit: Int = Int.MAX_VALUE, band: Int = current, reach: Int = if (quiet) Int.MAX_VALUE else current): Int {
            if (gains.isEmpty()) return current
            val sorted = gains.sorted()
            val i = sorted.indexOf(nearest(sorted, current))
            return when {
                clip > p.clipDown * 10 -> minOf(sorted[maxOf(0, i - 2)], floorStep(sorted, limit))
                clip > p.clipDown -> minOf(sorted[maxOf(0, i - 1)], floorStep(sorted, limit))
                // a level over the window long enough to count is measured well: to the middle
                levelDbfs > p.highDbfs -> minOf(sorted[maxOf(0, i - 1)], floorStep(sorted, current + Math.round(((p.lowDbfs + p.highDbfs) / 2 - levelDbfs) * 10).toInt()), floorStep(sorted, limit))
                current > limit -> floorStep(sorted, limit)
                clip > p.clipUpMax -> current
                current < minOf(band, limit) -> maxOf(current, floorStep(sorted, minOf(band, limit, reach)))
                !quiet -> current
                i + 1 < sorted.size && sorted[i + 1] <= limit -> sorted[i + 1]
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
    private var rounds = ACQUIRE_ROUNDS
    private var downOnly = false  // a re-check after a wider front end: may only go down

    private var since = 0L           // last event or gain change
    private var measuring = false    // a reading with samples has come since then (it was dropped)
    private var firstAt = 0L         // its time: the windows start there
    private var clipSum = 0.0        // slow window (acquisition: its measurement)
    private var samples = 0.0
    private val levels = ArrayList<Double>()  // RMS of each reading in the window
    private var peak = -200.0        // loudest reading of the window
    private var partStart = 0L       // prompt step down: the running part and the last finished ones
    private var partClip = 0.0
    private var partPow = 0.0
    private var partN = 0.0
    private val parts = ArrayDeque<DoubleArray>()  // per part: clipped share, mean power
    private var lastStrong = Long.MIN_VALUE / 2
    private var loudWindows = 0      // slow windows in a row whose level lay over the window

    /** The band's own gain: what acquisition found, moved by steps the band itself asked for (not by strong signals). */
    var bandTenth = -1
        private set

    /** A remembered transmission: the highest step (0.1 dB) at which it fits, and when it was last seen. */
    private class Signal(var fitTenth: Int, var seen: Long, var renewed: Long)
    private val memory = ArrayList<Signal>()

    /** A reading of the last [Profile.holdMs]: when, at which gain, its RMS, whether it clipped. */
    private class Reading(val t: Long, val gain: Int, val rms: Double, val clipped: Boolean)
    private val recent = ArrayDeque<Reading>()
    private var floorDbfs = 0.0       // the quietest reading since acquisition

    /** The strongest remembered signal's step, none = [Int.MAX_VALUE]. */
    val memoryTenth: Int get() = memory.minOfOrNull { it.fitTenth } ?: Int.MAX_VALUE
    private var lastLoud = Long.MIN_VALUE / 2
    private var correctionDue = false  // the one upward correction after an acquisition
    private var upOnly = false         // that correction runs: a short acquisition that may only go up
    private var overshootCheck = false // a blind 20 dB step down: the first clean reading of the same transmission may correct it

    /**
     * The old gain says nothing about what comes now (another function, band, sample rate, stick,
     * a channel of the DAB+ scan): find the gain anew, quickly, in at most [maxRounds] rounds.
     * Forgets the strong signal's memory: it belonged to the old situation.
     */
    fun acquire(now: Long, maxRounds: Int = ACQUIRE_ROUNDS) {
        acquiring = true
        downOnly = false
        upOnly = false
        correctionDue = false
        overshootCheck = false
        round = 0
        rounds = maxRounds
        lastStrong = Long.MIN_VALUE / 2
        bandTenth = -1
        forget()
        restart(now)
    }

    /**
     * The receiver's front end changed (e.g. the tuner's filter width). Narrower: the level can only
     * fall, the measurement starts again. [widened]: the level may rise, one quick measurement
     * that may only step down. The memory and the band's own gain are kept either way.
     */
    fun frontEndChanged(now: Long, widened: Boolean) {
        if (widened && !acquiring) {
            acquiring = true
            downOnly = true
            round = 0
            rounds = 1
        }
        restart(now)
    }

    /** Measures anew in the same situation (a small retune, a gain change): the windows start again. */
    fun restart(now: Long) {
        since = now
        measuring = false
        clipSum = 0.0; samples = 0.0; peak = -200.0
        levels.clear()
        partClip = 0.0; partPow = 0.0; partN = 0.0
        parts.clear()
    }

    private fun forget() {
        memory.clear()
        recent.clear()
        floorDbfs = 0.0
        lastLoud = Long.MIN_VALUE / 2
    }

    /**
     * How far the gain may go back up towards the band's own gain at [current]: the highest gain
     * at which every reading of the last hold still fits under [FIT_DBFS] (its level referred to
     * the antenna, reading minus gain) and the window's level stays under [Profile.highDbfs];
     * [Int.MIN_VALUE] if a reading of the hold clipped (its level is unknown). Readings within
     * [NEAR_FLOOR_DB] of the quietest one since acquisition are the floor (at a low gain the ADC's
     * own), which says nothing about the antenna.
     */
    private fun reach(current: Int): Int {
        if (recent.any { it.clipped }) return Int.MIN_VALUE
        val quiet = floorDbfs + NEAR_FLOOR_DB
        var r = recent.filter { it.rms > quiet }.maxOfOrNull { it.rms - it.gain / 10.0 }
            ?.let { Math.round((FIT_DBFS - it) * 10).toInt() } ?: Int.MAX_VALUE
        // a signal there most of the hold is the band's level (the slow decision keeps the median
        // inside the window): not above the gain that keeps it there
        val median = recent.map { it.rms - it.gain / 10.0 }.sorted()[recent.size / 2] + current / 10.0
        if (median > quiet) r = minOf(r, current + Math.round((profile.highDbfs - median) * 10).toInt())
        return r
    }

    /**
     * How long a signal that fits at [fitTenth] is kept after its last sighting: [MEMORY_MS] while
     * protecting against it costs at most [COST_FULL_TENTH] under the band's own gain, then falling
     * smoothly (geometrically) to the profile's hold at [COST_HOLD_TENTH]; the hold for a signal
     * that fits on no step. Never shorter than the hold.
     */
    fun lifetimeMs(fitTenth: Int, sorted: List<Int>): Long {
        val hold = profile.holdMs
        if (fitTenth < sorted.first()) return hold
        val cost = bandTenth - floorStep(sorted, fitTenth)
        if (cost <= COST_FULL_TENTH) return MEMORY_MS
        if (cost >= COST_HOLD_TENTH) return hold
        val x = (cost - COST_FULL_TENTH).toDouble() / (COST_HOLD_TENTH - COST_FULL_TENTH)
        return maxOf(hold, (MEMORY_MS * Math.pow(hold.toDouble() / MEMORY_MS, x)).toLong())
    }

    /** The step the remembered signals limit the gain to (the lowest step for one that fits nowhere), [Int.MAX_VALUE] if none. */
    private fun limit(sorted: List<Int>): Int = memoryTenth.let { if (it == Int.MAX_VALUE) it else floorStep(sorted, it) }

    /** A strong signal seen at [current]: remember where it fits. */
    private fun sight(clip: Double, rms: Double, current: Int, sorted: List<Int>, i: Int, now: Long) {
        val clipped = clip > profile.clipDown
        if (!clipped && rms <= profile.highDbfs) return
        lastLoud = now
        remember(current + Math.round((FIT_DBFS - rms) * 10).toInt(), now, sorted)
    }

    /**
     * A strong signal fits at most at [fitTenth] (seen at [now]), kept as the step at or under it.
     * Within one transmission (one seen less than [PRESENT_MS] ago) it is that transmission, its
     * estimate refined (a clipped reading's bound tightens as the gain comes down); else a new one.
     * Each transmission keeps its own fit: a later, weaker over does not inherit an earlier extreme.
     */
    private fun remember(fitTenth: Int, now: Long, sorted: List<Int>) {
        val fit = if (fitTenth < sorted.first()) fitTenth else floorStep(sorted, fitTenth)
        val same = memory.filter { now - it.seen < PRESENT_MS }.maxByOrNull { it.seen }
        if (same != null) {
            same.fitTenth = minOf(same.fitTenth, fit)
            same.seen = now
        } else {
            memory += Signal(fit, now, now)
        }
        // a newer transmission on the same step makes an older one redundant
        memory.removeAll(memory.filter { r -> memory.any { q -> q.fitTenth == r.fitTenth && q.seen > r.seen } })
        if (memory.size > MEMORY_SIGNALS) memory.remove(memory.maxBy { it.fitTenth })
    }

    /**
     * One reading of the engine ([clipped share, RMS dBFS, samples]) at [now], with the tuner at
     * [current] (one of [gains]): the gain to set now, or null to stay.
     */
    fun step(level: DoubleArray, now: Long, gains: List<Int>, current: Int): Int? {
        if (gains.isEmpty() || level.size < 3 || level[2] <= 0) return null
        if (!measuring) {  // may still hold samples from before the change
            measuring = true
            firstAt = now
            partStart = now
            return null
        }
        val p = profile
        val sorted = gains.sorted()
        val i = sorted.indexOf(nearest(sorted, current))
        if (bandTenth < 0) bandTenth = current
        val upDb = if (i + 1 < sorted.size) (sorted[i + 1] - sorted[i]) / 10.0 else 0.0
        val clip = level[0]
        val rms = level[1]
        val n = level[2]
        // strong: it clips, or the step up would bring it into the window
        if (clip > p.clipUpMax || rms + upDb >= p.lowDbfs) lastStrong = now
        recent.addLast(Reading(now, current, rms, clip > p.clipUpMax))
        floorDbfs = minOf(floorDbfs, rms)
        while (now - recent.first().t >= p.holdMs) recent.removeFirst()
        // a reading at most RENEW_DB weaker than a kept transmission: that traffic goes on
        val heard = rms - current / 10.0
        for (r in memory) if (heard >= FIT_DBFS - r.fitTenth / 10.0 - RENEW_DB) r.renewed = now
        if (memory.isNotEmpty() && bandTenth >= 0) memory.removeAll { now - it.seen >= MEMORY_MS || now - it.renewed >= lifetimeMs(it.fitTenth, sorted) }

        if (acquiring || now - since >= p.settleMs) {
            clipSum += clip * n
            samples += n
            levels += rms
            peak = maxOf(peak, rms)
        }
        if (acquiring) {
            if (now - firstAt < p.acquireMs) return null
            var g = acquireStep(p, clipSum / samples, level(), peak, sorted, current)
            if (downOnly) g = minOf(g, current)
            if (upOnly) g = maxOf(current, minOf(g, limit(sorted)))
            round++
            if (g == current || round >= rounds) {
                acquiring = false
                if (!downOnly && !upOnly) correctionDue = true
                bandTenth = if (downOnly) minOf(bandTenth, g) else if (upOnly) maxOf(bandTenth, g) else g
                downOnly = false
                upOnly = false
            }
            restart(now)
            return g.takeIf { it != current }
        }

        sight(clip, rms, current, sorted, i, now)
        val limit = limit(sorted)
        if (overshootCheck) {
            // after a blind step: the first reading of the same transmission that does not clip
            // measures it; if it fits higher, go there once (never above the band's own gain)
            if (now - lastLoud >= PRESENT_MS) overshootCheck = false
            else if (clip <= p.clipDown && rms > p.highDbfs) {
                overshootCheck = false
                val fit = minOf(limit, floorStep(sorted, bandTenth))
                if (fit > current) {
                    restart(now)
                    return fit
                }
            }
        }

        // prompt step down: clipping in each of the last CLIP_PARTS parts, to where the signal fits
        partClip += clip * n
        partPow += Math.pow(10.0, rms / 10) * n
        partN += n
        if (now - partStart >= CLIP_PART_MS) {
            parts.addLast(doubleArrayOf(partClip / partN, partPow / partN))
            if (parts.size > CLIP_PARTS) parts.removeFirst()
            partClip = 0.0; partPow = 0.0; partN = 0.0
            partStart = now
            if (parts.size == CLIP_PARTS && parts.all { it[0] > p.clipDown }) {
                // it clipped here for 1.5 s: it fits at most one step lower (a clipped reading's
                // level is only a lower bound). Where the level is compressed near full scale it
                // says little about how far: at least [ACQUIRE_CLIP_DROP_TENTH] down then, so a very
                // strong signal is measured within seconds
                remember(if (i == 0) current - 1 else sorted[i - 1], now, sorted)
                var g = minOf(sorted[maxOf(0, i - 1)], floorStep(sorted, memoryTenth))
                val partsDbfs = 10 * Math.log10(parts.sumOf { it[1] } / CLIP_PARTS + 1e-12)
                if (partsDbfs >= COMPRESSED_DBFS) {
                    g = minOf(g, floorStep(sorted, current - ACQUIRE_CLIP_DROP_TENTH))
                    overshootCheck = true
                }
                restart(now)
                return g.takeIf { it != current }
            }
        }

        if (now - since < p.settleMs + p.intervalMs || samples <= 0) return null
        val clipped = clipSum / samples
        // too loud by level only for LOUD_WINDOWS windows in a row: an over of a few seconds that
        // fills one window is not the band's level (it would pump down and up again)
        loudWindows = if (level() > p.highDbfs) loudWindows + 1 else 0
        val lvl = if (loudWindows >= LOUD_WINDOWS) level() else minOf(level(), p.highDbfs)
        if (loudWindows >= LOUD_WINDOWS) loudWindows = 0
        val quiet = now - lastStrong >= p.holdMs
        if (correctionDue && quiet) {
            // once after an acquisition: the band is quieter than measured (an over during the
            // measurement): measure it again as acquisition does, upwards only, at most
            // [CORRECTION_ROUNDS] rounds, the loudest reading under the window's top
            correctionDue = false
            if (lvl < p.lowDbfs && clipped <= p.clipUpMax && current < limit) {
                acquiring = true
                upOnly = true
                round = 0
                rounds = CORRECTION_ROUNDS
                restart(now)
                return null
            }
        }
        val g = decide(p, clipped, lvl, sorted, current, quiet = quiet, limit = limit, band = bandTenth, reach = reach(current))
        // the band's own gain moves with what the band asks for, not with a strong signal
        if ((g < current && clipped <= p.clipDown && lvl > p.highDbfs) || g > bandTenth) bandTenth = g
        if (g < current && clipped > p.clipDown) remember(g, now, sorted)  // it clipped here
        restart(now)
        return g.takeIf { it != current }
    }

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
