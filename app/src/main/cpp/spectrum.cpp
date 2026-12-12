// SPDX-License-Identifier: GPL-2.0-or-later
// Spectrum (FFT) for the waterfall display, see spectrum.h.
#include "spectrum.h"
#include "dsp.h"
// welle.io's KISS FFT, whose unprefixed symbols are linked; Codec 2 exports a directory with a
// kiss_fft.h of its own, so the bare name would depend on the order of the include paths
#include "libs/kiss_fft/kiss_fft.h"
#include "spur_filter.h"

// The spectrum does not transform every sample: at 2.4 MS/s that would be ~2300 FFTs per second.
// It takes one 1024-sample frame, skips hopSkip_ samples, and averages kAvg FFTs per frame shown.
static constexpr int kAvg = 3;      // FFTs averaged per published frame
static constexpr int kFps = 25;     // published frames per second

// Hann window, normalised so the dB scale is independent of the FFT size.
Spectrum::Spectrum() {
    cfg_ = kiss_fft_alloc(N, 0, nullptr, nullptr);
    window_.resize(N);
    float sum = 0;
    for (int i = 0; i < N; i++) {
        window_[i] = 0.5f - 0.5f * std::cos(2 * dsp::kPi * i / (N - 1));
        sum += window_[i];
    }
    for (auto& w : window_) w /= sum;  // normalize so a full-scale tone is ~0 dBFS
    frame_.resize(N);
    fftOut_.resize(N);
    acc_.assign(N, 0.f);
    front_.assign(N, -120.f);
    back_.assign(N, -120.f);
    scanFront_.assign(N, -120.f);
    scanBack_.assign(N, -120.f);
    setSampleRate(1920000);
}

Spectrum::~Spectrum() { kiss_fft_free(cfg_); }

void Spectrum::setSampleRate(uint32_t fs) {
    std::lock_guard<std::mutex> l(mtx_);
    // samples to skip between FFT frames so we compute roughly kFps*kAvg FFTs per second
    fs_ = fs;
    long perFft = (long)fs / (kFps * kAvg);
    hopSkip_ = (int)std::max<long>(0, perFft - N);
    fill_ = 0;
    skip_ = 0;
    accCount_ = 0;
    std::fill(acc_.begin(), acc_.end(), 0.f);
}

void Spectrum::flush(int skipSamples, int64_t centerHz) {
    pendingTag_.store(centerHz);
    flushReq_.store(skipSamples);
}

uint32_t Spectrum::peek(float* out) {
    std::lock_guard<std::mutex> l(mtx_);
    std::memcpy(out, scanFront_.data(), N * sizeof(float));
    return frameId_;
}

// Called by the processing thread for every chunk; collects frames and runs compute().
void Spectrum::feed(const uint8_t* cu8, size_t nBytes) {
    size_t n = nBytes / 2;
    size_t i = 0;
    int fr = flushReq_.exchange(-1);
    if (fr >= 0) {  // applied on the processing thread, so no locking of the accumulators needed
        fill_ = 0;
        accCount_ = 0;
        std::fill(acc_.begin(), acc_.end(), 0.f);
        skip_ = fr;
        curTag_ = pendingTag_.load();
    }
    while (i < n) {
        if (skip_ > 0) {
            size_t s = std::min<size_t>(skip_, n - i);
            skip_ -= (int)s;
            i += s;
            continue;
        }
        size_t take = std::min<size_t>(N - fill_, n - i);
        cu8ToComplex(cu8 + 2 * i, &frame_[fill_], take);
        fill_ += (int)take;
        i += take;
        if (fill_ == N) {
            compute();
            fill_ = 0;
            skip_ = hopSkip_;
        }
    }
}

// FFT of one windowed frame, accumulate power; every kAvg frames publish dB values (fftshifted).
void Spectrum::compute() {
    for (int i = 0; i < N; i++) frame_[i] *= window_[i];
    kiss_fft(cfg_, reinterpret_cast<kiss_fft_cpx*>(frame_.data()), reinterpret_cast<kiss_fft_cpx*>(fftOut_.data()));
    for (int i = 0; i < N; i++) acc_[i] += std::norm(fftOut_[i]);
    if (++accCount_ < kAvg) return;

    const float scale = 1.0f / accCount_;
    for (int i = 0; i < N; i++) {
        int src = (i + N / 2) % N;  // fftshift
        back_[i] = 10.f * std::log10(acc_[src] * scale + 1e-12f);
    }
    // the spur detector runs without mtx_: getSpectrum()/peekSpectrum() from Kotlin must not wait for it
    if (spurs_) {
        spurs_->feed(back_.data(), N, curTag_, fs_);
        spurs_->hide(back_.data(), N, curTag_, fs_);
    }
    // hide the DC spike of the RTL2832 by interpolating the centre bins
    back_[N / 2] = 0.5f * (back_[N / 2 - 2] + back_[N / 2 + 2]);
    back_[N / 2 - 1] = 0.75f * back_[N / 2 - 2] + 0.25f * back_[N / 2 + 2];
    back_[N / 2 + 1] = 0.25f * back_[N / 2 - 2] + 0.75f * back_[N / 2 + 2];
    // the scanner's spectrum: every listed line taken out, so an interference line cannot make the
    // scanner stop (or be learnt as a carrier); the waterfall above keeps what is only listed
    scanBack_ = back_;
    if (spurs_) spurs_->hide(scanBack_.data(), N, curTag_, fs_, true);
    std::lock_guard<std::mutex> l(mtx_);
    front_.swap(back_);
    scanFront_.swap(scanBack_);
    std::fill(acc_.begin(), acc_.end(), 0.f);
    accCount_ = 0;
    fresh_ = true;
    frontTag_ = curTag_;
    frameId_++;
}

bool Spectrum::get(float* out) {
    std::lock_guard<std::mutex> l(mtx_);
    std::memcpy(out, front_.data(), N * sizeof(float));
    bool f = fresh_;
    fresh_ = false;
    gotTag_ = frontTag_;
    return f;
}
