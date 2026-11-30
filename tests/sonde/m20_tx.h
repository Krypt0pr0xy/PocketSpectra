// Test transmitter for Meteomodem M20 frames, shared by the host tests.
#pragma once
#include "sonde_tx.h"

namespace m20_tx {
static double latOf(int k) { return -33.9 + 1e-4 * k; }

static std::vector<uint8_t> frame(int k, int len = 0x45) {
    std::vector<uint8_t> f(len + 1, 0);
    f[0] = (uint8_t)len;
    f[1] = 0x20;
    for (int i = 0x02; i < 0x08; i++) f[i] = (uint8_t)(i * 5 + k);  // sensor values
    put24(&f[0x08], 2800000 + 525 * k);                             // 28 km: needs all 24 bits
    put16(&f[0x0B], 350);
    put16(&f[0x0D], -425);
    put24(&f[0x0F], 345600 + k);
    const uint32_t sn = 40u | 1u << 7 | 2345u << 10 | 1u << 23;      // "305-2-12345"
    f[0x12] = (uint8_t)sn;
    f[0x13] = (uint8_t)(sn >> 8);
    f[0x14] = (uint8_t)(sn >> 16);
    f[0x15] = (uint8_t)k;
    put16(&f[0x18], -500);
    put16(&f[0x1A], 2395);
    put32(&f[0x1C], (int32_t)lrint(latOf(k) * 1e6));
    put32(&f[0x20], (int32_t)lrint(151.2 * 1e6));
    f[0x26] = 200;  // 200 / 255 * 3.3 V = 2.59 V
    for (int i = 0x27; i < len - 1; i++) f[i] = (uint8_t)(0x30 + i);
    meteomodemSeal(f);
    return f;
}

static Symbols transmit(int n, int len = 0x45, int badBit = -1) {
    Symbols s;
    idle(s, 300);
    for (int k = 0; k < n; k++) {
        auto f = frame(k, len);
        if (badBit >= 0) f[badBit / 8] ^= (uint8_t)(0x80 >> (badBit % 8));
        meteomodemFrame(s, f);
        idle(s, 600);
    }
    return s;
}
}  // namespace m20_tx
