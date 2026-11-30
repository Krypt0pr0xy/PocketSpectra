// SPDX-License-Identifier: GPL-2.0-or-later
// Shared by cw_test.cpp and cw_file.cpp: a Morse keyer (own code table, speed, shaped edges,
// timing jitter, stretched spacing) and the app's receive path: keyed carrier at 1.92 MS/s ->
// AnalogRx (CW) -> CwDecoder.
#pragma once
#include "analog_rx.h"
#include <cmath>
#include <complex>
#include <cstring>
#include <random>
#include <string>
#include <vector>

typedef std::complex<float> cfl;
constexpr int kBaseRate = 48000;

// The keyer's own table (not the decoder's): character or prosign -> dots and dashes.
inline const char* morse(const std::string& sym) {
    static const char* const t[][2] = {
        {"A", ".-"}, {"B", "-..."}, {"C", "-.-."}, {"D", "-.."}, {"E", "."}, {"F", "..-."}, {"G", "--."}, {"H", "...."},
        {"I", ".."}, {"J", ".---"}, {"K", "-.-"}, {"L", ".-.."}, {"M", "--"}, {"N", "-."}, {"O", "---"}, {"P", ".--."},
        {"Q", "--.-"}, {"R", ".-."}, {"S", "..."}, {"T", "-"}, {"U", "..-"}, {"V", "...-"}, {"W", ".--"}, {"X", "-..-"},
        {"Y", "-.--"}, {"Z", "--.."}, {"0", "-----"}, {"1", ".----"}, {"2", "..---"}, {"3", "...--"}, {"4", "....-"},
        {"5", "....."}, {"6", "-...."}, {"7", "--..."}, {"8", "---.."}, {"9", "----."}, {".", ".-.-.-"}, {",", "--..--"},
        {"?", "..--.."}, {"'", ".----."}, {"!", "-.-.--"}, {"/", "-..-."}, {")", "-.--.-"}, {":", "---..."},
        {";", "-.-.-."}, {"-", "-....-"}, {"_", "..--.-"}, {"\"", ".-..-."}, {"@", ".--.-."},
        {"=", "-...-"}, {"+", ".-.-."}, {"(", "-.--."},  // the same signs as <BT> <AR> <KN>
        {"<AR>", ".-.-."}, {"<SK>", "...-.-"}, {"<BT>", "-...-"}, {"<KN>", "-.--."}, {"<AS>", ".-..."}, {"<KA>", "-.-.-"},
    };
    for (auto& e : t)
        if (sym == e[0]) return e[1];
    return nullptr;
}

struct Keying {
    double wpm = 20;
    double gapWpm = 0;     // > 0: gaps between characters and words as at this lower speed (Farnsworth)
    double edgeMs = 5;     // raised-cosine rise and fall
    double jitter = 0;     // every element and gap is up to this share longer or shorter
};

// Appends the key envelope (0..1, 48 kHz) of [text] to [env]; prosigns are written "<AR>".
inline void key(std::vector<float>& env, const std::string& text, const Keying& k, std::mt19937& rng) {
    const double unit = 1.2 / k.wpm * kBaseRate;  // samples
    // Farnsworth: the 19 gap units of the 50-unit word "PARIS" take up the rest of the time
    const double gapUnit = k.gapWpm > 0 ? (60.0 / k.gapWpm * kBaseRate - 31 * unit) / 19 : unit;
    std::uniform_real_distribution<double> jit(1 - k.jitter, 1 + k.jitter);
    const double edge = k.edgeMs / 1000 * kBaseRate;
    auto mark = [&](double units) {
        const long n = std::lround(units * unit * jit(rng));
        for (long i = 0; i < n; i++) {
            const double a = std::min<double>(i, n - 1 - i) + 0.5;
            env.push_back(a < edge ? (float)(0.5 - 0.5 * std::cos(M_PI * a / edge)) : 1.f);
        }
    };
    auto gap = [&](double samples) { env.insert(env.end(), (size_t)std::lround(samples * jit(rng)), 0.f); };
    bool first = true;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == ' ') {
            gap(7 * gapUnit);
            first = true;
            continue;
        }
        std::string sym(1, text[i]);
        if (text[i] == '<') {
            const size_t e = text.find('>', i);
            sym = text.substr(i, e - i + 1);
            i = e;
        }
        const char* code = morse(sym);
        if (!code) continue;
        if (!first) gap(3 * gapUnit);
        first = false;
        for (const char* c = code; *c; c++) {
            if (c != code) gap(unit);
            mark(*c == '-' ? 3 : 1);
        }
    }
}

