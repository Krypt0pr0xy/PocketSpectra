// SPDX-License-Identifier: GPL-2.0-or-later
// M17 test transmitter, written from the M17 Protocol Specification 2.1 independently of the
// decoder (app/src/main/cpp/m17.cpp): the CRC as polynomial division over bits, Golay check
// bits by division by g(x) = 0xC75 (the decoder uses the generator matrix), puncturing from the
// linearised P1/P2 lists, the interleaver from its formula, convolutional code from G1/G2.
// The vectors of libm17 in m17_test.cpp check both sides.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace m17tx {

using Bits = std::vector<uint8_t>;

inline Bits bytesToBits(const uint8_t* b, size_t n) {
    Bits r;
    for (size_t i = 0; i < n; i++)
        for (int k = 7; k >= 0; k--) r.push_back((b[i] >> k) & 1);
    return r;
}

// CRC as the remainder of (message with the register start 0xFFFF) by 0x15935
inline uint16_t crc(const uint8_t* d, size_t n) {
    uint32_t reg = 0xFFFF;
    Bits b = bytesToBits(d, n);
    for (uint8_t bit : b) {
        reg = (reg << 1) | 0;
        bool top = (reg >> 16) & 1;
        top ^= bit;
        reg &= 0xFFFF;
        if (top) reg ^= 0x5935;
    }
    return (uint16_t)reg;
}

// callsign -> 48-bit address, as the specification's encoder example; "@ALL" = broadcast,
// "#NAME" = 40^9 + base-40 of NAME (libm17's use of the extended range)
inline void address(const std::string& cs, uint8_t out[6]) {
    uint64_t a = 0;
    if (cs == "@ALL") {
        a = 0xFFFFFFFFFFFFULL;
    } else {
        std::string s = cs;
        uint64_t base = 0;
        if (!s.empty() && s[0] == '#') { s = s.substr(1); base = 262144000000000ULL; }
        for (int i = (int)std::min<size_t>(s.size(), 9) - 1; i >= 0; i--) {
            char c = s[(size_t)i];
            unsigned v = 0;
            if (c >= 'A' && c <= 'Z') v = (unsigned)(c - 'A' + 1);
            else if (c >= 'a' && c <= 'z') v = (unsigned)(c - 'a' + 1);
            else if (c >= '0' && c <= '9') v = (unsigned)(c - '0' + 27);
            else if (c == '-') v = 37;
            else if (c == '/') v = 38;
            else if (c == '.') v = 39;
            a = a * 40 + v;
        }
        a += base;
    }
    for (int i = 5; i >= 0; i--) { out[i] = (uint8_t)(a & 0xFF); a >>= 8; }
}

// Golay (24,12): 11 check bits = remainder of d(x) x^11 by g(x), then an even-parity bit
inline uint32_t golay(uint16_t d) {
    uint32_t r = (uint32_t)(d & 0xFFF) << 11;
    for (int b = 22; b >= 11; b--)
        if ((r >> b) & 1) r ^= 0xC75u << (b - 11);
    uint32_t cw = (uint32_t)(d & 0xFFF) << 12 | (r & 0x7FF) << 1;
    int ones = 0;
    for (uint32_t x = cw; x; x &= x - 1) ones++;
    return cw | (uint32_t)(ones & 1);
}

inline Bits conv(const Bits& in) {  // appends 4 flush bits
    Bits u = in;
    u.insert(u.end(), 4, 0);
    Bits out;
    uint8_t d1 = 0, d2 = 0, d3 = 0, d4 = 0;  // D^1 .. D^4
    for (uint8_t b : u) {
        out.push_back(b ^ d3 ^ d4);            // G1 = 1 + D^3 + D^4
        out.push_back(b ^ d1 ^ d2 ^ d4);       // G2 = 1 + D + D^2 + D^4
        d4 = d3; d3 = d2; d2 = d1; d1 = b;
    }
    return out;
}

inline Bits puncture(const Bits& in, const std::vector<int>& p) {
    Bits out;
    for (size_t i = 0; i < in.size(); i++)
        if (p[i % p.size()]) out.push_back(in[i]);
    return out;
}
inline const std::vector<int>& P1() {
    static const std::vector<int> p = {1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1,
                                       1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1,
                                       0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1};
    return p;
}
inline const std::vector<int>& P2() {
    static const std::vector<int> p = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0};
    return p;
}

inline Bits interleave(const Bits& in) {
    Bits out(368);
    for (int x = 0; x < 368; x++) out[(size_t)((45 * x + 92 * x * x) % 368)] = in[(size_t)x];
    return out;
}

inline void randomize(Bits& b) {
    static const uint8_t r[46] = {0xD6, 0xB5, 0xE2, 0x30, 0x82, 0xFF, 0x84, 0x62, 0xBA, 0x4E, 0x96, 0x90, 0xD8, 0x98, 0xDD, 0x5D,
                                  0x0C, 0xC8, 0x52, 0x43, 0x91, 0x1D, 0xF8, 0x6E, 0x68, 0x2F, 0x35, 0xDA, 0x14, 0xEA, 0xCD, 0x76,
                                  0x19, 0x8D, 0xD5, 0x80, 0xD1, 0x33, 0x87, 0x13, 0x57, 0x18, 0x2D, 0x29, 0x78, 0xC3};
    for (size_t i = 0; i < b.size(); i++) b[i] ^= (r[(i / 8) % 46] >> (7 - i % 8)) & 1;
}

