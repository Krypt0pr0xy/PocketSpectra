// Noise reduction host test: a tone in white noise must come out with clearly better SNR, a clean
// tone must pass almost unchanged, level 0 must be bit-exact.
#include "noise_reduction.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

// SNR of y against the clean reference, after finding the processing delay; last 3 s only
static double snrDb(const std::vector<float>& ref, const std::vector<float>& y, double* refLossDb = nullptr) {
    size_t s = y.size() - 48000 * 3;
    int best = 0;
    double bestC = -1e30;
    for (int d = 0; d <= 512; d++) {
        double c = 0;
        for (size_t i = s; i < s + 48000; i++) c += ref[i - d] * y[i];
        if (c > bestC) { bestC = c, best = d; }
    }
    double ps = 0, pe = 0, py = 0;
    for (size_t i = s; i < y.size(); i++) {
        double r = ref[i - best];
        ps += r * r;
        pe += (y[i] - r) * (y[i] - r);
        py += y[i] * y[i];
    }
    if (refLossDb) *refLossDb = 10 * log10(py / ps);
    return 10 * log10(ps / pe);
}

int main() {
    std::mt19937 rng(1);
    std::normal_distribution<float> g(0, 1);
    const int len = 48000 * 6;
    std::vector<float> clean(len), noisy(len);
    for (int i = 0; i < len; i++) {
        // tone switched on and off like speech (1 s on, 0.5 s off)
        float env = (i % 72000) < 48000 ? 1.f : 0.f;
        clean[i] = 0.3f * env * sinf(2 * M_PI * 1000 * i / 48000.0);
        noisy[i] = clean[i] + 0.08f * g(rng);
    }
    double snr0 = snrDb(clean, noisy);
    printf("     input SNR %.1f dB\n", snr0);
    for (int lvl = 0; lvl <= 3; lvl++) {
        NoiseReducer nr;
        nr.setLevel(lvl);
        std::vector<float> y(len);
        bool exact = true;
        for (int i = 0; i < len; i++) {
            y[i] = nr.step(noisy[i]);
            if (lvl == 0 && y[i] != noisy[i]) exact = false;
        }
        double snr = snrDb(clean, y);
        if (lvl == 0) CHECK(exact, "level 0 passes the audio unchanged");
        else CHECK(snr - snr0 > 1.5 * lvl, "level %d: SNR %.1f dB (+%.1f dB)", lvl, snr, snr - snr0);
    }
    // steady clean tone (CW): must not be taken for noise
    for (int lvl = 1; lvl <= 3; lvl++) {
        NoiseReducer nr;
        nr.setLevel(lvl);
        std::vector<float> tone(len), y(len);
        for (int i = 0; i < len; i++) tone[i] = 0.3f * sinf(2 * M_PI * 700 * i / 48000.0);
        for (int i = 0; i < len; i++) y[i] = nr.step(tone[i]);
        double loss;
        double snr = snrDb(tone, y, &loss);
        CHECK(fabs(loss) < 1.0 && snr > 20, "level %d: steady tone keeps its level (%.2f dB, distortion -%.0f dB)", lvl, loss, snr);
    }
    printf(fails ? "NR TEST FAILED (%d)\n" : "nr: all checks passed\n", fails);
    return fails ? 1 : 0;
}
