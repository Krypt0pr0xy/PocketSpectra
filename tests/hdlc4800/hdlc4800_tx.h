// SPDX-License-Identifier: GPL-2.0-or-later
// Test transmitter for 4800 bit/s HDLC data on a narrow-band FM channel, written independently of
// the recogniser (app/src/main/cpp/hdlc4800.cpp): frames with the X.25 FCS of the packet test
// transmitter (packet_tx.h, bit by bit after the recommendation), bit stuffing, opening and closing
// flags 0x7E after a preamble of zeros, NRZI (a zero changes the line level), then
//   - phase modulation: each change of the line level turns the carrier phase by `stepDeg` along a
//     raised cosine over one bit, so the deviation is a half-sine pulse of one bit (68.3 degrees:
//     1.43 kHz peak), the carrier is unmodulated between changes; or
//   - frequency modulation: the line level is the deviation (+-`fskDev`), changes along the same
//     raised cosine.
// Bursts of this (a continuous channel is one long burst) are added at their start times with
// their own carrier offset, level, fade and bit clock, into u8 I/Q as the stick delivers it.
#pragma once
#include "packet_tx.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <random>
#include <vector>

namespace htx {

using Bytes = std::vector<uint8_t>;
constexpr double kBitRate = 4800;

// data bits of one frame (FCS appended here, `corrupt`: then made wrong): `zeros` preamble zeros,
// flag, stuffed frame, flag
inline std::vector<int> frameBits(Bytes f, int zeros = 6, bool corrupt = false) {
    ptx::appendFcs(f);
    // three bits wrong in different octets: a decoder at a poor sampling phase that turns one bit
    // by chance cannot make such a frame good again (a single wrong bit it can)
    if (corrupt) { f[1] ^= 0x10; f[f.size() / 2] ^= 0x04; f[f.size() - 3] ^= 0x01; }
    std::vector<int> b(zeros, 0);
    auto flag = [&] { for (int i = 0; i < 8; i++) b.push_back((0x7E >> i) & 1); };
    flag();
    int ones = 0;
    for (uint8_t byte : f)
        for (int i = 0; i < 8; i++) {
            const int bit = (byte >> i) & 1;
            b.push_back(bit);
            ones = bit ? ones + 1 : 0;
            if (ones == 5) { b.push_back(0); ones = 0; }
        }
    flag();
    return b;
}

// a frame of `octets` including the FCS, random contents
inline Bytes randomFrame(int octets, std::mt19937& rng) {
    Bytes f((size_t)std::max(0, octets - 2));
    for (auto& v : f) v = (uint8_t)rng();
    return f;
}

struct Burst {
    double start = 0;          // s
    std::vector<int> bits;     // data bits (before NRZI) from the start; ones are the idle carrier
    double ferr = 0;           // carrier offset of the sender, Hz
    double amp = 0.5;          // carrier amplitude, 1.0 = 100 converter steps
    double fadeDb = 0;         // level change from the start to the end of the burst
    double stepDeg = 68.3;     // phase modulation: phase step per change
    double fskDev = 0;         // > 0: frequency modulation with this deviation instead
    double clockPpm = 0;       // bit clock error
    double phase0 = 0;         // carrier phase at the start
};

// The bursts at `fs` into u8 I/Q with their carriers at `off` + ferr and white noise of `sigma`
// per component (in units of 100 converter steps)
inline std::vector<uint8_t> render(std::vector<Burst> bursts, double seconds, double fs, double off, double sigma, std::mt19937& rng) {
    std::sort(bursts.begin(), bursts.end(), [](const Burst& a, const Burst& b) { return a.start < b.start; });
    struct Live { const Burst* b; std::vector<int8_t> level; size_t i0, i1; double fphase; };
    std::vector<Live> live;
    for (auto& b : bursts) {
        Live l{&b, {}, (size_t)std::llround(b.start * fs), 0, b.phase0};
        int8_t lv = 1;
        for (int bit : b.bits) { if (!bit) lv = (int8_t)-lv; l.level.push_back(lv); }
        l.i1 = l.i0 + (size_t)(b.bits.size() * fs / (kBitRate * (1 + b.clockPpm * 1e-6)));
        live.push_back(std::move(l));
    }
    const size_t ns = (size_t)(seconds * fs);
    std::normal_distribution<double> nd(0, sigma);
    std::vector<uint8_t> cu8(2 * ns);
    size_t first = 0;
    for (size_t i = 0; i < ns; i++) {
        std::complex<double> x(0, 0);
        while (first < live.size() && live[first].i1 <= i) first++;
        for (size_t k = first; k < live.size() && live[k].i0 <= i; k++) {
            Live& l = live[k];
            if (i >= l.i1) continue;
            const Burst& b = *l.b;
            const double tb = (double)(i - l.i0) / fs, pos = tb * kBitRate * (1 + b.clockPpm * 1e-6);
            const size_t bi = std::min((size_t)pos, l.level.size() - 1);
            const double w = (1 - std::cos(M_PI * (pos - (double)bi))) / 2;
            const double cur = l.level[bi], prev = bi ? l.level[bi - 1] : cur;
            const double lv = prev + (cur - prev) * w;
            double ph;
            if (b.fskDev > 0) {
                l.fphase += 2 * M_PI * b.fskDev * lv / fs;
                ph = l.fphase;
            } else {
                ph = b.phase0 + b.stepDeg * M_PI / 180 / 2 * lv;
            }
            const double a = b.amp * std::pow(10.0, b.fadeDb * tb / ((double)(l.i1 - l.i0) / fs) / 20);
            x += std::polar(a, 2 * M_PI * (off + b.ferr) * (double)i / fs + ph);
        }
        cu8[2 * i] = (uint8_t)std::clamp((int)std::lrint(127.4 + 100 * (x.real() + nd(rng))), 0, 255);
        cu8[2 * i + 1] = (uint8_t)std::clamp((int)std::lrint(127.4 + 100 * (x.imag() + nd(rng))), 0, 255);
    }
    return cu8;
}

// noise per component for a carrier of `amp` at `snrDb` in 12.5 kHz (sample rate fs)
inline double sigmaFor(double snrDb, double amp, double fs) {
    return std::sqrt(amp * amp / (2 * 12500.0 / fs * std::pow(10.0, snrDb / 10)));
}

// What was sent: good frames, their lengths and starts (the end of the opening flag), in s
struct Sent {
    int frames = 0;
    std::vector<int> lengths;  // per frame, octets with FCS
    std::vector<double> starts;
    int minOctets() const { return lengths.empty() ? 0 : *std::min_element(lengths.begin(), lengths.end()); }
    int maxOctets() const { return lengths.empty() ? 0 : *std::max_element(lengths.begin(), lengths.end()); }
};

// A continuous downlink: carrier in mark idle, a frame starts every `slotMs` (on the same phase of
// the frame clock); lengths 10 octets (88 %), 17 (7 %), 34 (5 %); a frame that runs into the next
// start leaves that slot out. `corruptEvery`: every n-th frame has a wrong FCS (not counted).
inline Burst downlink(double seconds, Sent& sent, std::mt19937& rng, double slotMs = 60, int corruptEvery = 0, double start = 0.05) {
    Burst b;
    b.start = start;
    const size_t slotBits = (size_t)std::lround(slotMs * kBitRate / 1000);
    const size_t total = (size_t)((seconds - start - 0.05) * kBitRate);
    b.bits.assign(total, 1);
    size_t at = slotBits / 2;  // half a slot of idle carrier first
    int k = 0;
    for (size_t slot = at; slot + slotBits <= total; slot += slotBits) {
        if (slot < at) continue;  // the slot is taken by the frame before
        const int r = (int)(rng() % 100), len = r < 88 ? 10 : r < 95 ? 17 : 34;
        const bool bad = corruptEvery > 0 && ++k % corruptEvery == 0;
        auto bits = frameBits(randomFrame(len, rng), 6, bad);
        if (slot + bits.size() + 8 > total) break;
        std::copy(bits.begin(), bits.end(), b.bits.begin() + (long)slot);
        at = slot + bits.size();
        if (!bad) {
            sent.frames++;
            sent.lengths.push_back(len);
            sent.starts.push_back(start + (double)(slot + 14) / kBitRate);
        }
    }
    return b;
}

// Frames back to back, each closing flag also the next opening flag: the highest frame rate
// (4 octets with the FCS: about 40 bits a frame, some 120 frames a second)
inline Burst backToBack(double start, int frames, int octets, std::mt19937& rng) {
    Burst b;
    b.start = start;
    b.bits.assign(32, 1);
    auto f = frameBits(randomFrame(octets, rng));
    b.bits.insert(b.bits.end(), f.begin(), f.end());     // preamble, flag, frame, flag
    for (int k = 1; k < frames; k++) {
        f = frameBits(randomFrame(octets, rng), 0);
        b.bits.insert(b.bits.end(), f.begin() + 8, f.end());  // without its opening flag
    }
    b.bits.insert(b.bits.end(), 32, 1);
    return b;
}

// One uplink burst at `start`: key-up of `keyMs` carrier, preamble, flag, frame, flag, a little idle
inline Burst uplinkBurst(double start, int octets, std::mt19937& rng, double keyMs = 15) {
    Burst b;
    b.start = start;
    b.bits.assign((size_t)(keyMs * kBitRate / 1000), 1);
    auto f = frameBits(randomFrame(octets, rng));
    b.bits.insert(b.bits.end(), f.begin(), f.end());
    b.bits.insert(b.bits.end(), 16, 1);
    return b;
}

}  // namespace htx
