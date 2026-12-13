// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.sdr

import app.pocketspectra.data.Demod

/**
 * What gain "Automatisch" runs (a fixed value in dB overrides all of it): [STICK] the tuner's own
 * AGC (as "Automatisch" did up to 1.15: librtlsdr's tuner gain mode 0; on R820T/R828D the LNA and
 * mixer regulate themselves, the VGA is fixed), [APP] the app's slow control ([AutoGain]), [AUTO]
 * per function the one that suits its signal ([auto]).
 */
enum class GainMode {
    AUTO, STICK, APP;

    companion object {
        /** The stored name, [AUTO] for anything unknown. */
        fun parse(name: String?): GainMode = entries.firstOrNull { it.name == name } ?: AUTO

        /**
         * What runs for [f] (with [demod] for the radio) in [mode]: [STICK] or [APP], never [AUTO].
         * Without a tuner AGC ([stickAgc] false) always [APP].
         */
        fun effective(mode: GainMode, f: Function, demod: Demod, stickAgc: Boolean = true): GainMode =
            if (!stickAgc) APP else if (mode == AUTO) auto(f, demod) else mode

        /**
         * Whether the tuner named in the engine's device [info] ("…, Tuner R820T") has an AGC that
         * gain mode 0 switches on. In the bundled librtlsdr `fc0012_set_gain_mode` and
         * `fc2580_set_gain_mode` do nothing (librtlsdr.c), so the gain would stay where it was;
         * E4000 (`e4k_enable_manual_gain`), FC0013 (register 0x0d bit 3) and R820T/R828D
         * (`r82xx_set_gain`) switch their AGC. rtl_tcp servers run librtlsdr too: the same rule.
         */
        fun stickAgc(info: String): Boolean = !info.contains("Tuner FC0012") && !info.contains("Tuner FC2580")

        /**
         * The choice of [AUTO], one place for every function. The tuner's AGC regulates its input
         * stages itself, fast: right for a continuous signal, and since 1.17.1 the app's control,
         * which measures only behind the tuner's filter, lost reception there (RDS after minutes,
         * DMR silent, DAB+ search empty: issue #54). It follows the envelope of AM and SSB and
         * turns up in the pauses of intermittent analog traffic, so the next over starts
         * overloaded or the noise pumps: there the app's slow control, made for exactly that.
         * "To confirm" marks the choices that still need a device.
         */
        fun auto(f: Function, demod: Demod): GainMode = when (f) {
            Function.RADIO -> when (demod) {
                // broadcast: continuous, constant envelope
                Demod.WFM -> STICK
                // PMR, amateur, marine: analog overs with pauses (the AGC would raise the noise in them)
                Demod.NFM -> APP
                // air band, MW/SW: the AGC would follow the modulation; SSB/CW/DSB: speech and keying
                Demod.AM, Demod.SAM, Demod.USB, Demod.LSB, Demod.CW, Demod.DSB -> APP
            }
            // continuous OFDM block; the search then needs no acquisition per channel
            Function.DAB -> STICK
            // TETRA, Tetrapol, P25 control channels: continuous carriers
            Function.TETRA, Function.TETRAPOL, Function.P25 -> STICK
            // weather satellites: continuous while in view, rising and falling over minutes
            Function.WXSAT, Function.LRPT -> STICK
            // DMR, dPMR, NXDN, D-Star, YSF, M17: constant-envelope 4FSK, nothing for the AGC to pump
            // on; at 240 kS/s the app's control sees nothing outside 240 kHz (DMR silent on 1.17.1)
            Function.DIGIVOICE -> STICK
            // radiosondes: a continuous transmission for the whole flight
            Function.SONDE -> STICK
            // ADS-B: sparse 120 µs pulses; an AGC regulates on the noise between them, dump1090 and
            // readsb practice is a fixed or their own adaptive gain, which the ADS-B profile
            // follows (to confirm on a device)
            Function.ADSB -> APP
            // bursts with silence between them (to confirm: rtl_433, and rtl_fm in front of
            // multimon-ng, default to the tuner's AGC)
            Function.ISM, Function.AIS, Function.ACARS, Function.APRS, Function.VDL2, Function.PAGER -> APP
            // short wave and time signal: SSB and AM keying (DCF77 lowers its carrier every second)
            Function.SSTV, Function.FAX, Function.RTTY, Function.FT8, Function.DCF77 -> APP
            Function.IDLE -> APP
        }
    }
}
