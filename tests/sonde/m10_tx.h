// Test transmitter for Meteomodem M10 frames (Trimble and Gtop), shared by the host tests.
#pragma once
#include "sonde_tx.h"

namespace m10_tx {
static double latOf(int k) { return 48.1 + 1e-4 * k; }

// frame number k; type 0x9F = M10 (Trimble), 0xAF = M10+ (Gtop); len > 0x64: with extra bytes
static std::vector<uint8_t> frame(int k, int type = 0x9F, int len = 0x64) {
    std::vector<uint8_t> f(len + 1, 0);
    f[0] = (uint8_t)len;
    f[1] = (uint8_t)type;
    if (type == 0x9F) {
        f[2] = 0x20;
        put16(&f[0x04], (int)lrint(3.5 * 200));
        put16(&f[0x06], (int)lrint(-4.25 * 200));
        put16(&f[0x08], (int)lrint(5.0 * 200));
        put32(&f[0x0A], 123456000 + 1000 * k);
        put32(&f[0x0E], (int32_t)lrint(latOf(k) * 1073741824.0 / 90));
        put32(&f[0x12], (int32_t)lrint(-11.5 * 1073741824.0 / 90));
        put32(&f[0x16], 12000000 + 5250 * k);
        f[0x1E] = 9;
        f[0x1F] = 18;
        put16(&f[0x20], 2395);
    } else if (type == 0xAF) {
        put32(&f[0x04], (int32_t)lrint(latOf(k) * 1e6));
        put32(&f[0x08], (int32_t)lrint(-11.5 * 1e6));
        put24(&f[0x0C], 1200000 + 525 * k);
        put16(&f[0x0F], 350);
        put16(&f[0x11], -425);
        put16(&f[0x13], 500);
    }
    for (int i = 0x32; i < 0x45; i++) f[i] = (uint8_t)(i * 7 + k);  // sensor values
    f[0x45] = 0x3E;  // battery: 830 / 1023 * 2.5 V * 2.709 = 5.49 V
    f[0x46] = 0x03;
    const uint8_t sn[5] = {0x02, 0x00, 0x91, 0x29, 0x29};  // "901 2 12345"
    memcpy(&f[0x5D], sn, 5);
    f[0x62] = (uint8_t)k;
    for (int i = 0x63; i < len - 1; i++) f[i] = (uint8_t)(0xA0 + i);  // extra bytes
    meteomodemSeal(f);
    return f;
}

// n frames, gap symbols of carrier between them
static Symbols transmit(int n, int type = 0x9F, int len = 0x64, int gap = 600, int badBit = -1) {
    Symbols s;
    idle(s, 300);
    for (int k = 0; k < n; k++) {
        auto f = frame(k, type, len);
        if (badBit >= 0) f[badBit / 8] ^= (uint8_t)(0x80 >> (badBit % 8));
        meteomodemFrame(s, f);
        idle(s, gap);
    }
    return s;
}
}  // namespace m10_tx
