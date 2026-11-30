// SPDX-License-Identifier: GPL-2.0-or-later
// Replays a recording of Morse code (WAV: PCM 16 bit or float 32 bit, any rate, first channel)
// and prints what the decoder writes; with a text file the character errors against it.
//   cw_file recording.wav [--direct] [--pitch Hz] [--snr dB] [--text file.txt]
// Default: the tone of the recording is put on a carrier (audio times a complex oscillator at
// minus the tone frequency: the tone lands on the tuned frequency, its mirror 2 x pitch below,
// outside the CW filter) and received by AnalogRx in CW mode with the decoder, in the noise of
// the test path at [--snr] in 500 Hz (default 30). --direct feeds the audio to a CwDecoder at
// the tone frequency instead. The tone is searched between 300 and 1200 Hz unless --pitch is given.
// This is not reception from the air: a recording made from a receiver's loudspeaker output has
// been through that receiver's filter and AGC, and a studio file has no fading and no interference.
#include "cw_path.h"
#include <cstdio>
#include <fstream>
#include <sstream>

static bool readWav(const char* path, std::vector<float>& out, int& rate) {
    std::ifstream f(path, std::ios::binary);
    std::vector<char> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 44 || memcmp(d.data(), "RIFF", 4) || memcmp(d.data() + 8, "WAVE", 4)) return false;
    int fmt = 0, ch = 0, bits = 0;
    for (size_t at = 12; at + 8 <= d.size();) {
        uint32_t len;
        memcpy(&len, &d[at + 4], 4);
        const char* body = &d[at + 8];
        if (at + 8 + len > d.size()) len = (uint32_t)(d.size() - at - 8);
        if (!memcmp(&d[at], "fmt ", 4) && len >= 16) {
            uint16_t v;
            memcpy(&v, body, 2), fmt = v;
            memcpy(&v, body + 2, 2), ch = v;
            memcpy(&rate, body + 4, 4);
            memcpy(&v, body + 14, 2), bits = v;
            if (fmt == 0xFFFE && len >= 26) memcpy(&v, body + 24, 2), fmt = v;  // extensible: sub-format
        } else if (!memcmp(&d[at], "data", 4)) {
            if (ch < 1 || !((fmt == 1 && bits == 16) || (fmt == 3 && bits == 32))) return false;
            const size_t frame = (size_t)ch * bits / 8;
            for (size_t i = 0; i + frame <= len; i += frame) {
                if (fmt == 1) {
                    int16_t v;
                    memcpy(&v, body + i, 2);
                    out.push_back(v / 32768.f);
                } else {
                    float v;
                    memcpy(&v, body + i, 4);
                    out.push_back(v);
                }
            }
            return rate > 0;
        }
        at += 8 + len + (len & 1);
    }
    return false;
}

// Strongest tone between 300 and 1200 Hz in the first minutes (5 Hz steps over 0.2 s blocks).
static double findPitch(const std::vector<float>& a) {
    const size_t block = kBaseRate / 5, n = std::min<size_t>(a.size(), 180 * (size_t)kBaseRate) / block;
    double best = 700, bestP = -1;
    for (double f = 300; f <= 1200; f += 5) {
        const double w = 2 * M_PI * f / kBaseRate, c = 2 * std::cos(w);
        double p = 0;
        for (size_t b = 0; b < n; b++) {
            double s1 = 0, s2 = 0;
            for (size_t i = 0; i < block; i++) {
                const double s = a[b * block + i] + c * s1 - s2;
                s2 = s1;
                s1 = s;
            }
            p += s1 * s1 + s2 * s2 - c * s1 * s2;
        }
        if (p > bestP) bestP = p, best = f;
    }
    return best;
}

// Upper case, only what the decoder can write, = + ( as the prosigns they are sent as, single spaces.
static std::string normal(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); i++) {
        char c = (char)toupper((unsigned char)in[i]);
        std::string sym(1, c);
        if (c == '<' && in.find('>', i) != std::string::npos) {
            const size_t e = in.find('>', i);
            sym = in.substr(i, e - i + 1);
            for (char& x : sym) x = (char)toupper((unsigned char)x);
            i = e;
        } else if (c == '=') sym = "<BT>";
        else if (c == '+') sym = "<AR>";
        else if (c == '(') sym = "<KN>";
        else if (c == '*') sym = "*";
        else if (isspace((unsigned char)c)) sym = " ";
        if (sym == " ") {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else if (sym == "*" || morse(sym)) out += sym;
    }
    return trimmed(out);
}

