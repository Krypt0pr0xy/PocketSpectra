// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Test transmitter for LoRa (explicit header), written on its own from the format as gr-lora_sdr
// describes it and with bit matrices instead of the receiver's index arithmetic: whitening, CRC,
// Hamming code, diagonal interleaver, Gray map, chirps with a continuous phase at any sample rate.
// Carrier and symbol clock follow one crystal (ppm), as in a real transmitter.
#include <cmath>
#include <complex>
#include <cstdint>
#include <random>
#include <vector>

namespace ltx {
using cf = std::complex<float>;
using Bytes = std::vector<uint8_t>;

struct Tx {
    double hz = 869525000, centre = 869200000, fs = 2e6;
    int bw = 250000, sf = 11, cr = 1, preamble = 16, sync = 0x2B;
    bool signedSync = true;  // nibbles from 8 on below the carrier, as measured on a Meshtastic device; false: 8 bins per step upwards
    bool crc = true, breakCrc = false, breakHeader = false;
    double ppm = 0;       // of the transmitter's crystal against the receiver's
    double amp = 0.1;
    double phase = 0;
};

inline std::vector<int> nibbles(const Tx& t, const Bytes& d) {
    std::vector<int> n;
    const int l = (int)d.size(), a = l >> 4, b = l & 15, c = t.cr << 1 | (t.crc ? 1 : 0);
    auto x = [](int v, int i) { return (v >> i) & 1; };
    int k = 0;  // checksum over the 12 header bits, highest first
    k = k << 1 | (x(a, 3) ^ x(a, 2) ^ x(a, 1) ^ x(a, 0));
    k = k << 1 | (x(a, 3) ^ x(b, 3) ^ x(b, 2) ^ x(b, 1) ^ x(c, 0));
    k = k << 1 | (x(a, 2) ^ x(b, 3) ^ x(b, 0) ^ x(c, 3) ^ x(c, 1));
    k = k << 1 | (x(a, 1) ^ x(b, 2) ^ x(b, 0) ^ x(c, 2) ^ x(c, 1) ^ x(c, 0));
    k = k << 1 | (x(a, 0) ^ x(b, 1) ^ x(c, 3) ^ x(c, 2) ^ x(c, 1) ^ x(c, 0));
    if (t.breakHeader) k ^= 5;
    n.insert(n.end(), {a, b, c, k >> 4, k & 15});
    unsigned lfsr = 0xFF;
    for (uint8_t v : d) {
        const uint8_t w = (uint8_t)(v ^ lfsr);
        lfsr = (lfsr << 1 | (((lfsr >> 7) ^ (lfsr >> 5) ^ (lfsr >> 4) ^ (lfsr >> 3)) & 1)) & 0xFF;
        n.push_back(w & 15);
        n.push_back(w >> 4);
    }
    if (t.crc) {
        unsigned r = 0;
        for (int i = 0; i + 2 < l; i++) for (int j = 7; j >= 0; j--) {
            const unsigned top = ((r >> 15) ^ (d[i] >> j)) & 1;
            r = (r << 1 & 0xFFFF) ^ (top ? 0x1021 : 0);
        }
        r ^= d[l - 1];
        if (l > 1) r ^= d[l - 2] << 8;
        if (t.breakCrc) r ^= 0x0100;
        for (int i = 0; i < 4; i++) n.push_back(r >> (4 * i) & 15);
    }
    return n;
}

inline std::vector<int> symbols(const Tx& t, const Bytes& d) {
    std::vector<int> n = nibbles(t, d), out;
    const bool ldro = std::ldexp(1.0, t.sf) / t.bw >= 0.016;
    size_t p = 0;
    bool first = true;
    while (first || p < n.size()) {
        const int cw = first ? 8 : 4 + t.cr;
        const bool red = first || ldro;
        const int rows = red ? t.sf - 2 : t.sf;
        std::vector<std::vector<int>> m;
        for (int r = 0; r < rows; r++, p++) {
            const int v = p < n.size() ? n[p] : 0;
            const int a = v & 1, b = v >> 1 & 1, c = v >> 2 & 1, e = v >> 3 & 1;
            if (cw == 5) m.push_back({a, b, c, e, a ^ b ^ c ^ e});
            else m.push_back({a, b, c, e, a ^ b ^ c, b ^ c ^ e, a ^ b ^ e, a ^ c ^ e});
        }
        for (int i = 0; i < cw; i++) {
            int s = 0, par = 0;
            for (int j = 0; j < rows; j++) {
                const int bit = m[((i - j - 1) % rows + rows) % rows][i];
                s = s << 1 | bit;
                par ^= bit;
            }
            if (red) s = (s << 1 | par) << 1;
            int g = 0;                                      // Gray to binary, then + 1
            for (int x = s; x; x >>= 1) g ^= x;
            out.push_back((g + 1) & ((1 << t.sf) - 1));
        }
        first = false;
    }
    return out;
}

// adds the packet to [x] from the time [at] (s) on; returns its length in s
inline double transmit(std::vector<cf>& x, double at, const Tx& t, const Bytes& d) {
    struct Chirp { double f0; int dir; double part; };      // start in bins of 0..N, direction, length
    const int N = 1 << t.sf;
    std::vector<Chirp> c;
    for (int i = 0; i < t.preamble; i++) c.push_back({0, 1, 1});
    for (int v : {t.sync >> 4, t.sync & 15}) c.push_back({(double)(v > 7 && t.signedSync ? N - 8 * (16 - v) : 8 * v), 1, 1});
    for (int i = 0; i < 3; i++) c.push_back({(double)N, -1, i < 2 ? 1 : 0.25});
    for (int s : symbols(t, d)) c.push_back({(double)s, 1, 1});
    const double clk = 1 + t.ppm * 1e-6;
    const double T = N / (t.bw * clk);
    double total = 0;
    for (const Chirp& k : c) total += k.part * T;
    const double off = t.hz * clk - t.centre;
    size_t i = (size_t)std::ceil(at * t.fs);
    double tt = i / t.fs - at;
    size_t k = 0;
    double begin = 0, ph = t.phase;
    if (x.size() < (size_t)((at + total) * t.fs) + 2) x.resize((size_t)((at + total) * t.fs) + 2);
    while (k < c.size()) {
        if (tt >= begin + c[k].part * T) { begin += c[k].part * T; k++; continue; }
        double f = c[k].f0 + c[k].dir * (tt - begin) / T * N;  // bins
        if (f >= N) f -= N;
        if (f < 0) f += N;
        const double hz = off + (f / N - 0.5) * t.bw * clk;
        ph += 2 * M_PI * hz / t.fs;
        if (ph > 1e4) ph = std::fmod(ph, 2 * M_PI);
        x[i] += std::polar((float)t.amp, (float)ph);
        i++;
        tt = i / t.fs - at;
    }
    return total;
}

// noise with [snr] dB for a signal of amplitude [amp] in [bw]
inline double sigmaFor(double amp, double snr, double bw, double fs = 2e6) { return amp * std::sqrt(fs / bw / std::pow(10, snr / 10) / 2); }
inline void addNoise(std::vector<cf>& x, double sigma, std::mt19937& rng) {
    std::normal_distribution<float> g(0, (float)sigma);
    for (cf& v : x) v += cf(g(rng), g(rng));
}
}  // namespace ltx
