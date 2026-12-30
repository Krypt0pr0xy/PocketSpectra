// SPDX-License-Identifier: GPL-2.0-or-later
// Replays a recording (cu8, 2 MS/s; "-" = standard input) through LoraRx and prints counts and the
// radio side of each packet; the bytes only with "hex" as the last argument.
// Usage: lora_file <file> <centre Hz> <hz,bw,sf[;hz,bw,sf...]> [hex]
#include "lora.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char** argv) {
    if (argc < 4) { printf("lora_file <file> <centre Hz> <hz,bw,sf;...> [hex]\n"); return 2; }
    FILE* f = strcmp(argv[1], "-") ? fopen(argv[1], "rb") : stdin;
    if (!f) { printf("cannot open %s\n", argv[1]); return 1; }
    const bool hex = argc > 4 && !strcmp(argv[4], "hex");
    LoraRx rx;
    rx.setCenter(atoll(argv[2]));
    rx.configure(LoraRx::parse(argv[3]));
    std::vector<uint8_t> b(32768);
    size_t n;
    auto show = [&] {
        for (const LoraRx::Packet& p : rx.take()) {
            printf("%8.3f s  %.4f MHz BW %d SF%d CR 4/%d sync 0x%02X  %3zu bytes  CRC %s  SNR %.1f dB  %+.0f Hz", p.at / (double)LoraRx::kInputRate, p.set.hz / 1e6,
                   p.set.bw / 1000, p.set.sf, p.cr + 4, p.sync, p.data.size(), p.crc < 0 ? "-" : p.crc ? "ok" : "BAD", p.snrDb, p.offsetHz);
            if (hex) { printf("  "); for (uint8_t v : p.data) printf("%02x", v); }
            printf("\n");
        }
    };
    while ((n = fread(b.data(), 1, b.size(), f)) > 1) { rx.onSamples(b.data(), n & ~(size_t)1); show(); }
    std::fill(b.begin(), b.end(), (uint8_t)127);
    for (int i = 0; i < 20; i++) rx.onSamples(b.data(), b.size());
    show();
    const LoraRx::Stats s = rx.stats();
    printf("starts %lld  headers %lld  good %lld  bad %lld\n", s.preambles, s.headers, s.good, s.bad);
    return 0;
}
