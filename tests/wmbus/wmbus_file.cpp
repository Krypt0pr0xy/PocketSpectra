// SPDX-License-Identifier: GPL-2.0-or-later
// Replays a raw recording (cu8, 1.2 MS/s) through the Wireless M-Bus recogniser and prints counts
// only, every 10 s of signal and at the end: no telegram content, no meter identity.
// Usage: wmbus_file <file.cu8 | -> [stick centre Hz, default 868700000]   ("-": standard input)
#include "wmbus.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static void print(const char* when, double sec, const WmbusRx::Stats& s) {
    printf("%s %6.1f s: %lld synchron, %lld gut (T %lld, C %lld), CRC gut %s, %.3f/s, SNR %.1f (%.1f … %.1f) dB, erkannt %d\n", when, sec, s.synced, s.good,
           s.modeT, s.modeC, s.synced ? (std::to_string(100 * s.good / s.synced) + " %").c_str() : "-", s.perSecond, s.snrDb, s.minSnrDb,
           s.maxSnrDb, s.recognised);
    fflush(stdout);
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <file.cu8|-> [centre Hz]\n", argv[0]); return 2; }
    FILE* f = strcmp(argv[1], "-") ? fopen(argv[1], "rb") : stdin;
    if (!f) { perror(argv[1]); return 1; }
    const double centre = argc > 2 ? atof(argv[2]) : (double)WmbusRx::kCenterHz;
    // the recogniser expects the channel at +kOffsetHz: move it there if the stick sat elsewhere
    const double shift = (double)WmbusRx::kCenterHz - centre;
    dsp::Nco nco;
    nco.setFreq(-shift, WmbusRx::kInputRate);
    WmbusRx rx;
    std::vector<uint8_t> buf(1 << 16);
    std::vector<cf> x(buf.size() / 2);
    long long samples = 0, next = 10LL * WmbusRx::kInputRate;
    size_t n;
    while ((n = fread(buf.data(), 1, buf.size(), f)) >= 2) {
        const size_t m = n / 2;
        cu8ToComplex(buf.data(), x.data(), m);
        if (shift != 0) nco.mix(x.data(), m);
        rx.process(x.data(), m);
        samples += (long long)m;
        if (samples >= next) {
            print("  ", (double)samples / WmbusRx::kInputRate, rx.stats());
            next += 10LL * WmbusRx::kInputRate;
        }
    }
    print("Ende", (double)samples / WmbusRx::kInputRate, rx.stats());
    return 0;
}
