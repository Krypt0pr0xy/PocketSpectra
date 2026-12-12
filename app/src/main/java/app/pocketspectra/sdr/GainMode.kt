// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod

/**
 * What gain "Automatisch" runs (a fixed value in dB overrides all of it): [STICK] the tuner's own
 * AGC (LNA and mixer regulated by the tuner, as "Automatisch" did up to 1.15), [APP] the app's slow
 * control ([AutoGain]), [AUTO] per function the one that suits its signal ([auto]).
 */
enum class GainMode {
    AUTO, STICK, APP;

    companion object {
        /** The stored name, [AUTO] for anything unknown. */
        fun parse(name: String?): GainMode = entries.firstOrNull { it.name == name } ?: AUTO

        /** What runs for [f] (with [demod] for the radio) in [mode]: [STICK] or [APP], never [AUTO]. */
        fun effective(mode: GainMode, f: Function, demod: Demod): GainMode = if (mode == AUTO) auto(f, demod) else mode

        /**
         * The choice of [AUTO], one place for every function. The tuner's AGC regulates fast and
         * sees the whole band in front of its filter: right for a continuous signal, where the
         * danger is a strong station outside the narrowed tuner filter overloading the front end
         * unseen by the app (UKW: RDS died after minutes in 1.17.1). It follows the envelope of AM
         * and SSB and turns up in the pauses of intermittent traffic, so the next over starts
         * overloaded: there the app's slow control, which was made for exactly that. Where it is
         * not clear, the app's control (the behaviour since 1.16.0); those are to be confirmed on
         * a device (listed in the pull request).
         */
        fun auto(f: Function, demod: Demod): GainMode = when (f) {
            Function.RADIO -> when (demod) {
                // broadcast: continuous, constant envelope, strong neighbours outside the filter
                Demod.WFM -> STICK
                // PMR, amateur, marine: overs with pauses
                Demod.NFM -> APP
                // air band, MW/SW: the AGC would follow the modulation; SSB/CW/DSB: speech and keying
                Demod.AM, Demod.SAM, Demod.USB, Demod.LSB, Demod.CW, Demod.DSB -> APP
            }
            // continuous OFDM block; the search needs no acquisition per channel then
            Function.DAB -> STICK
            // TETRA, Tetrapol, P25 control channels: continuous carriers (to confirm)
            Function.TETRA, Function.TETRAPOL, Function.P25 -> STICK
            // weather satellites: continuous while in view, rising and falling over minutes (to confirm)
            Function.WXSAT, Function.LRPT -> STICK
            // ADS-B: 120 µs bursts between noise; the tuner's AGC regulates on the noise between
            // them and buries weak aircraft (why the app's control began with ADS-B in 1.16.0);
            // dump1090 practice is a fixed or its own adaptive gain, which the ADS-B profile follows
            Function.ADSB -> APP
            // DMR, dPMR, NXDN, D-Star, YSF, M17: overs with pauses (a repeater drops its carrier)
            Function.DIGIVOICE -> APP
            // packets and sensors: bursts with silence between them
            Function.ISM, Function.AIS, Function.ACARS, Function.APRS, Function.VDL2, Function.PAGER -> APP
            // radiosondes: continuous but weak, with strong ground traffic nearby (to confirm)
            Function.SONDE -> APP
            // short wave and time signal: SSB and AM keying (DCF77 lowers its carrier every second)
            Function.SSTV, Function.FAX, Function.RTTY, Function.FT8, Function.DCF77 -> APP
            Function.IDLE -> APP
        }
    }
}