// The receive path of the app, fed with a complex baseband (48 kHz, 0 Hz = tuned frequency).
// [narrow]: at the reduced input rate of 240 kS/s (an eighth of the samples, for the long runs).
struct RadioPath {
    const double fs, off;
    static constexpr double kSigma = 0.1;  // noise per I and Q, full scale 1 (12.7 LSB)
    AudioOut ao;
    AnalogRx rx{ao};
    std::mt19937 rng{11};
    std::vector<float> gauss;
    double carrier = 0;
    std::string text;

    explicit RadioPath(int bandwidth = 500, bool narrow = false)
        : fs(narrow ? AnalogRx::kNarrowRate : AnalogRx::kInputRate), off(narrow ? 50000 : 200000) {
        rx.setInputRate((int)fs);
        rx.setOffset(off);
        rx.setDemod(Demod::CW, bandwidth);
        rx.setSquelch(-200);
        rx.setCwDecoder(true);
        std::normal_distribution<float> nd(0.f, (float)kSigma);
        gauss.resize(1 << 16);
        for (float& g : gauss) g = nd(rng);
    }

    // Amplitude of a carrier with [snrDb] in 500 Hz against the noise of this path.
    double amp(double snrDb) const { return std::sqrt(std::pow(10.0, snrDb / 10) * 2 * kSigma * kSigma * 500 / fs); }

    // Receives [base] and adds what the decoder wrote to [text].
    void run(const std::vector<cfl>& base) {
        const int up = (int)(fs / kBaseRate);  // x40 or x5, linear interpolation: its images are far outside the channel
        const cfl rot = std::polar(1.f, (float)(2 * M_PI * off / fs));
        cfl osc = std::polar(1.f, (float)carrier);
        std::vector<uint8_t> buf;
        buf.reserve(65536 + 2 * up);
        for (size_t k = 0; k + 1 < base.size(); k++) {
            const cfl d = (base[k + 1] - base[k]) / (float)up;
            cfl a = base[k];
            for (int u = 0; u < up; u++, a += d) {
                const cfl iq = a * osc;
                osc *= rot;
                const uint32_t r = rng();
                buf.push_back((uint8_t)std::clamp(std::lround(127.5f + 127 * (iq.real() + gauss[r & 0xffff])), 0L, 255L));
                buf.push_back((uint8_t)std::clamp(std::lround(127.5f + 127 * (iq.imag() + gauss[r >> 16])), 0L, 255L));
            }
            osc /= std::abs(osc);
            if (buf.size() >= 65536 || k + 2 == base.size()) {
                rx.onSamples(buf.data(), buf.size());
                buf.clear();
                ao.L.clear();
                ao.R.clear();
                text += rx.cw.poll();
            }
        }
        carrier = std::arg(osc);
    }
};

// Keyed carrier of amplitude [a], [offHz] beside the tuned frequency; a second of silence before, three after.
inline std::vector<cfl> carrierOf(const std::vector<float>& env, double a, double offHz = 0) {
    std::vector<cfl> base(env.size() + 4 * kBaseRate);
    for (size_t i = 0; i < env.size(); i++)
        base[i + kBaseRate] = std::polar((float)(a * env[i]), (float)std::fmod(2 * M_PI * offHz * i / kBaseRate, 2 * M_PI));
    return base;
}

// Characters to insert, delete or replace to turn [got] into [want] (Levenshtein).
inline int editDistance(const std::string& want, const std::string& got) {
    std::vector<int> row(got.size() + 1);
    for (size_t j = 0; j <= got.size(); j++) row[j] = (int)j;
    for (size_t i = 1; i <= want.size(); i++) {
        int diag = row[0];
        row[0] = (int)i;
        for (size_t j = 1; j <= got.size(); j++) {
            const int up = row[j];
            row[j] = std::min({up + 1, row[j - 1] + 1, diag + (want[i - 1] != got[j - 1])});
            diag = up;
        }
    }
    return row[got.size()];
}

inline std::string trimmed(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(0, 1);
    return s;
}
