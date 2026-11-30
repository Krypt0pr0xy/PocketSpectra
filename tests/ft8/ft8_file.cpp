// SPDX-License-Identifier: GPL-2.0-or-later
// Replays a recording of an FT8 or FT4 slot (WAV, mono, 16 bit, e.g. the samples that come
// with WSJT-X or ft8_lib) through the app's FT8 path and prints the decodes like WSJT-X:
// "HHMMSS SNR DT FREQ ~ TEXT". The file is taken to start on a slot boundary.
//   ft8_file [-ft4] [-radio] <file.wav>
// Default: audio -> 48 kHz -> Ft8Rx (resampler, slot collector, decoder). With -radio the audio
// is first put on a USB carrier at 1.92 MS/s and received with AnalogRx like from the stick.
#include "ft8_path.h"
#include <iterator>
#include <cstdint>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>

// PCM samples of a WAV file as floats, 0 Hz rate on error.
static std::vector<float> readWav(const char* path, int& rate) {
    rate = 0;
    std::ifstream f(path, std::ios::binary);
    std::vector<char> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<float> out;
    if (d.size() < 44 || memcmp(d.data(), "RIFF", 4) || memcmp(d.data() + 8, "WAVE", 4)) return out;
    int channels = 1, bits = 16;
    for (size_t p = 12; p + 8 <= d.size();) {
        uint32_t len;
        memcpy(&len, &d[p + 4], 4);
        if (!memcmp(&d[p], "fmt ", 4) && p + 24 <= d.size()) {
            uint16_t ch, b;
            uint32_t r;
            memcpy(&ch, &d[p + 10], 2);
            memcpy(&r, &d[p + 12], 4);
            memcpy(&b, &d[p + 22], 2);
            channels = ch; rate = (int)r; bits = b;
        } else if (!memcmp(&d[p], "data", 4)) {
            if (bits != 16 || channels < 1) { rate = 0; return out; }
            const size_t n = std::min<size_t>(len, d.size() - p - 8) / 2 / (size_t)channels;
            for (size_t i = 0; i < n; i++) {
                int16_t v;
                memcpy(&v, &d[p + 8 + i * 2 * (size_t)channels], 2);
                out.push_back(v / 32768.f);
            }
            return out;
        }
        p += 8 + len + (len & 1);
    }
    rate = 0;
    return out;
}

// Band-limited resampling to 48 kHz (windowed sinc, 16 zero crossings to each side).
static std::vector<float> to48k(const std::vector<float>& in, int rate) {
    std::vector<float> out((size_t)((double)in.size() * kBaseRate / rate));
    const double step = (double)rate / kBaseRate, cut = std::min(1.0, (double)kBaseRate / rate);
    for (size_t i = 0; i < out.size(); i++) {
        const double pos = i * step;
        const long c = (long)pos;
        double acc = 0;
        for (long k = c - 16; k <= c + 17; k++) {
            if (k < 0 || k >= (long)in.size()) continue;
            const double x = (pos - k) * cut;
            const double sinc = std::fabs(x) < 1e-9 ? 1 : std::sin(M_PI * x) / (M_PI * x);
            acc += in[(size_t)k] * sinc * cut * (0.5 + 0.5 * std::cos(M_PI * (pos - k) / 17.5));
        }
        out[i] = (float)acc;
    }
    return out;
}

// Real audio to the complex baseband of an upper sideband signal (Hilbert FIR, Blackman window).
static std::vector<cfl> analytic(const std::vector<float>& a) {
    const int L = 401;
    std::vector<float> h((size_t)L);
    for (int i = 0; i < L; i++) {
        const int n = i - L / 2;
        const double w = 0.42 - 0.5 * std::cos(2 * M_PI * i / (L - 1)) + 0.08 * std::cos(4 * M_PI * i / (L - 1));
        h[(size_t)i] = (n % 2) ? (float)(2.0 / (M_PI * n) * w) : 0.f;
    }
    std::vector<cfl> out(a.size());
    for (long t = 0; t < (long)a.size(); t++) {
        float q = 0;
        for (int i = 1; i < L; i += 2) {
            const long k = t - i + L / 2;
            if (k >= 0 && k < (long)a.size()) q += h[(size_t)i] * a[(size_t)k];
        }
        out[(size_t)t] = {a[(size_t)t], q};
    }
    return out;
}

int main(int argc, char** argv) {
    bool ft4 = false, radio = false;
    const char* path = nullptr;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-ft4")) ft4 = true;
        else if (!strcmp(argv[i], "-radio")) radio = true;
        else path = argv[i];
    }
    int rate = 0;
    std::vector<float> wav;
    if (path) wav = readWav(path, rate);
    if (rate < 8000 || wav.empty()) {
        fprintf(stderr, "usage: ft8_file [-ft4] [-radio] <mono 16 bit .wav>\n");
        return 2;
    }
    std::vector<float> audio = to48k(wav, rate);
    const size_t slotLen = (size_t)(ft4 ? 7.5 * kBaseRate : 15 * kBaseRate);
    audio.resize((audio.size() / slotLen + 1) * slotLen + kBaseRate / 2, 0.f);  // the last slot gets finished
    const int64_t t0 = 0;  // 00:00:00, slots count from the start of the file
    double worstMs = 0;
    auto print = [&](const Slot& s) {
        worstMs = std::max(worstMs, s.decodeMs);
        const long sec = (long)(s.startMs / 1000);
        for (const auto& m : s.msgs)
            printf("%02ld%02ld%02ld %3d %4.1f %4.0f ~  %s\n", sec / 3600 % 24, sec / 60 % 60, sec % 60, m.snr, m.dt, m.freq, m.text.c_str());
    };
    if (radio) {
        float peak = 1e-6f;
        for (float v : audio) peak = std::max(peak, std::fabs(v));
        std::vector<cfl> base = analytic(audio);
        for (auto& v : base) v *= 0.5f / peak;  // half of full scale at the stick
        RadioPath rp(ft4);
        rp.run(base, t0, print, false);  // the recording brings its own noise
    } else {
        Ft8Rx rx;
        rx.start(ft4);
        const size_t block = 2400;  // 50 ms, like the app's pump
        for (size_t p = 0; p + block <= audio.size(); p += block) {
            if (!rx.feed(audio.data() + p, block, t0 + (int64_t)((p + block) * 1000 / kBaseRate))) continue;
            Slot s;
            const auto c0 = std::chrono::steady_clock::now();
            s.startMs = rx.decode(s.msgs);
            s.decodeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
            print(s);
        }
    }
    fprintf(stderr, "decode: %.0f ms\n", worstMs);
    return 0;
}
