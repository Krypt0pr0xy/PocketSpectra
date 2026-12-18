// SPDX-License-Identifier: GPL-2.0-or-later
// hdlc4800_file: replays a raw recording through the app's HDLC 4800 receive path on the host
// (AnalogRx NFM 12.5 kHz, squelch open, complex channel samples -> Hdlc4800Decoder) and prints only
// what the app shows: frames with a good FCS, frames per second, lengths, frame grid and SNR. No
// frame contents. No recordings are included.
// Usage: hdlc4800_file [--rate S/s] --offset Hz [--offset Hz ...] recording.cu8 [more.cu8 ...]
//   .cu8: unsigned 8-bit I/Q as the app records it; --rate 240000 (default) or 1920000;
//   --offset: channel minus centre frequency (default 0), one receiver per offset.
#include "analog_rx.h"
#include "audio_out.h"
#include "hdlc4800.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    int rate = AnalogRx::kNarrowRate;
    std::vector<double> offsets;
    int files = 0;
    for (int a = 1; a < argc; a++) {
        std::string o = argv[a];
        if (o == "--rate" && a + 1 < argc) { rate = atoi(argv[++a]); continue; }
        if (o == "--offset" && a + 1 < argc) { offsets.push_back(atof(argv[++a])); continue; }
        FILE* f = fopen(argv[a], "rb");
        if (!f) { perror(argv[a]); return 2; }
        if (offsets.empty()) offsets.push_back(0);
        struct Chan { std::unique_ptr<AudioOut> ao; std::unique_ptr<AnalogRx> rx; std::unique_ptr<Hdlc4800Decoder> dec; bool ever = false, everSparse = false; };
        std::vector<Chan> ch;
        for (double off : offsets) {
            Chan c;
            c.ao = std::make_unique<AudioOut>();
            c.rx = std::make_unique<AnalogRx>(*c.ao);
            c.dec = std::make_unique<Hdlc4800Decoder>();
            c.rx->setInputRate(rate);
            c.rx->setOffset(off);
            c.rx->setDemod(Demod::NFM, 12500);
            c.rx->setSquelch(-200.f);
            Hdlc4800Decoder* d = c.dec.get();
            c.rx->setIqSink([d](const std::complex<float>* p, size_t n) { d->feed(p, n); });
            ch.push_back(std::move(c));
        }
        std::vector<uint8_t> buf(rate >= 1000000 ? 131072 : 16384);
        size_t total = 0;
        for (size_t n; (n = fread(buf.data(), 1, buf.size(), f)) > 0;) {
            for (auto& c : ch) {
                c.rx->onSamples(buf.data(), n & ~(size_t)1);
                const auto s = c.dec->stats();
                c.ever |= s.recognised;
                c.everSparse |= s.sparse;
            }
            total += n;
        }
        fclose(f);
        const double secs = total / 2.0 / rate;
        printf("%.1f s at %d S/s\n", secs, rate);
        for (size_t k = 0; k < ch.size(); k++) {
            auto st = ch[k].dec->stats();
            printf("  offset %+8.0f Hz: %s, %s, %lld frames with good FCS (%.2f/s over the take)", offsets[k], ch[k].ever ? "recognised" : ch[k].everSparse ? "sparse link" : "not recognised",
                   st.modulation == Hdlc4800Decoder::ModPhase ? "PM" : st.modulation == Hdlc4800Decoder::ModFrequency ? "FM" : "-", st.frames, st.frames / secs);
            if (st.frames) {
                printf(", %d-%d octets", st.minOctets, st.maxOctets);
                std::vector<std::pair<long long, int>> l;
                for (int i = 0; i < Hdlc4800Decoder::kLenBins; i++) if (st.lengths[i]) l.push_back({st.lengths[i], i});
                std::sort(l.rbegin(), l.rend());
                printf(" (");
                for (size_t i = 0; i < l.size() && i < 4; i++) printf("%s%d: %lld", i ? ", " : "", l[i].second, l[i].first);
                printf(")");
                if (st.gridMs > 0) printf(", grid %.2f ms", st.gridMs); else printf(", no grid");
                printf(", SNR %.1f to %.1f dB", st.minSnrDb, st.maxSnrDb);
            }
            printf("\n");
        }
        offsets.clear();
        files++;
    }
    if (!files) { fprintf(stderr, "usage: hdlc4800_file [--rate S/s] --offset Hz [--offset Hz ...] recording.cu8 ...\n"); return 2; }
    return 0;
}
