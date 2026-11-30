// SPDX-License-Identifier: GPL-2.0-or-later
// M17 replay tool: a recording -> M17Decoder (-> codec2) -> what was received and a WAV of the
// speech. For recordings nobody can listen to here: the speech is judged by measures.
//   m17_file rrc <file.s16>  [out.wav]   baseband as the M17 tools write it (16 bit, 48 kHz, after the
//                                        transmitter's RRC filter; the same as an FM discriminator output)
//   m17_file wav <file.wav>  [out.wav]   discriminator audio, 16 bit mono, 48 kHz
//   m17_file cu8 <file> <rate> [out.wav] raw I/Q (unsigned 8 bit) through AnalogRx NFM 10 kHz, rate 240000 or 1920000
//   m17_file sym <file.bin>  [out.wav]   packed dibits (4 symbols per byte, MSB first), shaped like the test transmitter
//   m17_file rrcfm <file.s16> <noise> [out.wav]  the baseband as FM (the preamble peak = 2400 Hz) with
//                                        noise (per I/Q component, carrier 0.5) at 240 kS/s through AnalogRx
// Options after the arguments: --ref <speech.s16> compares the energy contour of the decoded
// speech with that of the 8 kHz speech that went into the encoder; --frames <file> writes the
// payloads of the voice frames (16 bytes each) for comparing two decodings.
#include "analog_rx.h"
#include "m17.h"
#include "m17_tx.h"
#include "m17_voice.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

static std::vector<uint8_t> readFile(const char* p) {
    std::vector<uint8_t> d;
    FILE* f = fopen(p, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", p); exit(2); }
    uint8_t b[65536];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) d.insert(d.end(), b, b + n);
    fclose(f);
    return d;
}

static void writeWav(const char* p, const std::vector<int16_t>& s, int rate) {
    FILE* f = fopen(p, "wb");
    if (!f) return;
    auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f); u32(36 + (uint32_t)s.size() * 2); fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(1); u32((uint32_t)rate); u32((uint32_t)rate * 2); u16(2); u16(16);
    fwrite("data", 1, 4, f); u32((uint32_t)s.size() * 2);
    fwrite(s.data(), 2, s.size(), f);
    fclose(f);
}

static std::vector<float> s16(const std::vector<uint8_t>& d, size_t skip = 0) {
    std::vector<float> x;
    for (size_t i = skip; i + 1 < d.size(); i += 2) x.push_back((float)(int16_t)(d[i] | d[i + 1] << 8));
    return x;
}

