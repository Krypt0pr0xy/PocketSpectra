// SPDX-License-Identifier: GPL-2.0-or-later
// Own TETRA transmitters for the automatic voice choice test: a trunked base station's main
// carrier (continuous downlink, EN 300 392-2 clause 9.4.4) and a Direct Mode radio (EN 300 396-2
// clause 9.4.3: DM synchronization and normal bursts, carrier off between them), pi/4-DQPSK with a
// root raised cosine of roll-off 0.35, 18 kSym/s, as u8 I/Q at 240 kS/s. The blocks are random
// bits: the recogniser looks at nothing but the fixed fields.
#pragma once
#include "tetra.h"
#include "tetra_dmo.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <random>
#include <vector>

namespace tetratx {

using B = std::vector<uint8_t>;
using Sym = std::vector<std::complex<double>>;  // one per symbol, 0 = carrier off

inline int dphi(int b1, int b2) { return TetraDmoDetector::dphi(b1, b2); }
// clause 9.4.4.3.6 (DMO 9.4.3.3.5): the pair at 1-based bit position pos cancels the phase of symbols n1..n2
inline void phaseAdjust(B& bits, int pos, int n1, int n2) {
    int sum = 0;
    for (int n = n1; n <= n2; n++) sum += dphi(bits[2 * n - 2], bits[2 * n - 1]);
    const int want = ((-sum) % 8 + 8) % 8;
    static const int pairs[4][2] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
    for (auto& p : pairs)
        if (dphi(p[0], p[1]) == want) { bits[pos - 1] = (uint8_t)p[0]; bits[pos] = (uint8_t)p[1]; }
}
inline void randomBits(B& b, size_t from, size_t n, std::mt19937& rng) { for (size_t i = 0; i < n; i++) b[from + i] = (uint8_t)(rng() & 1); }
inline void frequencyCorrection(B& b, size_t at) { for (int i = 0; i < 80; i++) b[at + (size_t)i] = (i < 8 || i >= 72) ? 1 : 0; }

// DMO: a 470-bit burst (table 15 / table 16)
inline B dmoSync(std::mt19937& rng) {
    B b(470, 0);
    std::copy(TetraDmoDetector::kP3, TetraDmoDetector::kP3 + 12, b.begin());
    frequencyCorrection(b, 14);
    randomBits(b, 94, 120, rng);  // SCH/S (scrambled DMAC-SYNC in a real burst)
    std::copy(TetraDmoDetector::kSyncSeq, TetraDmoDetector::kSyncSeq + 38, b.begin() + 214);
    randomBits(b, 252, 216, rng);  // SCH/H
    phaseAdjust(b, 13, 8, 126);
    return b;
}
inline B dmoNormal(bool stch, std::mt19937& rng) {
    B b(470, 0);
    const uint8_t* pre = stch ? TetraDmoDetector::kP2 : TetraDmoDetector::kP1;
    const uint8_t* tr = stch ? TetraDmoDetector::kNormal2 : TetraDmoDetector::kNormal1;
    std::copy(pre, pre + 12, b.begin());
    randomBits(b, 14, 216, rng);
    std::copy(tr, tr + 22, b.begin() + 230);
    randomBits(b, 252, 216, rng);
    phaseAdjust(b, 13, 8, 126);
    return b;
}

// A Direct Mode transmission of `multiframes` multiframes (18 frames of 4 timeslots): the
// master's DM-SETUP in synchronization bursts in timeslots 1 and 3 of the first two frames, then
// traffic in normal bursts in timeslot 1, a synchronization burst in frame 18 (timeslots 1 and 3);
// the carrier is off in the other timeslots and in each burst's guard (34 bits before, 6 after).
inline void dmoCall(Sym& sym, int multiframes, std::mt19937& rng) {
    double ph = 0.7;
    for (int m = 0; m < multiframes; m++)
        for (int f = 1; f <= 18; f++)
            for (int tn = 1; tn <= 4; tn++) {
                const bool setup = m == 0 && f <= 2;
                B burst;
                if ((tn == 1 || tn == 3) && (setup || f == 18)) burst = dmoSync(rng);
                else if (tn == 1) burst = dmoNormal(f % 6 == 0, rng);
                for (int j = 0; j < 255; j++) {
                    const int bit = 2 * j - 34;
                    if (burst.empty() || bit < 0 || bit >= 470) { sym.push_back(0); continue; }
                    ph += dphi(burst[(size_t)bit], burst[(size_t)bit + 1]) * M_PI / 4;
                    sym.push_back(std::polar(1.0, ph));
                }
            }
}

// A trunked main carrier: every timeslot a burst; synchronization bursts (with the frequency
// correction field and a SYNC PDU coded by TetraDecoder's own coder) in frame 18, normal bursts
// with training sequence 1 or 2 elsewhere (as tests/tetra/tetra_test.cpp builds them)
inline void tmoCarrier(Sym& sym, int nSlots, std::mt19937& rng) {
    B pdu;
    auto put = [&](long v, int n) { for (int i = n - 1; i >= 0; i--) pdu.push_back((uint8_t)((v >> i) & 1)); };
    put(3, 4); put(17, 6); put(0, 2); put(18, 5); put(7, 6); put(0, 8); put(262, 10); put(1001, 14); put(2, 2); put(1, 2); put(1, 1);
    const B sb = TetraDecoder::encodeBlock(pdu, 0);
    double ph = 0.3;
    int fn = 15, mn = 7;
    for (int s = 0; s < nSlots; s++) {
        const int tn = s % 4 + 1;
        if (s && tn == 1 && ++fn > 18) { fn = 1; mn = mn % 60 + 1; }
        B b(510, 0);
        for (int i = 0; i < 12; i++) b[(size_t)i] = TetraDecoder::kNormal3[10 + i];
        for (int i = 0; i < 10; i++) b[500 + (size_t)i] = TetraDecoder::kNormal3[i];
        if (fn == 18 && (mn + tn) % 4 == 3) {
            frequencyCorrection(b, 14);
            std::copy(sb.begin(), sb.end(), b.begin() + 94);
            for (int i = 0; i < 38; i++) b[214 + (size_t)i] = TetraDecoder::kSyncSeq[i];
            randomBits(b, 252, 248, rng);
            phaseAdjust(b, 13, 8, 108);
            phaseAdjust(b, 499, 109, 249);
        } else {
            randomBits(b, 14, 230, rng);
            const uint8_t* tr = tn == 1 ? TetraDecoder::kNormal2 : TetraDecoder::kNormal1;
            for (int i = 0; i < 22; i++) b[244 + (size_t)i] = tr[i];
            randomBits(b, 266, 234, rng);
            phaseAdjust(b, 13, 8, 122);
            phaseAdjust(b, 499, 123, 249);
        }
        for (int j = 0; j < 255; j++) {
            ph += dphi(b[2 * (size_t)j], b[2 * (size_t)j + 1]) * M_PI / 4;
            sym.push_back(std::polar(1.0, ph));
        }
    }
}

inline double rrc(double t) {
    const double a = 0.35;
    if (std::fabs(t) < 1e-9) return 1 - a + 4 * a / M_PI;
    if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-6)
        return a / std::sqrt(2.0) * ((1 + 2 / M_PI) * std::sin(M_PI / (4 * a)) + (1 - 2 / M_PI) * std::cos(M_PI / (4 * a)));
    return (std::sin(M_PI * t * (1 - a)) + 4 * a * t * std::cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - 16 * a * a * t * t));
}

