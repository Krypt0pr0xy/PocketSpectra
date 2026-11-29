// SPDX-License-Identifier: GPL-2.0-or-later
// Basic DSP building blocks, see dsp.h.
#include "dsp.h"
#include <algorithm>

const U8Lut kU8;

namespace dsp {

// Ideal lowpass (sinc) times a 4-term Blackman-Harris window (~92 dB sidelobes),
// normalised to unity gain at DC.
std::vector<float> lowpass(int taps, float cutoff, float fs) {
    std::vector<float> h(taps);
    const float fc = cutoff / fs;
    const float m = (taps - 1) / 2.0f;
    float sum = 0;
    for (int i = 0; i < taps; i++) {
        float x = i - m;
        float sinc = (std::fabs(x) < 1e-6f) ? 2 * fc : std::sin(2 * kPi * fc * x) / (kPi * x);
        float n = (float)i / (taps - 1);
        float w = 0.35875f - 0.48829f * std::cos(2 * kPi * n) + 0.14128f * std::cos(4 * kPi * n)
                  - 0.01168f * std::cos(6 * kPi * n);
        h[i] = sinc * w;
        sum += h[i];
    }
    for (auto& v : h) v /= sum;
    return h;
}

// ------------------------------------------------------------- DecimatorC
void DecimatorC::init(int decim, int taps, float cutoff, float fsIn) {
    decim_ = decim;
    h_ = lowpass(taps, cutoff, fsIn);
    len_ = taps;
    hist_.assign(2 * taps, cf(0, 0));
    pos_ = 0;
    phase_ = 0;
}

void DecimatorC::reset() {
    std::fill(hist_.begin(), hist_.end(), cf(0, 0));
    pos_ = 0;
    phase_ = 0;
}

// The history is stored twice in a row so the filter can read len_ samples without wrapping;
// the dot product is only computed for every decim_-th input sample.
size_t DecimatorC::process(const cf* in, size_t n, cf* out) {
    size_t o = 0;
    const float* h = h_.data();
    for (size_t i = 0; i < n; i++) {
        hist_[pos_] = in[i];
        hist_[pos_ + len_] = in[i];
        pos_ = (pos_ + 1 == len_) ? 0 : pos_ + 1;
        if (++phase_ >= decim_) {
            phase_ = 0;
            // hist_[pos_ .. pos_+len_-1] is oldest..newest
            const cf* x = &hist_[pos_];
            float re = 0, im = 0;
            for (int k = 0; k < len_; k++) {
                re += x[k].real() * h[k];
                im += x[k].imag() * h[k];
            }
            out[o++] = cf(re, im);
        }
    }
    return o;
}

// ------------------------------------------------------------- DecimatorR
void DecimatorR::init(int decim, int taps, float cutoff, float fsIn) {
    decim_ = decim;
    h_ = lowpass(taps, cutoff, fsIn);
    len_ = taps;
    hist_.assign(2 * taps, 0.f);
    pos_ = 0;
    phase_ = 0;
}

size_t DecimatorR::process(const float* in, size_t n, float* out) {
    size_t o = 0;
    const float* h = h_.data();
    for (size_t i = 0; i < n; i++) {
        hist_[pos_] = in[i];
        hist_[pos_ + len_] = in[i];
        pos_ = (pos_ + 1 == len_) ? 0 : pos_ + 1;
        if (++phase_ >= decim_) {
            phase_ = 0;
            const float* x = &hist_[pos_];
            float acc = 0;
            for (int k = 0; k < len_; k++) acc += x[k] * h[k];
            out[o++] = acc;
        }
    }
    return o;
}

// ------------------------------------------------------------- FirCC
void FirCC::init(const std::vector<cf>& taps) {
    // step() correlates oldest..newest with h_, so store the taps reversed to get a true convolution
    h_.assign(taps.rbegin(), taps.rend());
    len_ = (int)taps.size();
    real_ = std::all_of(h_.begin(), h_.end(), [](cf c) { return c.imag() == 0.f; });
    hr_.clear();
    for (cf c : h_) hr_.push_back(c.real());
    hist_.assign(2 * len_, cf(0, 0));
    pos_ = 0;
}

// One sample in, one out; complex multiply-accumulate over the history.
cf FirCC::step(cf x) {
    hist_[pos_] = x;
    hist_[pos_ + len_] = x;
    pos_ = (pos_ + 1 == len_) ? 0 : pos_ + 1;
    const cf* p = &hist_[pos_];
    float re = 0, im = 0;
    if (real_) {  // lowpass (AM, NFM, DSB, CW): real taps
        const float* h = hr_.data();
        for (int k = 0; k < len_; k++) {
            re += p[k].real() * h[k];
            im += p[k].imag() * h[k];
        }
        return cf(re, im);
    }
    for (int k = 0; k < len_; k++) {
        re += p[k].real() * h_[k].real() - p[k].imag() * h_[k].imag();
        im += p[k].real() * h_[k].imag() + p[k].imag() * h_[k].real();
    }
    return cf(re, im);
}

}  // namespace dsp
