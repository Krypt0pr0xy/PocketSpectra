// SPDX-License-Identifier: GPL-2.0-or-later
// Spectral-subtraction noise reduction, see noise_reduction.h.
#include "noise_reduction.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr float kPi = 3.14159265358979f;

// In-place iterative radix-2 FFT (N is a power of two); inverse without the 1/N scaling.
template <size_t N>
void fft(std::array<std::complex<float>, N>& a, bool inverse) {
    for (size_t i = 1, j = 0; i < N; i++) {
        size_t bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= N; len <<= 1) {
        float ang = 2 * kPi / (float)len * (inverse ? 1.f : -1.f);
        std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < N; i += len) {
            std::complex<float> w(1, 0);
            for (size_t k = 0; k < len / 2; k++) {
                auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}
}  // namespace

NoiseReducer::NoiseReducer() {
    // periodic sqrt-Hann: analysis x synthesis = Hann, which sums to 1 at 50 % overlap
    for (int i = 0; i < N; i++) win_[i] = std::sqrt(0.5f - 0.5f * std::cos(2 * kPi * i / N));
    reset();
}

void NoiseReducer::setLevel(int level) {
    level = std::clamp(level, 0, 3);
    if (level == level_) return;
    // alpha: how strongly the estimated noise is subtracted; floor: least gain (-10/-16/-24 dB)
    static const float alphas[] = {0.f, 1.5f, 2.5f, 4.0f};
    static const float floors[] = {1.f, 0.32f, 0.16f, 0.063f};
    alpha_ = alphas[level];
    floor_ = floors[level];
    if (level_ == 0) reset();
    level_ = level;
}

void NoiseReducer::reset() {
    hist_.fill(0);
    ola_.fill(0);
    inHop_.fill(0);
    outHop_.fill(0);
    smooth_.fill(0);
    noise_.fill(0);
    gain_.fill(1);
    k_ = 0;
    frames_ = 0;
}

float NoiseReducer::step(float x) {
    if (level_ == 0) return x;
    inHop_[k_] = x;
    float y = outHop_[k_];
    if (++k_ == H) {
        k_ = 0;
        processFrame();
    }
    return y;
}

void NoiseReducer::processFrame() {
    std::copy(hist_.begin() + H, hist_.end(), hist_.begin());
    std::copy(inHop_.begin(), inHop_.end(), hist_.begin() + H);
    for (int i = 0; i < N; i++) fft_[i] = {hist_[i] * win_[i], 0.f};
    fft(fft_, false);

    // ~375 frames/s: the minimum may rise by about 50 % per second, so the noise estimate
    // follows a changing background within seconds but not a word or a carrier
    const float rise = 1.0011f;
    for (int b = 0; b <= N / 2; b++) {
        float p = std::norm(fft_[b]);
        smooth_[b] = frames_ == 0 ? p : 0.7f * smooth_[b] + 0.3f * p;
        if (frames_ < 20) {
            noise_[b] = frames_ == 0 ? smooth_[b] : std::min(noise_[b], smooth_[b]);  // start-up
        } else {
            noise_[b] = smooth_[b] < noise_[b] ? smooth_[b] : noise_[b] * rise;
        }
    }
    // A steady tone (CW, carrier) would slowly become "noise" in its bin. Noise is spread
    // smoothly over frequency, a tone is a narrow peak: the estimate of a bin may be at most
    // 3x the median of its neighbourhood (+-8 bins = +-1.5 kHz).
    std::array<float, 17> nb;
    for (int b = 0; b <= N / 2; b++) {
        int lo = std::max(0, b - 8), hi = std::min(N / 2, b + 8), n = 0;
        for (int j = lo; j <= hi; j++) nb[n++] = noise_[j];
        std::nth_element(nb.begin(), nb.begin() + n / 2, nb.begin() + n);
        limited_[b] = std::min(noise_[b], 3.f * nb[n / 2]);
    }
    for (int b = 0; b <= N / 2; b++) {
        float g = 1.f - alpha_ * limited_[b] / (smooth_[b] + 1e-12f);
        g = std::max(g, floor_);
        gain_[b] = 0.6f * gain_[b] + 0.4f * g;  // against musical noise
    }
    frames_++;
    for (int b = 0; b <= N / 2; b++) {
        fft_[b] *= gain_[b];
        if (b > 0 && b < N / 2) fft_[N - b] = std::conj(fft_[b]);  // keep the signal real
    }
    fft(fft_, true);
    for (int i = 0; i < N; i++) ola_[i] += fft_[i].real() / N * win_[i];
    std::copy(ola_.begin(), ola_.begin() + H, outHop_.begin());
    std::copy(ola_.begin() + H, ola_.end(), ola_.begin());
    std::fill(ola_.begin() + H, ola_.end(), 0.f);
}
