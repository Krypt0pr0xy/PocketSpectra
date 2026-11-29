// RS41 host test: own radiosonde transmitter (status + GPS blocks with CRC, XOR scrambling, LSB
// first, GFSK 4800 Bd BT 0.5, +-2.4 kHz) at 1.92 MS/s -> AnalogRx NFM -> Rs41Decoder. Checks
// serial, frame numbers, position, height and climb rate, with noise and a frequency offset.
#include "analog_rx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

static void put16(uint8_t* p, int v) { p[0] = v & 255; p[1] = (v >> 8) & 255; }
static void put32(uint8_t* p, int32_t v) { for (int i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 255; }

static size_t block(uint8_t* f, size_t pos, uint8_t id, const uint8_t* d, int len) {
    f[pos] = id;
    f[pos + 1] = (uint8_t)len;
    memcpy(f + pos + 2, d, len);
    put16(f + pos + 2 + len, Rs41Decoder::crc16(d, len));
    return pos + 2 + len + 2;
}

// one 320-byte frame, scrambled as sent
static std::vector<uint8_t> frame(int fn, double lat, double lon, double alt, double vE, double vN, double vU) {
    std::vector<uint8_t> f(320, 0);
    for (int i = 0; i < 8; i++) f[i] = Rs41Decoder::kHeader[i] ^ Rs41Decoder::kMask[i];
    f[56] = 0x0F;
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
    uint8_t empty[64] = {0};
    int rest = 320 - (int)pos - 4;
    if (rest >= 0) block(f.data(), pos, 0x76, empty, rest);
    for (size_t i = 0; i < f.size(); i++) f[i] ^= Rs41Decoder::kMask[i % 64];
    return f;
}

int main() {
    const double fs = 1920000, off = 200000, spb = fs / 4800;
    for (int variant = 0; variant < 2; variant++) {
        float noise = variant ? 0.12f : 0.01f;
        double ferr = variant ? 1500 : 0;
        // bit stream: 0.3 s carrier gap, then 5 frames one second apart with a short preamble
        std::vector<int> bits;
        for (int k = 0; k < 5; k++) {
            for (int i = 0; i < 4800 * 0.25; i++) bits.push_back(i & 1);  // alternating preamble
            auto f = frame(1000 + k, 48.1 + 0.001 * k, 11.5, 12000 + 5 * k, 3, -4, 5);
            for (uint8_t b : f) for (int i = 0; i < 8; i++) bits.push_back((b >> i) & 1);
            while (bits.size() % 4800) bits.push_back(1);  // rest of the second: idle carrier
        }
        // GFSK: Gaussian-shaped frequency (BT 0.5)
        size_t ns = (size_t)(bits.size() * spb);
        int half = (int)(2 * spb);
        std::vector<float> g(2 * half + 1);
        double sigma = sqrt(log(2.0)) / (2 * M_PI * 0.5) * spb, gs = 0;
        for (int i = -half; i <= half; i++) gs += g[i + half] = exp(-i * i / (2 * sigma * sigma));
        for (auto& v : g) v /= gs;
        std::vector<float> nrz(ns);
        for (size_t i = 0; i < ns; i++) nrz[i] = bits[(size_t)(i / spb)] ? 1.f : -1.f;
        std::mt19937 rng(3);
        std::normal_distribution<float> nd(0, noise);
        std::vector<uint8_t> cu8(2 * ns);
        double ph = 0;
        // simple running Gaussian filter (step 4 for speed, then hold)
        for (size_t i = 0; i < ns; i++) {
            double s = 0;
            for (int k = -half; k <= half; k += 4) {
                long j = (long)i + k;
                if (j >= 0 && j < (long)ns) s += nrz[j] * g[k + half] * 4;
            }
            ph += 2 * M_PI * (off + ferr + 2400 * s) / fs;
            cu8[2 * i] = std::clamp((int)lrint(127.4 + 100 * (0.5 * cos(ph) + nd(rng))), 0, 255);
            cu8[2 * i + 1] = std::clamp((int)lrint(127.4 + 100 * (0.5 * sin(ph) + nd(rng))), 0, 255);
        }
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setOffset(off);
        rx.setDemod(Demod::NFM, 15000);
        rx.setSquelch(-200);
        rx.setSondeDecoder(true);
        std::vector<Rs41Decoder::Frame> got;
        for (size_t i = 0; i < cu8.size(); i += 65536) {
            rx.onSamples(cu8.data() + i, std::min<size_t>(65536, cu8.size() - i));
            for (auto& f : rx.sonde.poll()) got.push_back(f);
        }
        bool ok = got.size() >= 4;
        double maxPosErr = 0, maxAltErr = 0, maxVuErr = 0;
        for (auto& f : got) {
            int k = f.frame - 1000;
            ok &= f.serial == "T1234567" && k >= 0 && k < 5 && f.hasPos && f.sats == 9;
            maxPosErr = std::max({maxPosErr, std::fabs(f.lat - (48.1 + 0.001 * k)), std::fabs(f.lon - 11.5)});
            maxAltErr = std::max(maxAltErr, std::fabs(f.alt - (12000 + 5 * k)));
            maxVuErr = std::max({maxVuErr, std::fabs(f.vU - 5), std::fabs(f.vE - 3), std::fabs(f.vN + 4)});
        }
        ok &= maxPosErr < 1e-5 && maxAltErr < 0.5 && maxVuErr < 0.05;
        CHECK(ok, "Rauschen %.2f, Ablage %.0f Hz: %zu von 5 Rahmen, Serie %s, Positionsfehler %.1e°, Höhe %.2f m, Geschwindigkeit %.3f m/s",
              noise, ferr, got.size(), got.empty() ? "-" : got[0].serial.c_str(), maxPosErr, maxAltErr, maxVuErr);
    }
    printf(fails ? "SONDE TEST FAILED (%d)\n" : "sonde: all checks passed\n", fails);
    return fails ? 1 : 0;
}
