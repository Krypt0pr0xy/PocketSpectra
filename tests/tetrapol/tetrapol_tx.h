// SPDX-License-Identifier: GPL-2.0-or-later
// Tetrapol test base station, written from the TETRAPOL specification independently of the
// decoder (app/src/main/cpp/tetrapol.cpp): PAS 0001-2 V3.0.0 clause 6.1 (voice frames) and 6.2
// (data frames: CRC by polynomial division, the convolutional code from its equations, the UHF
// interleaving table and differential precoding, scrambling sequence, frame synchronisation),
// clause 7 (differential coding, spectral inversion of the downlink, GMSK BT 0.25 at 8 kbit/s);
// PAS 0001-3-3 V2.0.6 (superframe multiplex, multi-block frames with the closing XOR block, HDLC
// frame with FCS, DU header) and PAS 0001-3-2 V2.3.9 4.4.76 (D_SYSTEM_INFO).
// Besides the BCH it sends paging, random access answers and signalling frames - among them
// broadcasts to all terminals that start like the BCH block (D_GROUP_LIST) - and voice frames, so
// that the test can check that none of them is decoded.
#pragma once
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace tptx {

using Bits = std::vector<uint8_t>;

// PAS 0001-2 6.2.4.1 and 6.1.4.1 (UHF versions), read row by row from the tables
static const int kKData[152] = {
    1, 77, 38, 114, 20, 96, 59, 135, 3, 79, 41, 117, 23, 99, 62, 138, 5, 81, 44, 120, 26, 102, 65, 141, 8, 84, 47, 123, 29, 105, 68, 144,
    11, 87, 50, 126, 32, 108, 71, 147, 14, 90, 53, 129, 35, 111, 74, 150, 17, 93, 56, 132, 37, 112, 76, 148, 2, 88, 40, 115, 19, 97, 58, 133,
    4, 75, 43, 118, 22, 100, 61, 136, 7, 85, 46, 121, 25, 103, 64, 139, 10, 82, 49, 124, 28, 106, 67, 142, 13, 91, 52, 127, 31, 109, 73, 145,
    16, 94, 55, 130, 34, 113, 70, 151, 0, 80, 39, 116, 21, 95, 57, 134, 6, 78, 42, 119, 24, 98, 60, 137, 9, 83, 45, 122, 27, 101, 63, 140,
    12, 86, 48, 125, 30, 104, 66, 143, 15, 89, 51, 128, 33, 107, 69, 146, 18, 92, 54, 131, 36, 110, 72, 149};
static const int kKVoice[152] = {
    1, 77, 38, 114, 20, 96, 59, 135, 3, 79, 41, 117, 23, 99, 62, 138, 5, 81, 44, 120, 26, 102, 65, 141, 8, 84, 47, 123, 29, 105, 68, 144,
    11, 87, 50, 126, 32, 108, 71, 147, 14, 90, 53, 129, 35, 111, 74, 150, 17, 93, 56, 132, 37, 113, 73, 4, 0, 76, 40, 119, 19, 95, 58, 137,
    151, 80, 42, 115, 24, 100, 60, 133, 12, 88, 48, 121, 30, 106, 66, 139, 18, 91, 51, 124, 28, 104, 67, 146, 10, 89, 52, 131, 34, 110, 70, 149,
    13, 97, 57, 130, 36, 112, 75, 148, 6, 82, 39, 116, 16, 92, 55, 134, 2, 78, 43, 122, 22, 98, 61, 140, 9, 85, 45, 118, 27, 103, 63, 136,
    15, 83, 46, 125, 25, 101, 64, 143, 7, 86, 49, 128, 31, 107, 69, 142, 21, 94, 54, 127, 33, 109, 72, 145};
// PAS 0001-2 6.1.4.2 / 6.2.4.2, the 47 values as listed
static const int kPreCod[47] = {7, 10, 13, 16, 19, 22, 25, 28, 31, 34, 37, 40, 43, 46, 49, 52, 55, 58, 61, 64, 67, 70, 73, 76,
                                83, 86, 89, 92, 95, 98, 101, 104, 107, 110, 113, 116, 119, 122, 125, 128, 131, 134, 137, 140, 143, 146, 149};

// remainder of bits (first = highest power) * D^deg divided by the polynomial g (bit i = D^i)
inline unsigned polyRem(const Bits& b, unsigned g, int deg) {
    Bits r(b);
    r.insert(r.end(), (size_t)deg, 0);
    for (size_t i = 0; i + (size_t)deg < r.size(); i++)
        if (r[i])
            for (int k = 0; k <= deg; k++) r[i + (size_t)k] ^= (uint8_t)((g >> (deg - k)) & 1);
    unsigned v = 0;
    for (int k = 0; k < deg; k++) v = v << 1 | r[r.size() - (size_t)deg + (size_t)k];
    return v;
}

// e(0..151) -> UHF differential precoding and scrambling -> the 160 bits f of the frame
inline Bits format(const Bits& e, int scr) {
    bool pc[152] = {};
    for (int k : kPreCod) pc[k] = true;
    Bits f = {0, 1, 1, 0, 0, 0, 1, 0};
    Bits ep(152);
    ep[0] = e[0] ^ f[7];
    for (int j = 1; j < 152; j++) ep[(size_t)j] = e[(size_t)j] ^ ep[(size_t)(j - (pc[j] ? 2 : 1))];
    uint8_t s[127];
    for (int k = 0; k < 127; k++) s[k] = k < 7 ? 1 : (uint8_t)(s[k - 1] ^ s[k - 7]);
    for (int k = 0; k < 152; k++) f.push_back(ep[(size_t)k] ^ (scr ? s[(k + scr) % 127] : 0));
    return f;
}

// PAS 0001-2 6.2: b(0..67) = FN0 FN1, 64 data bits, ASB X Y -> frame
inline Bits dataFrame(const Bits& b, int scr) {
    Bits d = {1};
    d.insert(d.end(), b.begin(), b.end());
    unsigned crc = polyRem(d, 0x25, 5);  // 1 + D^2 + D^5
    for (int i = 4; i >= 0; i--) d.push_back((uint8_t)((crc >> i) & 1));
    // first block: b'(j) = d(j), j = 0..25, cyclic; second: b"(j) = d(j + 26), j = 0..47, zero ends
    auto p1 = [&](int j) { return d[(size_t)((j + 26) % 26)]; };
    auto p2 = [&](int j) { return (j < 0 || j > 47) ? (uint8_t)0 : d[(size_t)(j + 26)]; };
    Bits c(152);
    for (int j = 0; j <= 25; j++) {
        c[(size_t)(2 * j)] = p1(j) ^ p1(j - 1) ^ p1(j - 2);
        c[(size_t)(2 * j + 1)] = p1(j) ^ p1(j - 2);
    }
    for (int j = 0; j <= 49; j++) {
        c[(size_t)(2 * j + 52)] = p2(j) ^ p2(j - 1) ^ p2(j - 2);
        c[(size_t)(2 * j + 53)] = p2(j) ^ p2(j - 2);
    }
    Bits e(152);
    for (int j = 0; j < 152; j++) e[(size_t)kKData[j]] = c[(size_t)j];
    return format(e, scr);
}

// PAS 0001-2 6.1: voice frame of random speech bits
inline Bits voiceFrame(std::mt19937& rng, int scr) {
    Bits bp = {0};
    for (int j = 0; j < 22; j++) bp.push_back((uint8_t)(rng() & 1));
    unsigned crc = polyRem(bp, 0xB, 3);  // 1 + D + D^3
    for (int i = 2; i >= 0; i--) bp.push_back((uint8_t)(((crc >> i) & 1) ^ 1));  // inverted
    auto p = [&](int j) { return bp[(size_t)((j + 26) % 26)]; };
    Bits c(152);
    for (int j = 0; j <= 25; j++) {
        c[(size_t)(2 * j)] = p(j) ^ p(j - 1) ^ p(j - 2);
        c[(size_t)(2 * j + 1)] = p(j) ^ p(j - 2);
    }
    for (int j = 52; j < 152; j++) c[(size_t)j] = (uint8_t)(rng() & 1);
    Bits e(152);
    for (int j = 0; j < 152; j++) e[(size_t)kKVoice[j]] = c[(size_t)j];
    return format(e, scr);
}

// CRC of PAS 0001-3-3 7.4.1.1 over the bits sent (octets least significant bit first)
inline void appendFcs(Bits& bits) {
    unsigned r = 0xFFFF;
    for (uint8_t b : bits) {
        unsigned top = ((r >> 15) & 1u) ^ b;
        r = (r << 1) & 0xFFFF;
        if (top) r ^= 0x1021;
    }
    r ^= 0xFFFF;
    for (int i = 15; i >= 0; i--) bits.push_back((uint8_t)((r >> i) & 1));
}

// An HDLC UI frame of `octets` (address .. information), FCS added, as one-, two- or n-block frame:
// returns the b(0..67) of each block (FN, 64 bits, ASB 00)
inline std::vector<Bits> blocks(const std::vector<uint8_t>& octets) {
    Bits bits;
    for (uint8_t o : octets) for (int i = 0; i < 8; i++) bits.push_back((uint8_t)((o >> i) & 1));
    appendFcs(bits);
    while (bits.size() % 64) bits.push_back(0);
    const size_t n = bits.size() / 64;
    std::vector<Bits> data;
    for (size_t i = 0; i < n; i++) data.emplace_back(bits.begin() + (long)(64 * i), bits.begin() + (long)(64 * i + 64));
    std::vector<std::pair<int, int>> fn;  // (FN0, FN1) = (b0, b1)
    if (n >= 3) {                          // PAS 0001-3-3 6.2.3: closing XOR block
        Bits x(64, 0);
        for (auto& d : data) for (size_t k = 0; k < 64; k++) x[k] ^= d[k];
        data.push_back(x);
    }
    const size_t m = data.size();
    std::vector<Bits> out;
    for (size_t i = 0; i < m; i++) {
        int v;  // FN value, b0 = least significant (6.2.1 FN = 0 0 / 0 1 / 1 1 / 1 0 as numbers)
        if (m == 1) v = 0;
        else if (m == 2) v = i == 0 ? 1 : 3;
        else v = (i == 0 || i == m - 1) ? 1 : (i == 1 || i == m - 2) ? 2 : 3;
        Bits b = {(uint8_t)(v & 1), (uint8_t)(v >> 1)};
        b.insert(b.end(), data[i].begin(), data[i].end());
        b.push_back(0); b.push_back(0);
        out.push_back(b);
    }
    return out;
}

struct SysInfo {
    int bchNo = 0, ncs = 0, roam = 0, exp = 0, mux = 0, sim = 0, dc = 0;
    int country = 0x12, network = 3, version = 1, laMode = 2, locId = 21, bn = 7;
    int format = 0, rsw = 5, bs = 33, cellBn = 0x7A3, uScr = 41;
    int txMax = 0, timeout = 0, pwrAdj = 6, rxlev = 3, time = 200, regClass = 2, servClass = 1, cpt = 1234;
    bool bsc = false; int band = 3, channel = 0x2AB;
};

// D_SYSTEM_INFO in its HDLC UI frame (address all STs, UI, DU header, length): 22 octets before the FCS
inline std::vector<uint8_t> sysinfoFrame(const SysInfo& s) {
    std::vector<uint8_t> o = {0x7F, 0xFF, 0x03, 0x00};
    std::vector<uint8_t> t = {0x90};
    if (!s.bsc) {
        t.push_back((uint8_t)(0 << 5 | s.bchNo << 4 | s.ncs << 3 | s.roam << 1 | s.exp));
        t.push_back((uint8_t)(s.mux << 2 | s.sim << 1 | s.dc));
        t.push_back((uint8_t)s.country);
        t.push_back((uint8_t)(s.network << 4 | s.version));
        t.push_back((uint8_t)(s.laMode << 6 | s.locId));
        t.push_back((uint8_t)s.bn);
        const int f1 = s.format == 0 ? s.bs : s.rsw, f2 = s.format == 0 ? s.rsw : s.bs;
        t.push_back((uint8_t)(s.format << 6 | f1));
        t.push_back((uint8_t)(f2 << 4 | (s.cellBn >> 8)));
        t.push_back((uint8_t)(s.cellBn & 0xFF));
        t.push_back((uint8_t)s.uScr);
        t.push_back((uint8_t)(s.txMax << 5 | s.timeout));
        t.push_back((uint8_t)(s.pwrAdj << 4 | s.rxlev));
        t.push_back((uint8_t)s.time);
        t.push_back((uint8_t)(s.regClass << 4 | s.servClass));
        t.push_back((uint8_t)(s.cpt >> 8));
        t.push_back((uint8_t)(s.cpt & 0xFF));
    } else {
        const int f1 = s.format == 0 ? s.bs : s.rsw, f2 = s.format == 0 ? s.rsw : s.bs;
        t.push_back((uint8_t)(4 << 5 | f2));
        t.push_back((uint8_t)(s.format << 6 | f1));
        t.push_back((uint8_t)s.bn);
        t.push_back((uint8_t)s.uScr);
        t.push_back((uint8_t)(s.txMax << 5 | s.timeout));
        t.push_back((uint8_t)(s.pwrAdj << 4 | s.rxlev));
        t.push_back((uint8_t)(s.band << 4 | (s.channel >> 8)));
        t.push_back((uint8_t)(s.channel & 0xFF));
        while (t.size() < 17) t.push_back(0);  // stuffing up to the three blocks
    }
    o.push_back(s.bsc ? 9 : 17);
    o.insert(o.end(), t.begin(), t.end());
    return o;
}

// What the control channel carries at each frame, for the test's bookkeeping
enum Kind { BCH, PCH, RCH, SDCH, VOICE };

// A control channel: `superframes` x 200 frames from frame `first`, SCR `scr`. SDCH carries
// D_GROUP_LIST broadcasts (same header as the BCH block apart from the code, length 17 like it),
// stuffing frames and random single blocks; PCH and RCH random single blocks.
struct ControlChannel {
    SysInfo si;
    int scr = 67;
    std::mt19937 rng{3};
    std::vector<Kind> kinds;  // per frame sent
    Bits bits;
    void frames(int count, int first = 0) {
        std::vector<Bits> pending;  // SDCH multi-block in progress
        for (int i = 0; i < count; i++) {
            const int fn = (first + i) % 200, h = fn % 100;
            Bits f;
            if (h < 4) {
                SysInfo s = si;
                s.bchNo = fn >= 100;
                s.cpt = si.cpt + (first + i) / 200;
                f = dataFrame(blocks(sysinfoFrame(s))[(size_t)h], scr);
                kinds.push_back(BCH);
            } else if (h == 98 || h == 99) {
                f = dataFrame(randomBlock(), scr);
                kinds.push_back(PCH);
            } else if (fn % 25 == 14) {
                f = dataFrame(randomBlock(), scr);
                kinds.push_back(RCH);
            } else {
                if (pending.empty()) {
                    switch (rng() % 3) {
                        case 0: {  // D_GROUP_LIST: CODOP 10010010 and 16 octets of group data
                            std::vector<uint8_t> o = {0x7F, 0xFF, 0x03, 0x00, 17, 0x92};
                            for (int k = 0; k < 16; k++) o.push_back((uint8_t)rng());
                            pending = blocks(o);
                            break;
                        }
                        case 1: {  // stuffing frame: "no ST", UI, five octets (PAS 0001-3-3 7.4.1.9)
                            std::vector<uint8_t> o = {0x70, 0x00, 0x03, 0x12, 0x34, 0x56};
                            pending = blocks(o);
                            pending.resize(1);
                            break;
                        }
                        default: pending.push_back(randomBlock());
                    }
                }
                f = dataFrame(pending.front(), scr);
                pending.erase(pending.begin());
                kinds.push_back(SDCH);
            }
            bits.insert(bits.end(), f.begin(), f.end());
        }
    }
    Bits randomBlock() {
        Bits b = {0, 0};
        for (int k = 0; k < 64; k++) b.push_back((uint8_t)(rng() & 1));
        b.push_back(0); b.push_back(0);
        return b;
    }
};

// A traffic channel in voice: voice frames only (scrambling `scr`)
inline Bits voiceChannel(int count, int scr, std::mt19937& rng) {
    Bits bits;
    for (int i = 0; i < count; i++) {
        Bits f = voiceFrame(rng, scr);
        bits.insert(bits.end(), f.begin(), f.end());
    }
    return bits;
}

// PAS 0001-2 7: bits m -> M(k) = m(k) + m(k-1) -> alpha = -(1 - 2M) (downlink, spectrally inverted;
// `uplink` = not inverted) -> GMSK BT 0.25 -> deviation in Hz at fs. clock: bit rate error.
inline std::vector<double> gmsk(const Bits& m, double fs, bool uplink = false, double clock = 0, double lead = 0.05, double trail = 0.05) {
    const double T = 1.0 / (8000 * (1 + clock)), sps = fs * T;
    const double sigma = std::sqrt(std::log(2.0)) / (2 * M_PI * 0.25);  // in units of T
    const size_t n0 = (size_t)(lead * fs), ns = n0 + (size_t)(m.size() * sps) + (size_t)(trail * fs);
    std::vector<double> dev(ns, 0.0);
    uint8_t prev = 0;
    for (size_t k = 0; k < m.size(); k++) {
        const int M = m[k] ^ prev;
        prev = m[k];
        double a = 1 - 2 * M;
        if (!uplink) a = -a;
        // g(t) = h(t) * rect(t/T): frequency pulse; deviation = a/4 * g(t) with g -> 1/T: +-2 kHz
        const double c = (double)n0 + (double)k * sps;
        for (long i = (long)(c - 4 * sps); i <= (long)(c + 4 * sps); i++) {
            if (i < 0 || i >= (long)ns) continue;
            const double t = ((double)i - c) / sps;  // in T
            const double g = 0.5 * (std::erf((t + 0.5) / (std::sqrt(2.0) * sigma)) - std::erf((t - 0.5) / (std::sqrt(2.0) * sigma)));
            dev[(size_t)i] += a * 2000.0 * g;
        }
    }
    return dev;
}

}  // namespace tptx
