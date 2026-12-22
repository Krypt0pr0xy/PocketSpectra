// SPDX-License-Identifier: GPL-2.0-or-later
// Wireless M-Bus test transmitter, written from EN 13757-4 independently of the recogniser
// (app/src/main/cpp/wmbus.cpp): telegrams of frame format A (block 1: L, C, M, A, CRC; data blocks
// of 16 octets with their CRC) and B (one CRC over blocks 1 and 2), the CRC bit by bit by
// polynomial division, mode T1 (preamble, sync word, 3-of-6 code, 100 kchip/s) and mode C1
// (preamble, sync words 0x543D 0x54CD / 0x543D, NRZ 100 kbit/s), 2-FSK on a carrier as complex
// samples at the stick rate. The meter addresses are made up by the random generator.
#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <random>
#include <vector>

namespace wtx {

using Bytes = std::vector<uint8_t>;
using Chips = std::vector<int>;
using cf = std::complex<float>;

// remainder of the message times x^16 divided by x^16+x^13+x^12+x^11+x^10+x^8+x^6+x^5+x^2+1, inverted
inline uint16_t crc(const uint8_t* b, size_t n) {
    std::vector<int> bits;
    for (size_t i = 0; i < n; i++)
        for (int k = 7; k >= 0; k--) bits.push_back((b[i] >> k) & 1);
    bits.resize(bits.size() + 16, 0);
    const int poly[17] = {1, 0, 0, 1, 1, 1, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1};  // x^16 ... x^0
    for (size_t i = 0; i + 16 < bits.size(); i++)
        if (bits[i])
            for (int k = 0; k <= 16; k++) bits[i + (size_t)k] ^= poly[k];
    uint16_t r = 0;
    for (size_t i = bits.size() - 16; i < bits.size(); i++) r = (uint16_t)((r << 1) | bits[i]);
    return (uint16_t)~r;
}

inline void appendCrc(Bytes& out, const Bytes& part) {
    const uint16_t c = crc(part.data(), part.size());
    out.insert(out.end(), part.begin(), part.end());
    out.push_back((uint8_t)(c >> 8));
    out.push_back((uint8_t)(c & 0xFF));
}

// A meter's header: C field, manufacturer, identification number (BCD), version, device type
struct Meter {
    uint8_t c = 0x44;
    uint8_t m[2] = {0x2D, 0x2C};
    uint8_t id[4] = {0x78, 0x56, 0x34, 0x12};
    uint8_t version = 1, type = 7;
};

inline Meter randomMeter(std::mt19937& rng) {
    Meter m;
    for (auto& v : m.m) v = (uint8_t)rng();
    for (auto& v : m.id) v = (uint8_t)(((rng() % 10) << 4) | (rng() % 10));
    m.version = (uint8_t)rng();
    m.type = (uint8_t)(rng() % 0x40);
    return m;
}

// Frame format A: block 1 (L C M A) with its CRC, then the data (CI field first) in blocks of 16
// octets, each with its CRC. L counts the octets after it without the CRCs.
inline Bytes formatA(const Meter& m, const Bytes& data) {
    Bytes b1 = {(uint8_t)(9 + data.size()), m.c, m.m[0], m.m[1], m.id[0], m.id[1], m.id[2], m.id[3], m.version, m.type};
    Bytes out;
    appendCrc(out, b1);
    for (size_t i = 0; i < data.size(); i += 16) appendCrc(out, Bytes(data.begin() + (long)i, data.begin() + (long)std::min(data.size(), i + 16)));
    return out;
}

// Frame format B: blocks 1 and 2 (at most 126 octets with L) with one CRC; a longer telegram has
// a block 3 with the rest and its own CRC. L counts every octet after it, the CRCs included.
inline Bytes formatB(const Meter& m, const Bytes& data) {
    Bytes b = {0, m.c, m.m[0], m.m[1], m.id[0], m.id[1], m.id[2], m.id[3], m.version, m.type};
    b.insert(b.end(), data.begin(), data.end());
    Bytes out;
    if (b.size() + 2 <= 128) {
        b[0] = (uint8_t)(b.size() + 1);
        appendCrc(out, b);
    } else {
        b[0] = (uint8_t)(b.size() + 3);
        appendCrc(out, Bytes(b.begin(), b.begin() + 126));
        appendCrc(out, Bytes(b.begin() + 126, b.end()));
    }
    return out;
}

inline Bytes randomData(std::mt19937& rng, size_t n) {
    Bytes d(n);
    for (auto& v : d) v = (uint8_t)rng();
    if (n) d[0] = 0x7A;  // CI: short header
    return d;
}

inline void put(Chips& c, uint32_t v, int n) { for (int i = n - 1; i >= 0; i--) c.push_back((int)((v >> i) & 1)); }

// mode T1: preamble 19 x 01, sync 0000111101, every octet as two 3-of-6 words (high nibble first), postamble
inline Chips modeT(const Bytes& t, int preamblePairs = 19) {
    static const uint8_t code[16] = {22, 13, 14, 11, 28, 25, 26, 19, 44, 37, 38, 35, 52, 49, 50, 41};
    Chips c;
    for (int i = 0; i < preamblePairs; i++) put(c, 1, 2);
    put(c, 0x03D, 10);
    for (uint8_t o : t) { put(c, code[o >> 4], 6); put(c, code[o & 15], 6); }
    put(c, 0x5, 4);
    return c;
}

// mode C1: preamble 16 x 01, sync 0x543D and 0x54CD (format A) or 0x543D (format B), NRZ octets MSB first
inline Chips modeC(const Bytes& t, bool formatB, int preamblePairs = 16) {
    Chips c;
    for (int i = 0; i < preamblePairs; i++) put(c, 1, 2);
    put(c, 0x543D, 16);
    put(c, formatB ? 0x543D : 0x54CD, 16);
    for (uint8_t o : t) put(c, o, 8);
    put(c, 0x5, 4);
    return c;
}

struct Air {
    double fs = 1200000;      // sample rate
    double offset = 250000;   // the channel's place in the band
    double ferr = 0;          // the meter's frequency error
    double dev = 50000;       // shift, Hz (chip 1 = higher frequency; negative: the other way)
    double chipRate = 100000;
    double amp = 0.3;         // carrier amplitude
    double noise = 0.01;      // noise per component
};

// SNR in 200 kHz for a setting (noise power 2 noise^2 spread over fs)
inline double snrDb(const Air& a) { return 10 * std::log10(a.amp * a.amp / (2 * a.noise * a.noise * 200000 / a.fs)); }
inline void setSnr(Air& a, double db) { a.noise = a.amp / std::sqrt(2 * 200000 / a.fs * std::pow(10, db / 10)); }

// [gap] s of noise, then the chips as 2-FSK (shift smoothed over a quarter chip)
inline void transmit(std::vector<cf>& out, const Chips& chips, const Air& a, double gap, std::mt19937& rng) {
    std::normal_distribution<double> nd(0, 1);
    const size_t g = (size_t)(gap * a.fs);
    for (size_t i = 0; i < g; i++) out.push_back(cf((float)(a.noise * nd(rng)), (float)(a.noise * nd(rng))));
    const double spc = a.fs / a.chipRate;
    const size_t n = (size_t)(chips.size() * spc);
    const int sm = std::max(1, (int)(spc / 4));
    std::vector<double> f(n);
    for (size_t i = 0; i < n; i++) f[i] = chips[std::min(chips.size() - 1, (size_t)(i / spc))] ? 1.0 : -1.0;
    std::vector<double> s(n);
    for (size_t i = 0; i < n; i++) {
        double sum = 0;
        for (int k = 0; k < sm; k++) sum += f[i >= (size_t)k ? i - (size_t)k : 0];
        s[i] = sum / sm;
    }
    static double ph = 0;
    for (size_t i = 0; i < n; i++) {
        ph += 2 * M_PI * (a.offset + a.ferr + a.dev * s[i]) / a.fs;
        if (ph > M_PI) ph -= 2 * M_PI;
        if (ph < -M_PI) ph += 2 * M_PI;
        out.push_back(cf((float)(a.amp * std::cos(ph) + a.noise * nd(rng)), (float)(a.amp * std::sin(ph) + a.noise * nd(rng))));
    }
}

inline void noise(std::vector<cf>& out, const Air& a, double seconds, std::mt19937& rng) {
    std::normal_distribution<double> nd(0, 1);
    const size_t g = (size_t)(seconds * a.fs);
    for (size_t i = 0; i < g; i++) out.push_back(cf((float)(a.noise * nd(rng)), (float)(a.noise * nd(rng))));
}

}  // namespace wtx
