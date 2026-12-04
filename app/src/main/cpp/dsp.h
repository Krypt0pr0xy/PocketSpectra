// SPDX-License-Identifier: GPL-2.0-or-later
// Basic DSP building blocks shared by all receivers: FIR design, decimators, NCO mixer,
// fast atan2 for FM, deemphasis and DC blocker.
#pragma once
#include "common.h"
#include <cmath>

namespace dsp {

constexpr float kPi = 3.14159265358979f;

// Windowed-sinc lowpass (Blackman-Harris). cutoff and fs in Hz.
std::vector<float> lowpass(int taps, float cutoff, float fs);

// Decimating FIR filter for complex samples. Only computes the kept outputs.
class DecimatorC {
public:
    void init(int decim, int taps, float cutoff, float fsIn);
    // returns number of output samples written to out
    size_t process(const cf* in, size_t n, cf* out);
    void reset();
    // Empties the history but keeps the decimation phase (a copy then puts out its samples at
    // the same instants as the original).
    void clearHistory() { std::fill(hist_.begin(), hist_.end(), cf(0, 0)); }
private:
    int decim_ = 1, phase_ = 0;
    std::vector<float> h_;
    std::vector<cf> hist_;  // circular history, duplicated for linear access
    int pos_ = 0, len_ = 0;
};

// Decimating FIR filter for real samples.
class DecimatorR {
public:
    void init(int decim, int taps, float cutoff, float fsIn);
    size_t process(const float* in, size_t n, float* out);
private:
    int decim_ = 1, phase_ = 0;
    std::vector<float> h_;
    std::vector<float> hist_;
    int pos_ = 0, len_ = 0;
};

// Non-decimating complex FIR with complex taps (used for SSB/CW sideband filters).
class FirCC {
public:
    void init(const std::vector<cf>& taps);
    cf step(cf x);
private:
    std::vector<cf> h_, hist_;
    std::vector<float> hr_;  // real taps (all imaginary parts 0): half the multiplications
    bool real_ = false;
    int pos_ = 0, len_ = 0;
};

// Numerically controlled oscillator / mixer.
class Nco {
public:
    void setFreq(double hz, double fs) {
        double w = 2.0 * M_PI * hz / fs;
        step_ = cf((float)std::cos(w), (float)std::sin(w));
    }
    void mix(cf* buf, size_t n) {
        cf p = phase_;
        for (size_t i = 0; i < n; i++) {
            buf[i] *= p;
            p *= step_;
        }
        // renormalize to avoid amplitude drift
        phase_ = p / std::abs(p);
    }
private:
    cf phase_{1.f, 0.f}, step_{1.f, 0.f};
};

// Polynomial approximation of atan2(y, x); used for FM demodulation (phase difference per sample).
inline float fastAtan2(float y, float x) {
    // max error ~0.005 rad, plenty for FM demodulation
    const float ax = std::fabs(x), ay = std::fabs(y);
    if (ax < 1e-20f && ay < 1e-20f) return 0.f;
    float a = std::min(ax, ay) / std::max(ax, ay);
    float s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = 1.57079637f - r;
    if (x < 0) r = 3.14159274f - r;
    if (y < 0) r = -r;
    return r;
}

// One-pole IIR deemphasis filter.
class Deemphasis {
public:
    void init(float tauSec, float fs) { a_ = std::exp(-1.0f / (tauSec * fs)); y_ = 0; }
    float step(float x) { y_ = x + a_ * (y_ - x); return y_; }
private:
    float a_ = 0, y_ = 0;
};

// Simple DC blocker
class DcBlock {
public:
    float step(float x) { float y = x - x1_ + 0.995f * y1_; x1_ = x; y1_ = y; return y; }
private:
    float x1_ = 0, y1_ = 0;
};

}  // namespace dsp