// bits (MSB first per dibit) -> symbols: 01 +3, 00 +1, 10 -1, 11 -3
inline void toSymbols(const Bits& b, std::vector<int>& sym) {
    for (size_t i = 0; i + 1 < b.size(); i += 2) {
        int d = b[i] << 1 | b[i + 1];
        sym.push_back(d == 1 ? 3 : d == 0 ? 1 : d == 2 ? -1 : -3);
    }
}
inline void syncSymbols(uint16_t w, std::vector<int>& sym) {
    uint8_t b[2] = {(uint8_t)(w >> 8), (uint8_t)w};
    toSymbols(bytesToBits(b, 2), sym);
}

// The 30-byte LSF with its CRC
struct Lsf {
    uint8_t b[30] = {};
    Lsf() = default;
    Lsf(const std::string& dst, const std::string& src, uint16_t type, const uint8_t* meta = nullptr) {
        address(dst, b);
        address(src, b + 6);
        b[12] = (uint8_t)(type >> 8);
        b[13] = (uint8_t)type;
        if (meta) memcpy(b + 14, meta, 14);
        seal();
    }
    void seal() {
        uint16_t c = crc(b, 28);
        b[28] = (uint8_t)(c >> 8);
        b[29] = (uint8_t)c;
    }
};

// TYPE of a stream: data type 1 data, 2 voice, 3 voice + data; encryption type, subtype, CAN
inline uint16_t streamType(int dataType, int can, int enc = 0, int sub = 0, bool sig = false) {
    return (uint16_t)(1 | dataType << 1 | enc << 3 | sub << 5 | can << 7 | (sig ? 1 << 11 : 0));
}

inline void lsfFrame(const Lsf& l, std::vector<int>& sym) {
    syncSymbols(0x55F7, sym);
    Bits b = interleave(puncture(conv(bytesToBits(l.b, 30)), P1()));
    randomize(b);
    toSymbols(b, sym);
}

inline void streamFrame(const Lsf& l, int lichCnt, uint16_t fn, const uint8_t payload[16], std::vector<int>& sym) {
    syncSymbols(0xFF5D, sym);
    uint8_t lich[6];
    memcpy(lich, l.b + 5 * lichCnt, 5);
    lich[5] = (uint8_t)(lichCnt << 5);
    Bits lb = bytesToBits(lich, 6), all;
    for (int w = 0; w < 4; w++) {
        uint16_t d = 0;
        for (int k = 0; k < 12; k++) d = (uint16_t)(d << 1 | lb[(size_t)(w * 12 + k)]);
        uint32_t cw = golay(d);
        for (int k = 23; k >= 0; k--) all.push_back((cw >> k) & 1);
    }
    uint8_t c[18];
    c[0] = (uint8_t)(fn >> 8);
    c[1] = (uint8_t)fn;
    memcpy(c + 2, payload, 16);
    Bits p = puncture(conv(bytesToBits(c, 18)), P2());
    all.insert(all.end(), p.begin(), p.end());
    Bits b = interleave(all);
    randomize(b);
    toSymbols(b, sym);
}

inline void preamble(std::vector<int>& sym) { for (int i = 0; i < 192; i++) sym.push_back(i & 1 ? -3 : 3); }
inline void eot(std::vector<int>& sym) { for (int i = 0; i < 24; i++) syncSymbols(0x555D, sym); }

// A whole stream transmission: preamble, LSF, the stream frames (payload per frame), EoT
inline std::vector<int> transmission(const Lsf& l, const std::vector<std::array<uint8_t, 16>>& frames, bool withLsf = true) {
    std::vector<int> s;
    preamble(s);
    if (withLsf) lsfFrame(l, s);
    for (size_t i = 0; i < frames.size(); i++) {
        uint16_t fn = (uint16_t)(i & 0x7FFF);
        if (i + 1 == frames.size()) fn |= 0x8000;
        streamFrame(l, (int)(i % 6), fn, frames[i].data(), s);
    }
    eot(s);
    return s;
}

// Symbols -> frequency deviation (Hz) at 48 kHz: impulses through a root raised cosine of
// roll-off 0.5 over +-8 symbols, +-3 = 2400 Hz
inline std::vector<double> baseband(const std::vector<int>& sym, double clockErr = 0) {
    const double sps = 10 * (1 + clockErr);
    const int span = 8;
    size_t n = (size_t)(sym.size() * sps) + 400;
    std::vector<double> y(n, 0.0);
    auto rrc = [](double t) {
        const double a = 0.5, pi = M_PI;
        if (std::fabs(t) < 1e-9) return 1 - a + 4 * a / pi;
        if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-9) return a / std::sqrt(2.0) * ((1 + 2 / pi) * std::sin(pi / (4 * a)) + (1 - 2 / pi) * std::cos(pi / (4 * a)));
        return (std::sin(pi * t * (1 - a)) + 4 * a * t * std::cos(pi * t * (1 + a))) / (pi * t * (1 - 16 * a * a * t * t));
    };
    // peak of the shaped +3 sequence = 2400 Hz: scale by the sum of the filter at symbol spacing
    double g = 0;
    for (int k = -span; k <= span; k++) g += rrc(k);
    for (size_t s = 0; s < sym.size(); s++) {
        double c = 200 + s * sps;
        for (long i = (long)(c - span * sps); i <= (long)(c + span * sps) + 1; i++) {
            if (i < 0 || i >= (long)n) continue;
            y[(size_t)i] += sym[s] * 800.0 * rrc((i - c) / sps) / g;
        }
    }
    return y;
}

}  // namespace m17tx