// symbols -> u8 I/Q at fs, carrier at off + ferr; amplitude about `amp` (RMS), noise per component
inline std::vector<uint8_t> iq(const Sym& sym, double fs, double off, double ferr, double amp, float noise, std::mt19937& rng) {
    const double sps = fs / 18000;
    const size_t ns = (size_t)((double)sym.size() * sps) + 400;
    std::vector<std::complex<double>> bb(ns);
    for (size_t s = 0; s < sym.size(); s++) {
        if (sym[s] == std::complex<double>(0)) continue;
        const double c = 200 + (double)s * sps;
        for (long i = (long)(c - 8 * sps); i <= (long)(c + 8 * sps); i++)
            if (i >= 0 && i < (long)ns) bb[(size_t)i] += sym[s] * rrc(((double)i - c) / sps);
    }
    std::normal_distribution<double> nd(0, noise);
    std::vector<uint8_t> cu8(2 * ns);
    for (size_t i = 0; i < ns; i++) {
        const std::complex<double> x = bb[i] * amp * std::polar(1.0, 2 * M_PI * (off + ferr) * (double)i / fs);
        cu8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (x.real() + nd(rng))), 0, 255);
        cu8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (x.imag() + nd(rng))), 0, 255);
    }
    return cu8;
}

}  // namespace tetratx