// energy per 20 ms (dB) of 8 kHz speech
static std::vector<double> contour(const std::vector<int16_t>& s) {
    std::vector<double> e;
    for (size_t i = 0; i + 160 <= s.size(); i += 160) {
        double a = 0;
        for (size_t k = 0; k < 160; k++) a += (double)s[i + k] * s[i + k];
        e.push_back(10 * std::log10(a / 160 + 1));
    }
    return e;
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: m17_file rrc|wav|cu8|sym <file> [rate] [out.wav] [--ref speech.s16] [--frames out]\n"); return 2; }
    std::string kind = argv[1];
    const char* in = argv[2];
    int rate = 0;
    double noise = -1;
    const char *out = nullptr, *ref = nullptr, *framesOut = nullptr;
    for (int i = 3; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--ref" && i + 1 < argc) ref = argv[++i];
        else if (a == "--frames" && i + 1 < argc) framesOut = argv[++i];
        else if (kind == "cu8" && !rate) rate = atoi(argv[i]);
        else if (kind == "rrcfm" && noise < 0) noise = atof(argv[i]);
        else out = argv[i];
    }
    M17Decoder dec;
    M17Voice voice;
    std::vector<int16_t> pcm;
    std::vector<uint8_t> payloads;
    long voiceFrames = 0, lost = 0, accepted = 0, lsfOk = 0, lostFrames = 0, golay = 0, conv = 0;
    int codec = 0;
    dec.setVoiceSink([&](int c, const uint8_t* p, bool first) {
        int16_t s[320];
        voice.frame16(c, p, first, s);
        pcm.insert(pcm.end(), s, s + 320);
        if (!c) { lost++; return; }
        codec = c;
        voiceFrames++;
        payloads.insert(payloads.end(), p, p + 16);
    });
    dec.setTrace([&](const M17Decoder::Trace& t) {
        if (t.kind == M17Decoder::Trace::Lsf) { if (t.crcOk) lsfOk++; }
        if (t.kind == M17Decoder::Trace::Stream && t.accepted) { accepted++; golay += std::max(0, t.golayFixed); conv += t.convFixed; }
        if (t.kind == M17Decoder::Trace::StreamLost) lostFrames++;
    });
    std::vector<M17Decoder::Event> ev;
    auto drain = [&] { for (auto& e : dec.poll()) ev.push_back(e); };
    double seconds = 0;
    if (kind == "rrc" || kind == "wav") {
        auto d = readFile(in);
        size_t skip = 0;
        if (kind == "wav") {
            // the "data" chunk of a 16-bit mono 48 kHz WAV
            for (size_t i = 12; i + 8 < d.size();) {
                uint32_t len = d[i + 4] | d[i + 5] << 8 | d[i + 6] << 16 | (uint32_t)d[i + 7] << 24;
                if (!memcmp(&d[i], "data", 4)) { skip = i + 8; break; }
                i += 8 + len;
            }
        }
        auto x = s16(d, skip);
        seconds = x.size() / 48000.0;
        for (size_t i = 0; i < x.size(); i += 4800) { dec.feed(x.data() + i, std::min<size_t>(4800, x.size() - i)); drain(); }
    } else if (kind == "sym") {
        auto d = readFile(in);
        std::vector<int> sym;
        for (uint8_t b : d)
            for (int k = 3; k >= 0; k--) { int v = (b >> (2 * k)) & 3; sym.push_back(v == 1 ? 3 : v == 0 ? 1 : v == 2 ? -1 : -3); }
        auto bb = m17tx::baseband(sym);
        std::vector<float> x(bb.begin(), bb.end());
        seconds = x.size() / 48000.0;
        for (size_t i = 0; i < x.size(); i += 4800) { dec.feed(x.data() + i, std::min<size_t>(4800, x.size() - i)); drain(); }
    } else if (kind == "rrcfm") {
        auto x = s16(readFile(in));
        float peak = 1;
        for (size_t i = 0; i < std::min<size_t>(x.size(), 1920); i++) peak = std::max(peak, std::fabs(x[i]));
        const int fs = AnalogRx::kNarrowRate;
        const double off = -50000;
        std::mt19937 rng(5);
        std::normal_distribution<float> nd(0, (float)std::max(noise, 0.0));
        size_t n = x.size() * 5 + fs / 2;
        std::vector<uint8_t> cu8(2 * n);
        double ph = 0;
        for (size_t i = 0; i < n; i++) {
            size_t k = i / 5;
            double dev = k + 1 < x.size() ? (x[k] + (x[k + 1] - x[k]) * (i % 5) / 5.0) * 2400.0 / peak : 0;
            float a = k + 1 < x.size() ? 0.5f : 0.f;
            ph += 2 * M_PI * (off + dev) / fs;
            if (ph > M_PI) ph -= 2 * M_PI;
            cu8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (a * std::cos(ph) + nd(rng))), 0, 255);
            cu8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (a * std::sin(ph) + nd(rng))), 0, 255);
        }
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(off);
        rx.setDemod(Demod::NFM, 10000);
        rx.setSquelch(-200);
        rx.setSignallingSink([&](const float* v, size_t k) { dec.feed(v, k); });
        seconds = (double)n / fs;
        for (size_t i = 0; i < cu8.size(); i += 65536) { rx.onSamples(cu8.data() + i, std::min<size_t>(65536, cu8.size() - i)); drain(); }
    } else if (kind == "cu8") {
        auto d = readFile(in);
        AudioOut ao;
        AnalogRx rx(ao);
        if (rate == AnalogRx::kNarrowRate) rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(0);
        rx.setDemod(Demod::NFM, 10000);
        rx.setSquelch(-200);
        rx.setSignallingSink([&](const float* x, size_t n) { dec.feed(x, n); });
        seconds = d.size() / 2.0 / (rate ? rate : 1920000);
        for (size_t i = 0; i < d.size(); i += 65536) { rx.onSamples(d.data() + i, std::min<size_t>(65536, d.size() - i)); drain(); }
    } else {
        fprintf(stderr, "unknown kind %s\n", kind.c_str());
        return 2;
    }
    drain();
    printf("%.1f s, %ld Syncs, LSF mit CRC %ld, Stream-Rahmen %ld (Golay-Korrekturen %ld, Viterbi-Korrekturen %ld), verloren %ld\n", seconds, dec.syncs(), lsfOk,
           accepted, golay, conv, lostFrames);
    for (auto& e : ev) {
        if (e.kind == M17Decoder::Event::Update) continue;
        printf("  %s %s -> %s, Typ %s, CAN %d%s%s%s%s%s\n", e.kind == M17Decoder::Event::Start ? "Beginn" : "Ende  ", e.src.empty() ? "?" : e.src.c_str(),
               e.dst.empty() ? "?" : e.dst.c_str(), !e.lsf ? "?" : e.packet ? "Paket" : e.dataType == 2 ? "Sprache 3200" : e.dataType == 3 ? "Sprache+Daten 1600" : "Daten",
               e.can, e.encrypted ? ", verschlüsselt" : "", e.isSigned ? ", signiert" : "", e.inverted ? ", invertiert" : "",
               e.text.empty() ? "" : (", Text \"" + e.text + "\"").c_str(), e.originator.empty() ? "" : (", Urheber " + e.originator).c_str());
    }
    double peak = 0, energy = 0;
    long bad = 0, clicks = 0;
    for (size_t i = 0; i < pcm.size(); i++) {
        double v = pcm[i];
        if (!std::isfinite(v)) bad++;
        peak = std::max(peak, std::fabs(v));
        energy += v * v;
        if (i > 0 && std::abs((int)pcm[i] - (int)pcm[i - 1]) > 20000) clicks++;
    }
    printf("Sprache: Codec %d, %ld Rahmen (%.2f s), %ld verloren, Spitze %.0f, RMS %.0f, Sprünge > 20000: %ld\n", codec, voiceFrames, pcm.size() / 8000.0, lost, peak,
           pcm.empty() ? 0.0 : std::sqrt(energy / pcm.size()), clicks);
    if (ref) {
        auto r = readFile(ref);
        std::vector<int16_t> rs;
        for (size_t i = 0; i + 1 < r.size(); i += 2) rs.push_back((int16_t)(r[i] | r[i + 1] << 8));
        auto a = contour(rs), b = contour(pcm);
        // best alignment of the decoded speech against the input (codec and frame delay)
        double best = -2;
        int bestLag = 0;
        for (int lag = -50; lag <= 50; lag++) {
            double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
            int n = 0;
            for (size_t i = 0; i < a.size(); i++) {
                long j = (long)i + lag;
                if (j < 0 || j >= (long)b.size()) continue;
                sa += a[i]; sb += b[(size_t)j]; saa += a[i] * a[i]; sbb += b[(size_t)j] * b[(size_t)j]; sab += a[i] * b[(size_t)j];
                n++;
            }
            if (n < 50) continue;
            double c = (sab - sa * sb / n) / std::sqrt((saa - sa * sa / n) * (sbb - sb * sb / n));
            if (c > best) { best = c; bestLag = lag; }
        }
        printf("Energieverlauf (20 ms) gegen die eingespeiste Sprache: Korrelation %.3f bei %d ms Versatz\n", best, bestLag * 20);
    }
    if (framesOut) {
        FILE* f = fopen(framesOut, "wb");
        if (f) { fwrite(payloads.data(), 1, payloads.size(), f); fclose(f); }
    }
    if (out) writeWav(out, pcm, 8000);
    return 0;
}
