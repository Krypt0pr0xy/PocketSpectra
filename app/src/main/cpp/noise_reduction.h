// SPDX-License-Identifier: GPL-2.0-or-later
// Noise reduction for the narrowband audio (NFM, AM, SSB, CW) at 48 kHz.
//
// Spectral subtraction in short overlapping frames (256 samples = 5.3 ms, 50 % overlap,
// sqrt-Hann window for analysis and synthesis, so the frames add up again without ripple):
//   - the noise level of every frequency bin is tracked as the slowly rising minimum of the
//     smoothed power (speech comes and goes, the noise floor stays), limited to a few times the
//     level of the neighbouring bins so a steady tone (CW, carrier) is not taken for noise,
//   - each bin is attenuated by how far it stands above that noise level (Wiener-like gain with
//     a floor, so some background stays and the sound does not get "watery"),
//   - the gains are smoothed over time against "musical noise" (tinkling residual tones).
// Latency is one frame (256 samples, 5.3 ms).
#pragma once
#include <array>
#include <complex>
#include <cstddef>

class NoiseReducer {
public:
    static constexpr int N = 256;
    static constexpr int H = N / 2;

    NoiseReducer();
    // 0 off, 1 light, 2 medium, 3 strong
    void setLevel(int level);
    int level() const { return level_; }
    void reset();
    // One audio sample in, one (delayed) sample out. Off: passes x through unchanged.
    float step(float x);

private:
    void processFrame();

    int level_ = 0;
    float alpha_ = 0, floor_ = 1;
    std::array<float, N> win_{}, hist_{}, ola_{};
    std::array<float, H> inHop_{}, outHop_{};
    std::array<float, N / 2 + 1> smooth_{}, noise_{}, limited_{}, gain_{};
    std::array<std::complex<float>, N> fft_{};
    int k_ = 0;
    int frames_ = 0;
};
