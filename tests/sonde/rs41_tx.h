// Test transmitter for RS41 frames, shared by the host tests: own Reed-Solomon encoder (division
// by the generator polynomial, shares no code with the decoder), blocks with CRC, scrambling, and
// the frames of the test flight.
#pragma once
#include "rs41.h"
#include <cmath>
#include <cstring>
#include <vector>

namespace rs41_tx {
// --- Reed-Solomon encoder RS(255,231), GF(2^8) polynomial 0x11D, roots a^0..a^23 ---
static uint8_t gmul(uint8_t a, uint8_t b) {  // shift and add, no tables
    uint8_t r = 0;
    for (; b; b >>= 1) {
        if (b & 1) r ^= a;
        a = (uint8_t)((a << 1) ^ ((a & 0x80) ? 0x1D : 0));
    }
    return r;
}
// parity = remainder of msg(x) x^24 by g(x); msg[i] is the coefficient of x^(24+i)
static void rsParity(const uint8_t* msg, uint8_t* par) {
    uint8_t g[25] = {1}, root = 1;  // g(x) = (x - a^0) ... (x - a^23)
    for (int k = 0; k < 24; k++, root = gmul(root, 2))
        for (int i = k + 1; i >= 0; i--) g[i] = (uint8_t)((i ? g[i - 1] : 0) ^ gmul(g[i], root));
    memset(par, 0, 24);
    for (int i = 230; i >= 0; i--) {
        uint8_t fb = msg[i] ^ par[23];
        for (int k = 23; k > 0; k--) par[k] = par[k - 1] ^ gmul(fb, g[k]);
        par[0] = gmul(fb, g[0]);
    }
}
// writes the 48 parity bytes of a descrambled frame (320 or 518 bytes)
static void addParity(std::vector<uint8_t>& f) {
    for (int w = 0; w < 2; w++) {
        uint8_t msg[231] = {0};
        for (size_t i = 0; 56 + 2 * i + w < f.size(); i++) msg[i] = f[56 + 2 * i + w];
        rsParity(msg, &f[8 + 24 * w]);
    }
}
static void scramble(std::vector<uint8_t>& f) { for (size_t i = 0; i < f.size(); i++) f[i] ^= Rs41Decoder::kMask[i % 64]; }

static void put16(uint8_t* p, int v) { p[0] = v & 255; p[1] = (v >> 8) & 255; }
static void put32(uint8_t* p, int32_t v) { for (int i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 255; }

static size_t block(uint8_t* f, size_t pos, uint8_t id, const uint8_t* d, int len) {
    f[pos] = id;
    f[pos + 1] = (uint8_t)len;
    memcpy(f + pos + 2, d, len);
    put16(f + pos + 2 + len, Rs41Decoder::crc16(d, len));
    return pos + 2 + len + 2;
}

// one frame of 320 or 518 bytes, scrambled as sent
static std::vector<uint8_t> frame(int fn, double lat, double lon, double alt, double vE, double vN, double vU, size_t size = 320) {
    std::vector<uint8_t> f(size, 0);
    for (int i = 0; i < 8; i++) f[i] = Rs41Decoder::kHeader[i] ^ Rs41Decoder::kMask[i];
    f[56] = size == 320 ? 0x0F : 0xF0;
    uint8_t st[40] = {0};
    put16(st, fn);
    memcpy(st + 2, "T1234567", 8);
    st[10] = 29;
    size_t pos = block(f.data(), 57, 0x79, st, 40);
    const double a = 6378137.0, e2 = 6.69437999014e-3;
    double la = lat * M_PI / 180, lo = lon * M_PI / 180, n = a / sqrt(1 - e2 * sin(la) * sin(la));
    double x = (n + alt) * cos(la) * cos(lo), y = (n + alt) * cos(la) * sin(lo), z = (n * (1 - e2) + alt) * sin(la);
    double vx = -sin(lo) * vE - sin(la) * cos(lo) * vN + cos(la) * cos(lo) * vU;
    double vy = cos(lo) * vE - sin(la) * sin(lo) * vN + cos(la) * sin(lo) * vU;
    double vz = cos(la) * vN + sin(la) * vU;
    uint8_t gp[21] = {0};
    put32(gp, lrint(x * 100)); put32(gp + 4, lrint(y * 100)); put32(gp + 8, lrint(z * 100));
    put16(gp + 12, lrint(vx * 100)); put16(gp + 14, lrint(vy * 100)); put16(gp + 16, lrint(vz * 100));
    gp[18] = 9;
    pos = block(f.data(), pos, 0x7B, gp, 21);
    // the rest: extra data blocks with a pattern (long frame), then one empty block
    uint8_t fill[200];
    for (int i = 0; i < 200; i++) fill[i] = (uint8_t)(i * 7 + fn);
    while (size - pos - 4 > 200) pos = block(f.data(), pos, 0x7E, fill, 90);
    memset(fill, 0, sizeof fill);
    block(f.data(), pos, 0x76, fill, (int)(size - pos - 4));
    addParity(f);
    scramble(f);
    return f;
}

// the test flight: frame k of the series
static std::vector<uint8_t> flight(int k, size_t size = 320) { return frame(1000 + k, 48.1 + 0.001 * k, 11.5, 12000 + 5 * k, 3, -4, 5, size); }
}  // namespace rs41_tx
