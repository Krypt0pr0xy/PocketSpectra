// Shared by the D-STAR and System Fusion host tests: a deviation curve becomes u8 I/Q as the
// stick delivers it, and that goes through the app's receiver (AnalogRx NFM at 240 kS/s, as on a
// fixed channel) into a decoder behind its signalling sink.
#pragma once
#include "analog_rx.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

constexpr double kFs = AnalogRx::kNarrowRate, kOff = -50000;

// Deviation in Hz per sample at kFs -> u8 I/Q: carrier of 0.5 at kOff + ferr, white noise of
// `noise` per component (1.0 = 100 steps of the converter)
inline std::vector<uint8_t> fmIq(const std::vector<double>& dev, double ferr, float noise, std::mt19937& rng) {
    std::normal_distribution<float> nd(0, noise);
    std::vector<uint8_t> cu8(2 * dev.size());
    double ph = 0;
    for (size_t i = 0; i < dev.size(); i++) {
        ph += 2 * M_PI * (kOff + ferr + dev[i]) / kFs;
        cu8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (0.5 * cos(ph) + nd(rng))), 0, 255);
        cu8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (0.5 * sin(ph) + nd(rng))), 0, 255);
    }
    return cu8;
}

// What the app's own DMR and dPMR decoders made of a signal that is not theirs
struct Others { long dmrSyncs = 0, dpmrSyncs = 0; size_t dmrEvents = 0, dpmrEvents = 0; };

// u8 I/Q -> AnalogRx NFM `bw` -> sink (the decoder under test); `poll` after every block.
// With `others` the DMR and dPMR decoders listen as well.
inline void receive(const std::vector<uint8_t>& cu8, int bw, const std::function<void(const float*, size_t)>& sink,
                    const std::function<void()>& poll, Others* others = nullptr) {
    AudioOut ao;
    AnalogRx rx(ao);
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(kOff);
    rx.setDemod(Demod::NFM, bw);
    rx.setSquelch(-200.f);
    rx.setSignallingSink(sink);
    if (others) { rx.setDmrDecoder(true); rx.setDpmrDecoder(true); }
    for (size_t i = 0; i < cu8.size(); i += 16384) {
        rx.onSamples(cu8.data() + i, std::min<size_t>(16384, cu8.size() - i));
        poll();
        if (others) { others->dmrEvents += rx.dmr.poll().size(); others->dpmrEvents += rx.dpmr.poll().size(); }
    }
    if (others) { others->dmrSyncs = rx.dmr.syncs(); others->dpmrSyncs = rx.dpmr.syncs(); }
    // behind the signalling sink the output plays only the speech handed to voicePcm() (none here):
    // nothing of the FM audio may reach the loudspeaker
    float peak = 0;
    for (float v : ao.L) peak = std::max(peak, std::fabs(v));
    if (peak > 0) { printf("   FAIL Ton nicht stumm (Spitze %.3f)\n", peak); fails++; }
}

// Discriminator audio from a WAV file (16 bit PCM, first channel) or raw float32, at 48 kHz;
// other WAV rates are resampled linearly. Empty when the file cannot be read.
inline std::vector<float> readAudio(const std::string& path) {
    std::vector<float> x;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return x;
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) d.insert(d.end(), buf, buf + n);
    fclose(f);
    if (d.size() < 12 || memcmp(d.data(), "RIFF", 4) != 0) {
        x.resize(d.size() / 4);
        memcpy(x.data(), d.data(), x.size() * 4);
        return x;
    }
    int ch = 1, rate = 48000, bits = 16;
    size_t at = 12, start = 0, len = 0;
    while (at + 8 <= d.size()) {
        uint32_t sz = d[at + 4] | d[at + 5] << 8 | d[at + 6] << 16 | (uint32_t)d[at + 7] << 24;
        if (!memcmp(&d[at], "fmt ", 4) && at + 24 <= d.size()) {
            ch = d[at + 10] | d[at + 11] << 8;
            rate = (int)(d[at + 12] | d[at + 13] << 8 | d[at + 14] << 16 | (uint32_t)d[at + 15] << 24);
            bits = d[at + 22] | d[at + 23] << 8;
        }
        if (!memcmp(&d[at], "data", 4)) { start = at + 8; len = std::min<size_t>(sz, d.size() - start); break; }
        at += 8 + (size_t)sz + (sz & 1);
    }
    if (!len || bits != 16 || ch < 1 || rate < 8000) return x;
    for (size_t i = start; i + 2 * (size_t)ch <= start + len; i += 2 * (size_t)ch) x.push_back((int16_t)(d[i] | d[i + 1] << 8) / 32768.f);
    if (rate != 48000) {
        std::vector<float> y;
        double step = rate / 48000.0;
        for (double t = 0; t + 1 < (double)x.size(); t += step) { size_t i = (size_t)t; y.push_back(x[i] + (float)(t - (double)i) * (x[i + 1] - x[i])); }
        x.swap(y);
    }
    return x;
}

