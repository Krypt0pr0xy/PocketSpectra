// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Test transmitters at 2.4 MS/s for the Iridium recogniser: Iridium-like bursts (an unmodulated
// carrier as preamble, the downlink unique word, random DQPSK at 25 ksym/s, root-raised cosine
// 0.4) and, for the false-recognition checks, wideband copies of the forms of the app's other test
// signals: TETRA (pi/4-DQPSK 18 ksym/s, uplink bursts of 14.17 ms in 56.67 ms frames, or a
// continuous downlink), DMR (4FSK 4800 sym/s, 27.5 ms bursts every 60 ms), GSM-like GMSK bursts
// (0.577 ms every 4.615 ms, 200 kHz), FSK pager, carriers. The symbols are random: the
// recogniser reads none of them.
#include <cmath>
#include <complex>
#include <cstdint>
#include <map>
#include <vector>

namespace irtx {
using cf = std::complex<float>;
constexpr double kRate = 2400000;

inline uint32_t xs(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }

// root-raised cosine, span symbols either side, sps samples per symbol, peak 1
inline std::vector<float> rrc(double alpha, int sps, int span) {
    std::vector<float> h(2 * span * sps + 1);
    for (int i = 0; i < (int)h.size(); i++) {
        const double t = (double)(i - span * sps) / sps;
        double v;
        if (std::fabs(t) < 1e-9) v = 1 - alpha + 4 * alpha / M_PI;
        else if (std::fabs(std::fabs(4 * alpha * t) - 1) < 1e-9)
            v = alpha / std::sqrt(2.0) * ((1 + 2 / M_PI) * std::sin(M_PI / (4 * alpha)) + (1 - 2 / M_PI) * std::cos(M_PI / (4 * alpha)));
        else v = (std::sin(M_PI * t * (1 - alpha)) + 4 * alpha * t * std::cos(M_PI * t * (1 + alpha))) / (M_PI * t * (1 - (4 * alpha * t) * (4 * alpha * t)));
        h[i] = (float)v;
    }
    return h;
}

enum Kind { IRIDIUM, TETRA, DMR, GSM, PAGER, CARRIER };

struct Burst {
    double startS = 0;      // from the start of the scene
    double offHz = 0;       // from the stick centre
    double lengthS = 0.02032;
    double snrDb = 20;      // in 41.667 kHz against the scene's noise
    Kind kind = IRIDIUM;
    int preSymbols = 64;    // Iridium: carrier preamble (simplex 64, duplex 16; 0 none)
    double holdShare = 0;   // Iridium: share of the body's symbols without a phase step on top of the
                            // random ones (real bursts' bodies are more peaked at the carrier than random data)
    uint32_t seed = 1;
};

// complex baseband of one burst at power 1 (mean over its length), starting at sample 0
inline std::vector<cf> render(const Burst& b) {
    uint32_t s = b.seed * 2654435761u + 12345;
    const int n = (int)std::lround(b.lengthS * kRate);
    std::vector<cf> out;
    if (b.kind == IRIDIUM || b.kind == TETRA) {
        const bool ir = b.kind == IRIDIUM;
        const double symRate = ir ? 25000 : 18000;
        const double sps = kRate / symRate;
        const int isps = (int)std::lround(sps);
        static const std::vector<float> hI = rrc(0.4, 96, 6);
        static const std::vector<float> hT = rrc(0.35, 133, 6);
        const std::vector<float>& h = ir ? hI : hT;
        const int span = ir ? 6 * 96 : 6 * 133;
        const int nSym = (int)(b.lengthS * symRate);
        out.assign(n + 2 * span + 1, cf(0, 0));
        static const int uw[12] = {0, 2, 2, 2, 2, 0, 0, 0, 2, 0, 0, 2};  // downlink unique word (phase steps x 90 degrees)
        double ph = 0;
        for (int k = 0; k < nSym; k++) {
            if (ir) {
                if (k < b.preSymbols) {}
                else if (k < b.preSymbols + 12) ph += uw[k - b.preSymbols] * M_PI / 2;
                else if (b.holdShare > 0 && (xs(s) % 1000) < b.holdShare * 1000) {}
                else ph += (xs(s) & 3) * M_PI / 2;
            } else {
                static const double steps[4] = {M_PI / 4, 3 * M_PI / 4, -M_PI / 4, -3 * M_PI / 4};
                ph += steps[xs(s) & 3];
            }
            const cf a = std::polar(1.f, (float)ph);
            const int c = (int)std::lround(k * sps);
            for (int i = 0; i < (int)h.size(); i++) {
                const int t = c + i;  // centre of the pulse at c + span
                if (t >= 0 && t < (int)out.size()) out[t] += a * h[i];
            }
        }
        (void)isps;
        out.erase(out.begin(), out.begin() + span);
        out.resize(n);
    } else if (b.kind == DMR || b.kind == PAGER || b.kind == GSM) {
        // continuous-phase FSK: DMR 4FSK 4800 sym/s +-648/+-1944 Hz; pager 2FSK 1200 bit/s +-4.5 kHz;
        // GSM-like MSK 270.833 kbit/s +-67.7 kHz with a short smoothing of the frequency
        const double symRate = b.kind == DMR ? 4800 : b.kind == PAGER ? 1200 : 270833;
        const double sps = kRate / symRate;
        out.resize(n);
        double ph = 0, f = 0, fs = 0;
        int sym = -1;
        for (int i = 0; i < n; i++) {
            const int k = (int)(i / sps);
            if (k != sym) {
                sym = k;
                const uint32_t r = xs(s);
                if (b.kind == DMR) { static const double d[4] = {-1944, -648, 648, 1944}; f = d[r & 3]; }
                else if (b.kind == PAGER) f = (r & 1) ? 4500 : -4500;
                else f = (r & 1) ? 67708 : -67708;
            }
            fs += (f - fs) * (b.kind == GSM ? 0.25 : 0.05);
            ph += 2 * M_PI * fs / kRate;
            out[i] = std::polar(1.f, (float)ph);
        }
    } else {
        out.assign(n, cf(1, 0));
    }
    double p = 0;
    for (const cf& v : out) p += std::norm(v);
    const float g = p > 0 ? (float)std::sqrt(out.size() / p) : 0.f;
    for (cf& v : out) v *= g;
    return out;
}

// A scene: bursts in white noise, rendered block by block (a long scene never sits in memory).
class Scene {
public:
    explicit Scene(double noiseRms = 0.05, uint32_t seed = 7) : sigma_(noiseRms), seed_(seed | 1) {
        // a table of Gaussian values, read at random places: fast enough for an hour of noise
        uint32_t s = 99991;
        gauss_.resize(1 << 20);
        for (size_t i = 0; i < gauss_.size(); i += 2) {
            const double u1 = (xs(s) + 1.0) / 4294967297.0, u2 = (xs(s) + 1.0) / 4294967297.0;
            const double r = std::sqrt(-2 * std::log(u1));
            gauss_[i] = (float)(r * std::cos(2 * M_PI * u2));
            gauss_[i + 1] = (float)(r * std::sin(2 * M_PI * u2));
        }
    }
    void add(const Burst& b) { bursts_.push_back(b); }
    const std::vector<Burst>& bursts() const { return bursts_; }
    double noiseRms() const { return sigma_; }
    // amplitude of a burst at snrDb in 41.667 kHz
    double amplitude(double snrDb) const { return std::sqrt(std::pow(10.0, snrDb / 10) * sigma_ * sigma_ * (125000.0 / 3) / kRate); }
    // samples [from, from + n) of the scene
    void block(long long from, size_t n, std::vector<cf>& out) {
        out.resize(n);
        const float g = (float)(sigma_ / std::sqrt(2.0));
        for (size_t i = 0; i < n; i++) {
            const uint32_t a = xs(seed_), b = xs(seed_);
            out[i] = cf(g * gauss_[a & 0xFFFFF], g * gauss_[b & 0xFFFFF]);
        }
        const long long to = from + (long long)n;
        for (size_t k = 0; k < bursts_.size(); k++) {
            const Burst& b = bursts_[k];
            const long long s0 = std::llround(b.startS * kRate);
            const long long s1 = s0 + std::llround(b.lengthS * kRate);
            if (s1 <= from || s0 >= to) { if (s1 <= from) cache_.erase(k); continue; }
            auto it = cache_.find(k);
            if (it == cache_.end()) it = cache_.emplace(k, render(b)).first;
            const std::vector<cf>& x = it->second;
            const float amp = (float)amplitude(b.snrDb);
            const double w = 2 * M_PI * b.offHz / kRate;
            for (long long t = std::max(s0, from); t < std::min(s1, to); t++) {
                const long long i = t - s0;
                if (i >= (long long)x.size()) break;
                const double ph = w * (double)t;
                out[(size_t)(t - from)] += amp * x[(size_t)i] * cf((float)std::cos(ph), (float)std::sin(ph));
            }
        }
    }

private:
    double sigma_;
    uint32_t seed_;
    std::vector<float> gauss_;
    std::vector<Burst> bursts_;
    std::map<size_t, std::vector<cf>> cache_;
};

// Iridium channel n (1 = 1616.0208 MHz) as offset from the stick centre
inline double channelOff(int n, double centreHz = 1625500000.0) { return 1616000000.0 + (n - 0.5) * (125000.0 / 3) - centreHz; }
}  // namespace irtx
