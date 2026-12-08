// Test transmitter for Graw DFM frames, shared by the host tests: configuration and GPS packets,
// Hamming (8,4), interleaving, Manchester symbols.
#pragma once
#include "dfm.h"
#include "sonde_tx.h"

namespace dfm_tx {
struct Sonde {
    int channels = 11;         // configuration channels 0..channels-1, the last one = serial
    int kind = 9;              // 9 = DFM-09 (xC + halves), 6 = DFM-06 (six digits)
    uint32_t serial = 514835;  // example of the reference notes: AC00070 + ACDB131
    int mode = 2;              // 2 = classic packets, 3 = packed (newer firmware)
    int no8 = 0;               // every no8-th second is sent without packet 8, as real sondes do (0 = never)
    int sats8 = 11;            // satellites in packet 8 (a DFM-06 sends 0 there)
};

static void nibbles(uint8_t* n, int count, uint64_t v) { for (int i = 0; i < count; i++) n[i] = (v >> (4 * (count - 1 - i))) & 15; }

// one block: code words interleaved bit by bit
static void block(std::vector<uint8_t>& bits, const uint8_t* nib, int words) {
    for (int j = 0; j < 8; j++)
        for (int i = 0; i < words; i++) bits.push_back((DfmDecoder::codeword(nib[i]) >> (7 - j)) & 1);
}

static double latOf(int sec) { return 48.1 + 1e-4 * sec; }
static double altRate = 5.25;  // m/s, a test may let the sonde fall
static double altOf(int sec) { return 12000 + altRate * sec; }

// data packet number id of the given second
static void packet(uint8_t* nib, const Sonde& s, int id, int sec) {
    uint32_t a = 0;
    uint16_t b = 0;
    const int32_t lat = (int32_t)lrint(latOf(sec) * 1e7), lon = (int32_t)lrint(-11.5 * 1e7), alt = (int32_t)lrint(altOf(sec) * 100);
    const uint16_t speed = 1234, course = 21000, climb = (uint16_t)(int16_t)-345;  // 12.34 m/s, 210 deg, -3.45 m/s
    if (id == 0) { a = (uint32_t)(s.mode << 8 | (sec & 255)); if (s.mode >= 3) b = speed; }
    if (id == 8) { a = 2026u << 20 | 11u << 16 | 30u << 11 | 12u << 6 | 34u; b = (uint16_t)(s.sats8 << 8); }
    if (s.mode < 3) {
        if (id == 1) { a = 0x00F0F0F1; b = (uint16_t)(1000 * (sec % 60)); }
        if (id == 2) { a = (uint32_t)lat; b = speed; }
        if (id == 3) { a = (uint32_t)lon; b = course; }
        if (id == 4) { a = (uint32_t)alt; b = climb; }
        if (id == 5) a = 4700u << 16;
    } else {
        if (id == 1) { a = (uint32_t)lat; b = course; }
        if (id == 2) { a = (uint32_t)lon; b = climb; }
        if (id == 3) a = (uint32_t)alt;
    }
    nibbles(nib, 12, (uint64_t)a << 16 | b);
    nib[12] = (uint8_t)id;
}

// configuration channel of frame number f
static void config(uint8_t* nib, const Sonde& s, int f) {
    const int ch = f % s.channels, round = f / s.channels;
    uint32_t v = 0x0A1230 + 0x1110 * ch;  // some measurement
    if (ch == 3) v = 0x2C3500;            // reference resistors
    if (ch == 4) v = 0x035B60;            // 220000 / 2^0
    if (ch == 5) v = 5300 << 4;           // battery 5.3 V
    if (ch == 6) v = 0x035B60;
    if (s.kind == 6) {
        if (ch == 5) v = 0xA00000;        // "5A00000": end of the measurements
        if (ch == 6) v = s.serial;        // serial as hex digits
    } else {
        if (ch == s.channels - 2) v = 0;  // empty channel before the serial
        if (ch == s.channels - 1) v = 0xC00000 | ((round & 1 ? s.serial : s.serial >> 16) & 0xFFFF) << 4 | (round & 1);
    }
    nibbles(nib, 7, (uint64_t)ch << 24 | v);
}

// k-th data packet of the transmission: (number, second). Nine per second, 0..8; a second
// without packet 8 has eight.
static void packetAt(const Sonde& s, int k, int& id, int& sec) {
    for (sec = 0;; sec++) {
        const int n = s.no8 && sec % s.no8 == s.no8 - 1 ? 8 : 9;
        if (k < n) break;
        k -= n;
    }
    id = k;
}

// bits of frame f: header, configuration, the two data packets 2f and 2f+1
static std::vector<uint8_t> frameBits(const Sonde& s, int f) {
    std::vector<uint8_t> bits;
    for (int i = 15; i >= 0; i--) bits.push_back((0x45CF >> i) & 1);
    uint8_t nib[13];
    config(nib, s, f);
    block(bits, nib, 7);
    for (int k = 2 * f; k < 2 * f + 2; k++) {
        int id, sec;
        packetAt(s, k, id, sec);
        packet(nib, s, id, sec);
        block(bits, nib, 13);
    }
    return bits;
}

static void manchester(Symbols& sym, const std::vector<uint8_t>& bits) {
    for (uint8_t b : bits) { sym.push_back(!b); sym.push_back(b); }  // 1 -> 01, 0 -> 10
}

// what a test may change: (frame number, its 280 bits)
typedef void (*Damage)(int f, std::vector<uint8_t>& bits, bool& drop);

static Symbols transmit(const Sonde& s, int frames, Damage damage = nullptr) {
    Symbols sym;
    idle(sym, 100);
    for (int f = 0; f < frames; f++) {
        auto bits = frameBits(s, f);
        bool drop = false;
        if (damage) damage(f, bits, drop);
        if (drop) idle(sym, 2 * DfmDecoder::kFrameBits);
        else manchester(sym, bits);
    }
    idle(sym, 100);
    return sym;
}
}  // namespace dfm_tx