// A dPMR voice transmission as tests/dpmr/dpmr_test.cpp builds it (FS2 frame pairs, CCH with
// IDs, random voice frames; 4FSK 2400 Bd at +-350/+-1050 Hz) as deviation at kFs: a signal the
// D-STAR and System Fusion decoders must leave alone
inline std::vector<double> dpmrDeviation(int pairs, std::mt19937& rng) {
    auto cch = [](int frameNo, uint32_t id12) {
        uint8_t data[48] = {0};
        data[0] = (frameNo >> 1) & 1; data[1] = frameNo & 1;
        for (int i = 0; i < 12; i++) data[2 + i] = (id12 >> (11 - i)) & 1;
        uint8_t c = DpmrDecoder::crc7(data, 41);
        for (int i = 0; i < 7; i++) data[41 + i] = (c >> (6 - i)) & 1;
        uint8_t d[72], b[72];
        for (int w = 0; w < 6; w++) { memcpy(&d[w * 12], &data[w * 8], 8); DpmrDecoder::hamming128(&data[w * 8], &d[w * 12 + 8]); }
        for (int k = 0, i = 0; i < 12; i++) for (int j = 0; j < 6; j++) b[k++] = d[j * 12 + i];
        DpmrDecoder::scramble(b, 72);
        std::vector<int> v;
        for (int i = 0; i < 72; i += 2) v.push_back(b[i] << 1 | b[i + 1]);
        return v;
    };
    std::vector<int> sym;
    for (int i = 0; i < 200; i++) sym.push_back((int)(rng() & 3));
    for (int pair = 0; pair < pairs; pair++) {
        for (char c : std::string(DpmrDecoder::kSyncFs2)) sym.push_back(c == '1' ? 1 : 3);
        for (int half = 0; half < 2; half++) {
            auto a = cch((pair % 2) * 2 + half, 0x123 + (uint32_t)half);
            sym.insert(sym.end(), a.begin(), a.end());
            for (int k = 0; k < 144; k++) sym.push_back((int)(rng() & 3));
            if (half == 0) for (int k = 0; k < 12; k++) sym.push_back(k & 1 ? 1 : (int)(rng() & 3));
        }
    }
    const double sps = kFs / 2400;
    std::vector<double> dev((size_t)((double)sym.size() * sps), 0.0);
    for (size_t s = 0; s < sym.size(); s++) {
        static const double lv[4] = {1, 3, -1, -3};
        double c = ((double)s + 0.5) * sps;
        for (long i = (long)(c - 6 * sps); i <= (long)(c + 6 * sps); i++) {
            if (i < 0 || i >= (long)dev.size()) continue;
            double t = ((double)i - c) / sps, a = 0.2;
            double sinc = std::fabs(t) < 1e-9 ? 1 : sin(M_PI * t) / (M_PI * t);
            double den = 1 - 4 * a * a * t * t;
            dev[(size_t)i] += lv[sym[s]] * 350.0 * (std::fabs(den) < 1e-6 ? M_PI / 4 * sinc : sinc * cos(M_PI * a * t) / den);
        }
    }
    return dev;
}