// Errors of the best place of [want] inside [got]: what the recording says before and after the text is free.
static int errorsWithin(const std::string& want, const std::string& got) {
    std::vector<int> row(got.size() + 1, 0);
    for (size_t i = 1; i <= want.size(); i++) {
        int diag = row[0];
        row[0] = (int)i;
        for (size_t j = 1; j <= got.size(); j++) {
            const int up = row[j];
            row[j] = std::min({up + 1, row[j - 1] + 1, diag + (want[i - 1] != got[j - 1])});
            diag = up;
        }
    }
    return *std::min_element(row.begin(), row.end());
}

int main(int argc, char** argv) {
    const char* wav = nullptr;
    const char* textFile = nullptr;
    bool direct = false;
    double pitch = 0, snr = 30;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--direct") direct = true;
        else if (a == "--pitch" && i + 1 < argc) pitch = atof(argv[++i]);
        else if (a == "--snr" && i + 1 < argc) snr = atof(argv[++i]);
        else if (a == "--text" && i + 1 < argc) textFile = argv[++i];
        else wav = argv[i];
    }
    std::vector<float> in;
    int rate = 0;
    if (!wav || !readWav(wav, in, rate)) {
        fprintf(stderr, "usage: cw_file recording.wav [--direct] [--pitch Hz] [--snr dB] [--text file.txt]\n");
        return 2;
    }
    // to 48 kHz (linear: the tone is far below half of either rate)
    std::vector<float> a((size_t)((double)in.size() * kBaseRate / rate));
    for (size_t i = 0; i < a.size(); i++) {
        const double t = (double)i * rate / kBaseRate;
        const size_t k = (size_t)t;
        a[i] = k + 1 < in.size() ? in[k] + (float)(t - k) * (in[k + 1] - in[k]) : in.back();
    }
    if (pitch <= 0) pitch = findPitch(a);
    float peak = 1e-9f;
    for (float v : a) peak = std::max(peak, std::fabs(v));

    std::string got;
    int wpm = 0;
    if (direct) {
        CwDecoder dec((float)pitch);
        for (size_t i = 0; i < a.size(); i += 4800) {
            dec.feed(a.data() + i, std::min<size_t>(4800, a.size() - i));
            got += dec.poll();
            if (dec.wpm()) wpm = dec.wpm();
        }
        std::vector<float> quiet(3 * kBaseRate, 0.f);
        dec.feed(quiet.data(), quiet.size());
        got += dec.poll();
    } else {
        RadioPath p;
        const float gain = 2 * (float)p.amp(snr) / peak;  // a real tone of amplitude 1 is a carrier of 1/2
        const cfl rot = std::polar(1.f, (float)(-2 * M_PI * pitch / kBaseRate));
        cfl osc(1, 0);
        std::vector<cfl> base;
        for (size_t i = 0; i < a.size(); i += 10 * (size_t)kBaseRate) {
            base.clear();
            for (size_t k = i; k < std::min(a.size(), i + 10 * (size_t)kBaseRate + 1); k++) {
                base.push_back(gain * a[k] * osc);
                if (k < i + 10 * (size_t)kBaseRate) osc *= rot;
            }
            osc /= std::abs(osc);
            p.run(base);
            if (p.rx.cw.wpm()) wpm = p.rx.cw.wpm();
        }
        p.run(std::vector<cfl>(3 * kBaseRate));
        got = p.text;
    }
    printf("%s: %.0f s, Ton %.0f Hz, %s, zuletzt %d WPM\n%s\n", wav, a.size() / (double)kBaseRate, pitch,
           direct ? "direkt in den Decoder" : "über AnalogRx (CW)", wpm, got.c_str());
    if (textFile) {
        std::ifstream f(textFile);
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string want = normal(ss.str()), have = normal(got);
        const int err = errorsWithin(want, have);
        printf("Text: %zu Zeichen, %d Fehler = %.1f %% Zeichenfehler\n", want.size(), err, want.empty() ? 0.0 : 100.0 * err / want.size());
    }
    return 0;
}
