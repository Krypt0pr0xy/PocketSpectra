// SPDX-License-Identifier: GPL-2.0-or-later
// Width of the tuner's IF filter: the only place where the app keeps unwanted signals out. Nothing
// is removed in software (no notches); what lies outside the filter never reaches the stick's ADC,
// what lies inside the wanted channel stays.
//
// What the bundled librtlsdr (third_party/rtl-sdr, osmocom 2.0.3) offers, per tuner:
//   R820T, R828D  rtlsdr_set_tuner_bandwidth() -> r820t_set_bw() -> r82xx_set_bandwidth(): a low-IF
//                 filter of 350 kHz ... 2.43 MHz in steps (r82xx_if_low_pass_bw_table plus the two
//                 high-pass corners), 6/7/8 MHz above that. The driver takes the narrowest step that is
//                 at least the request (r82xxWidth() mirrors it), moves its IF so the passband stays
//                 centred on the tuned frequency (by the driver's own model of the filter: upper
//                 edge fixed by the high-pass corners in use, IF = upper edge - width / 2) and
//                 retunes; the centre frequency does not change.
//                 0 = automatic: the width follows the sample rate (rtlsdr_set_sample_rate() applies
//                 the stored request again, or the rate when it is 0).
//   E4000         three I/Q low-pass filters (mix 1.9-27 MHz, RC 1.0-21.4 MHz, channel 2.15-5.5 MHz,
//                 closest value). Their corners sit at or above half of every sample rate the app
//                 uses, so narrowing them cuts nothing inside the sampled band: not used.
//   FC0012/FC0013 set_bw is an empty function in the driver.
//   FC2580        set_bw always selects the same filter mode, whatever is asked.
// rtl_tcp: the osmocom protocol (third_party/rtl-sdr/src/rtl_tcp.c, also rtl-sdr-blog) has no
// command for it and ignores unknown ones; only the librtlsdr fork has one (0x40). The server gives
// no answer either way, so the app cannot know whether it worked: it is not sent.
// Direct sampling: the signal bypasses the tuner, there is nothing to set.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace tunerfilter {

// librtlsdr's enum rtlsdr_tuner
constexpr int kR820T = 5, kR828D = 6;

inline bool settable(int tunerType) { return tunerType == kR820T || tunerType == kR828D; }

// The width (Hz) r82xx_set_bandwidth() in the bundled driver sets for a request of [req] Hz.
inline int r82xxWidth(int req) {
    static const int lp[] = {1700000, 1600000, 1550000, 1450000, 1200000, 900000, 700000, 550000, 450000, 350000};
    const int hp1 = 350000, hp2 = 380000;
    if (req > 7000000) return 8000000;
    if (req > 6000000) return 7000000;
    if (req > lp[0] + hp1 + hp2) return 6000000;
    int bw = req, real = 0;
    if (bw > lp[0] + hp1) { bw -= hp2; real += hp2; }
    if (bw > lp[0]) { bw -= hp1; real += hp1; }
    int i = 0;
    while (i < 10 && !(bw > lp[i])) i++;
    return real + lp[i - 1];
}

// The IF (Hz) r82xx_set_bandwidth() sets for a request of [req] Hz: 3.57/4.57 MHz for the 6/7/8 MHz
// modes, else the middle of the low-IF passband (upper edge 2.3 MHz plus the high-pass corners in use).
inline int r82xxIf(int req) {
    static const int lp[] = {1700000, 1600000, 1550000, 1450000, 1200000, 900000, 700000, 550000, 450000, 350000};
    const int hp1 = 350000, hp2 = 380000;
    if (req > 6000000) return 4570000;
    if (req > lp[0] + hp1 + hp2) return 3570000;
    int bw = req, real = 0, upper = 2300000;
    if (bw > lp[0] + hp1) { bw -= hp2; real += hp2; upper += hp2; }
    if (bw > lp[0]) { bw -= hp1; real += hp1; upper += hp1; }
    int i = 0;
    while (i < 10 && !(bw > lp[i])) i++;
    return upper - (real + lp[i - 1]) / 2;
}

// Lowest stick centre (Hz) at which an R820T/R828D still receives without direct sampling or an
// upconverter. r82xx_set_pll() runs the VCO from 1.77 to 3.54 GHz and divides it by at most 64,
// so the local oscillator (centre + IF) cannot go below 1.77 GHz / 64 = 27.656 MHz (the driver
// rounds to whole kHz: 27656.5 kHz and up). Below that the PLL does not lock, the floor drops to
// the ADC's own noise and nothing says so. [widthReq]: the filter request, or the sample rate when
// the width follows it (automatic; also what an rtl_tcp server sets). 1.92 MS/s: 25.98 MHz,
// 2.048 MS/s: 26.03 MHz, 240/256 kS/s: 25.53 MHz.
constexpr int64_t kR82xxLowestLoHz = 27656500;
inline int64_t r82xxLowestCentre(int widthReq) { return kR82xxLowestLoHz - r82xxIf(widthReq); }

// The same for any width request() may set at [rate] (all steps up to the automatic one): a
// narrower step without the high-pass corners has a lower IF (1.7 MHz: 1.45 MHz), so the limit is
// the highest of them. 1.92 MS/s: 26.21 MHz; 240 kS/s: 25.53 MHz (no narrower step).
inline int64_t r82xxLowestCentreAnyWidth(uint32_t rate) {
    int64_t hi = r82xxLowestCentre((int)rate);
    for (int req = 350000; req < (int)rate; req += 10000) hi = std::max(hi, r82xxLowestCentre(req));
    return hi;
}

// Margin between the outermost used frequency and the nominal filter edge, on each side: the
// driver's widths are an empirical table, not measured edges, and the filter is shallow near its
// edge. 50 kHz, or 10 % of the distance from the centre if that is more.
inline double guardHz(double halfHz) { return std::max(50000.0, 0.10 * halfHz); }

// The request for rtlsdr_set_tuner_bandwidth(). [halfHz]: everything that must pass lies within
// +-halfHz of the tuned frequency (the stick centre). 0 = automatic (follow the sample rate): when
// the tuner has no such filter, or a narrower filter would not be narrower than the automatic one.
inline uint32_t request(int tunerType, double halfHz, uint32_t rate) {
    if (!settable(tunerType) || rate == 0 || !(halfHz >= 0)) return 0;
    double need = 2 * (halfHz + guardHz(halfHz));
    if (need >= rate) return 0;
    int w = r82xxWidth((int)std::ceil(need));
    return w < r82xxWidth((int)rate) ? (uint32_t)w : 0;
}

// Half of the span [lo, hi] (Hz relative to the stick centre) seen from the centre.
inline double halfSpan(double lo, double hi) { return std::max(std::fabs(lo), std::fabs(hi)); }

}  // namespace tunerfilter
