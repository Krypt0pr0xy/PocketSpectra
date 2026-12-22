// SPDX-License-Identifier: GPL-2.0-or-later
// Replays a raw recording (cu8, 2.4 MS/s) through the Iridium recogniser and prints counts only,
// every 10 s of signal and at the end; with -v also each burst's timing and shape.
// Usage: iridium_file [-v] <file.cu8 | -> [stick centre Hz, default 1625500000]   ("-": standard input)
#include "iridium.h"
#include "dsp.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

static void print(const char* when, double sec, const IridiumRx::Stats& s) {
    printf("%s %6.1f s: %lld Bursts (%lld im Rahmenraster), %lld andere, %.2f/s, %d Kanäle, Raster der Rahmen %.2f, Kanalraster %.2f "
           "(Ablage %.1f / %.1f kHz), SNR %.1f (%.1f … %.1f) dB, erkannt %d\n",
           when, sec, s.bursts, s.onGrid, s.other, s.perSecond, s.channels, s.gridFit, s.rasterFit, s.rasterOffsetHz / 1000, s.rasterOffset2Hz / 1000, s.snrDb,
           s.minSnrDb, s.maxSnrDb, s.recognised);
    fflush(stdout);
}

int main(int argc, char** argv) {
    int a = 1;
    const bool verbose = argc > a && !strcmp(argv[a], "-v");
    if (verbose) a++;
    if (argc <= a) { fprintf(stderr, "usage: %s [-v] <file.cu8|-> [centre Hz]\n", argv[0]); return 2; }
    FILE* f = strcmp(argv[a], "-") ? fopen(argv[a], "rb") : stdin;
    if (!f) { perror(argv[a]); return 1; }
    const double centre = argc > a + 1 ? atof(argv[a + 1]) : (double)IridiumRx::kCenterHz;
    // the recogniser takes its samples as around kCenterHz: move a recording made elsewhere there
    const double shift = centre - (double)IridiumRx::kCenterHz;
    dsp::Nco nco;
    nco.setFreq(shift, IridiumRx::kInputRate);
    IridiumRx rx;
    rx.keepBursts(verbose);
    std::vector<uint8_t> buf(1 << 15);
    std::vector<cf> x(buf.size() / 2);
    long long samples = 0, next = 10LL * IridiumRx::kInputRate;
    size_t n;
    while ((n = fread(buf.data(), 1, buf.size(), f)) >= 2) {
        const size_t m = n / 2;
        cu8ToComplex(buf.data(), x.data(), m);
        if (shift != 0) nco.mix(x.data(), m);
        rx.process(x.data(), m);
        samples += (long long)m;
        for (const auto& b : rx.takeBursts())
            if (b.lengthMs >= IridiumRx::kMinBurstMs)
                printf("   %9.1f ms  %8.4f MHz  %5.2f ms  %4.1f kHz  %5.1f dB  %s%s\n", b.startMs, b.hz / 1e6, b.lengthMs, b.widthHz / 1000, b.snrDb,
                       b.shaped ? "Iridium-Form" : "andere", b.preamble ? ", Träger" : "");
        if (samples >= next) {
            print("  ", (double)samples / IridiumRx::kInputRate, rx.stats());
            next += 10LL * IridiumRx::kInputRate;
        }
    }
    print("Ende", (double)samples / IridiumRx::kInputRate, rx.stats());
    return 0;
}
