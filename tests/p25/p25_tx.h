// SPDX-License-Identifier: GPL-2.0-or-later
// P25 phase 1 test transmitter, written independently of the decoder (app/src/main/cpp/p25.cpp):
//   - NID from the generator matrix of TIA-102.BAAA as published in SDRTrunk's BCH test (16 rows of
//     48 parity bits, octal), the decoder uses the generator polynomial,
//   - trellis from the encoder table in constellation points (state x input) and the table of
//     constellation point -> dibit pair, the decoder uses the combined 4-bit form,
//   - interleaving by the sent position of every pair, CRC-CCITT by polynomial division,
//   - status symbol after every 35 dibits (outbound busy/idle, or inbound "unknown"),
//   - C4FM: +-600/+-1800 Hz through a raised cosine filter (roll-off 0.2) at 4800 symbols/s.
// It sends control channels (TSDUs with the site broadcasts and with grants, registrations,
// affiliations, vendor and protected blocks that the decoder must drop) and voice/data carriers
// (HDU, LDU1/2, TDU, TDULC, PDU with random bodies).
#pragma once
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace p25tx {

using Dibits = std::vector<uint8_t>;

static const uint64_t kNidMatrix[16] = {
    06331141367235452ULL, 05265521614723276ULL, 04603711461164164ULL, 02301744630472072ULL, 07271623073000466ULL, 05605650752635660ULL,
    02702724365316730ULL, 01341352172547354ULL, 00560565075263566ULL, 06141333751704220ULL, 03060555764742110ULL, 01430266772361044ULL,
    00614133375170422ULL, 06037114611641642ULL, 05326507063515373ULL, 04662302756473127ULL};

// 64 NID bits, first sent in bit 63
inline uint64_t nid(int nac, int duid) {
    const int info = (nac & 0xFFF) << 4 | (duid & 15);
    uint64_t p = 0;
    for (int i = 0; i < 16; i++)
        if ((info >> (15 - i)) & 1) p ^= kNidMatrix[i];
    return (uint64_t)info << 48 | p;
}

// encoder state table (constellation points) and point -> 4 bits (two dibits)
static const int kPoint[4][4] = {{0, 15, 12, 3}, {4, 11, 8, 7}, {13, 2, 1, 14}, {9, 6, 5, 10}};
static const int kPointBits[16] = {2, 10, 7, 15, 14, 6, 11, 3, 13, 5, 8, 0, 1, 9, 4, 12};

// 12 octets (CRC included) -> 98 dibits as sent
inline Dibits tsbkDibits(const uint8_t* b) {
    std::vector<int> in;
    for (int i = 0; i < 12; i++)
        for (int k = 3; k >= 0; k--) in.push_back((b[i] >> (2 * k)) & 3);
    in.push_back(0);  // flush
    std::vector<int> pairs;
    int state = 0;
    for (int u : in) {
        pairs.push_back(kPointBits[kPoint[state][u]]);
        state = u;
    }
    // coded pair c goes to row c / 4 of column c % 4; columns of 13, 12, 12, 12 pairs sent one after another
    Dibits out(98);
    for (int c = 0; c < 49; c++) {
        int col = c % 4, row = c / 4, pos = row;
        for (int k = 0; k < col; k++) pos += k == 0 ? 13 : 12;
        out[(size_t)(2 * pos)] = (uint8_t)(pairs[(size_t)c] >> 2);
        out[(size_t)(2 * pos + 1)] = (uint8_t)(pairs[(size_t)c] & 3);
    }
    return out;
}

// CRC-CCITT of the first 80 bits by polynomial division, inverted, into octets 10 and 11
inline void sealTsbk(uint8_t* b) {
    std::vector<int> m;
    for (int i = 0; i < 80; i++) m.push_back((b[i / 8] >> (7 - i % 8)) & 1);
    m.insert(m.end(), 16, 0);
    const int g[17] = {1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (int i = 0; i < 80; i++)
        if (m[(size_t)i])
            for (int k = 0; k < 17; k++) m[(size_t)(i + k)] ^= g[k];
    unsigned r = 0;
    for (int i = 80; i < 96; i++) r = r << 1 | (unsigned)m[(size_t)i];
    r ^= 0xFFFF;
    b[10] = (uint8_t)(r >> 8);
    b[11] = (uint8_t)r;
}

struct Writer {  // fills bits from the first sent bit (bit 0 = MSB of octet 0)
    uint8_t b[12] = {};
    void put(int from, int n, long long v) {
        for (int i = 0; i < n; i++)
            if ((v >> (n - 1 - i)) & 1) b[(from + i) / 8] = (uint8_t)(b[(from + i) / 8] | 0x80 >> ((from + i) % 8));
    }
};

struct SiteCfg {
    int nac = 0x293, wacn = 0xBEE07, sysid = 0x3A1, lra = 0x12, rfss = 4, site = 17, ccChannel = 0x1123, ssc = 0x70;
    // identifier updates: (iden, kind 0x3D/0x34/0x33, base Hz, spacing Hz, offset Hz, bandwidth or type code)
    struct Id { int iden, kind; long long base; int spacing; long long offset; int code; };
    std::vector<Id> ids = {{1, 0x3D, 851006250, 6250, -45000000, 100}, {2, 0x34, 380000000, 12500, 10000000, 5}, {3, 0x33, 406000000, 6250, 9000000, 3}};
    struct Adj { int sysid, rfss, site, channel, flags; };
    std::vector<Adj> adj = {{0x3A1, 4, 21, 0x2155, 0x3}, {0x3A1, 5, 2, 0x1040, 0xB}};
    int svcAvail = 0x0C6C00, svcSupp = 0x0C7C00, prio = 1;
};

// the broadcasts of a site, as TSBK octets (LB set by the caller)
inline std::vector<std::vector<uint8_t>> broadcasts(const SiteCfg& s) {
    std::vector<std::vector<uint8_t>> out;
    auto add = [&](Writer& w) { out.emplace_back(w.b, w.b + 12); };
    { Writer w; w.put(2, 6, 0x3B); w.put(16, 8, s.lra); w.put(24, 20, s.wacn); w.put(44, 12, s.sysid); w.put(56, 16, s.ccChannel); w.put(72, 8, s.ssc); add(w); }
    { Writer w; w.put(2, 6, 0x3A); w.put(16, 8, s.lra); w.put(27, 1, 1); w.put(28, 12, s.sysid); w.put(40, 8, s.rfss); w.put(48, 8, s.site); w.put(56, 16, s.ccChannel); w.put(72, 8, s.ssc); add(w); }
    for (auto& i : s.ids) {
        Writer w;
        w.put(2, 6, i.kind); w.put(16, 4, i.iden);
        if (i.kind == 0x3D) {
            w.put(20, 9, i.code); w.put(29, 1, i.offset >= 0); w.put(30, 8, std::llabs(i.offset) / 250000);
        } else {
            w.put(20, 4, i.code); w.put(24, 1, i.offset >= 0); w.put(25, 13, std::llabs(i.offset) / i.spacing);
        }
        w.put(38, 10, i.spacing / 125); w.put(48, 32, i.base / 5);
        add(w);
    }
    for (auto& a : s.adj) { Writer w; w.put(2, 6, 0x3C); w.put(16, 8, s.lra); w.put(24, 4, a.flags); w.put(28, 12, a.sysid); w.put(40, 8, a.rfss); w.put(48, 8, a.site); w.put(56, 16, a.channel); w.put(72, 8, s.ssc); add(w); }
    { Writer w; w.put(2, 6, 0x38); w.put(24, 24, s.svcAvail); w.put(48, 24, s.svcSupp); w.put(72, 8, s.prio); add(w); }
    return out;
}

// TSBKs the decoder must never parse: group voice grant, grant update, unit-to-unit grant,
// affiliation response, registration response and command, deregistration acknowledge, a vendor
// (MFID 0x90) block and a protected network status broadcast. Their unit and group fields carry
// the marker 0xABCDEF / 0x4242.
enum Excluded { GrantGroup, GrantUpdate, GrantUnit, Affiliation, Registration, RegCommand, Dereg, Vendor, Protected, ExcludedCount };
inline std::vector<uint8_t> excluded(int kind) {
    Writer w;
    static const int op[ExcludedCount] = {0x00, 0x02, 0x04, 0x28, 0x2C, 0x2D, 0x2F, 0x00, 0x3B};
    w.put(2, 6, op[kind]);
    if (kind == Vendor) w.put(8, 8, 0x90);
    if (kind == Protected) w.put(1, 1, 1);
    w.put(16, 8, 0x11); w.put(24, 16, 0x4242); w.put(56, 24, 0xABCDEF);
    return std::vector<uint8_t>(w.b, w.b + 12);
}

struct Carrier {
    Dibits d;  // in the order sent, status symbols included
    int frameDibit = 0;
    std::mt19937 rng{9};
    // status symbols: -1 as a base station sends them on its outbound channel (01 inbound channel
    // busy, 11 idle, at random); a subscriber unit sends 10 ("unknown") inbound to a repeater
    int status = -1;
    uint8_t statusDibit() { return status >= 0 ? (uint8_t)status : rng() & 1 ? 1 : 3; }
    void push(uint8_t v) {
        if (frameDibit % 36 == 35) { d.push_back(statusDibit()); frameDibit++; }  // status symbol
        d.push_back(v & 3);
        frameDibit++;
    }
    void start(int nac, int duid) {
        frameDibit = 0;
        const uint64_t sync = 0x5575F5FF77FFULL;
        for (int i = 23; i >= 0; i--) push((uint8_t)((sync >> (2 * i)) & 3));
        const uint64_t n = nid(nac, duid);
        for (int i = 31; i >= 0; i--) push((uint8_t)((n >> (2 * i)) & 3));
    }
    // TSDU with up to three TSBKs (octets 0..9 given, CRC added, LB set on the last)
    void tsdu(int nac, std::vector<std::vector<uint8_t>> blocks) {
        start(nac, 7);
        for (size_t i = 0; i < blocks.size(); i++) {
            auto b = blocks[i];
            b[0] = (uint8_t)((b[0] & 0x7F) | (i + 1 == blocks.size() ? 0x80 : 0));
            sealTsbk(b.data());
            for (uint8_t v : tsbkDibits(b.data())) push(v);
        }
        pad();
    }
    // null dibits up to and including the next status symbol
    void pad() {
        while (frameDibit % 36 != 35) push(0);
        d.push_back(statusDibit());
        frameDibit++;
    }
    // any other data unit: sync, NID and `bits` random bits
    void other(int nac, int duid, int bits) {
        start(nac, duid);
        for (int i = 0; i < bits / 2; i++) push((uint8_t)(rng() & 3));
        pad();
    }
};

// dibits -> C4FM deviation in Hz at fs: 01 +1800, 00 +600, 10 -600, 11 -1800 through a raised
// cosine of roll-off 0.2; `clock` = symbol rate error; `lead`/`trail` seconds of carrier
inline std::vector<double> c4fm(const Dibits& d, double fs, double clock = 0, double lead = 0.05, double trail = 0.05) {
    const double sps = fs / (4800 * (1 + clock));
    const size_t n0 = (size_t)(lead * fs), ns = n0 + (size_t)(d.size() * sps) + (size_t)(trail * fs);
    std::vector<double> dev(ns, 0.0);
    static const double lv[4] = {600, 1800, -600, -1800};
    for (size_t s = 0; s < d.size(); s++) {
        const double c = (double)n0 + ((double)s + 0.5) * sps;
        for (long i = (long)(c - 8 * sps); i <= (long)(c + 8 * sps); i++) {
            if (i < 0 || i >= (long)ns) continue;
            const double t = ((double)i - c) / sps, a = 0.2;
            const double sinc = std::fabs(t) < 1e-9 ? 1 : std::sin(M_PI * t) / (M_PI * t);
            const double den = 1 - 4 * a * a * t * t;
            dev[(size_t)i] += lv[d[s]] * (std::fabs(den) < 1e-6 ? M_PI / 4 * sinc : sinc * std::cos(M_PI * a * t) / den);
        }
    }
    return dev;
}

}  // namespace p25tx
