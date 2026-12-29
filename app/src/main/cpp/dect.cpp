// SPDX-License-Identifier: GPL-2.0-or-later
// DECT band occupancy from burst energy only; see dect.h.
#include "dect.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
double besselI0(double x) {
    double s = 1, t = 1;
    for (int k = 1; k < 40; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; }
    return s;
}
constexpr float kFullScale = 127.5f * 127.5f;
}  // namespace

DectRx::DectRx() {
    // Kaiser low-pass at kInputRate: flat to 560 kHz, kChannelStopDb from 1.128 MHz on (the other
    // carrier of the window sits at 1.728 MHz after the mixing, its edge about 0.6 MHz below that)
    const double pass = 560e3 / kInputRate, stop = 1128e3 / kInputRate;
    const double a = kChannelStopDb + 2, beta = 0.1102 * (a - 8.7);
    int n = (int)std::ceil((a - 7.95) / (2.285 * 2 * M_PI * (stop - pass))) + 1;
    n |= 1;
    const double fc = 0.5 * (pass + stop), mid = 0.5 * (n - 1);
    h_.resize((size_t)n);
    double sum = 0;
    for (int i = 0; i < n; i++) {
        const double t = i - mid, r = t / mid;
        const double s = t == 0 ? 2 * fc : std::sin(2 * M_PI * fc * t) / (M_PI * t);
        const double w = besselI0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / besselI0(beta);
        h_[(size_t)i] = (float)(s * w);
        sum += s * w;
    }
    for (auto& v : h_) v = (float)(v / sum);
    clearWindow();
}

void DectRx::clearWindow() {
    n_ = 0;
    for (auto& p : p_) {
        p.hr.assign(2 * h_.size(), 0.f);
        p.hi.assign(2 * h_.size(), 0.f);
        p.pos = 0;
        p.binSum = 0;
        p.binN = 0;
        p.frame.clear();
        p.frame.reserve(kBinsPerFrame);
        p.inRun = p.runFromStart = false;
        p.runBins = 0;
        p.frameSlots = 0;
        p.first = true;
    }
}

void DectRx::reset() {
    std::lock_guard<std::mutex> l(mtx_);
    st_ = Stats();
    window_ = -1;
    skip_ = 0;
    clearWindow();
}

void DectRx::retuned(int64_t hz, size_t skipBytes) {
    std::lock_guard<std::mutex> l(mtx_);
    if (window_ >= 0) st_.dwells++;
    window_ = -1;
    for (int w = 0; w < kWindows; w++)
        if (std::llabs(hz - windowHz(w)) < 1000) window_ = w;
    st_.window = window_;
    skip_ = skipBytes;
    clearWindow();
}

DectRx::Stats DectRx::stats() const {
    std::lock_guard<std::mutex> l(mtx_);
    return st_;
}

// A frame of bins of path k is complete: its floor, its busy bins and bursts.
void DectRx::endFrame(int k) {
    Path& p = p_[k];
    Carrier& c = st_.c[2 * window_ + k];
    std::vector<float> sorted = p.frame;
    std::nth_element(sorted.begin(), sorted.begin() + kBinsPerFrame / 10, sorted.end());
    const float p10 = 10 * std::log10(sorted[kBinsPerFrame / 10] + 1e-15f);
    if (std::isnan(c.floorDb) || p10 < c.floorDb) c.floorDb = p10;
    else c.floorDb = std::min(p10, c.floorDb + kFloorRiseDb);
    float band = c.floorDb;
    for (auto& o : st_.c) if (!std::isnan(o.floorDb)) band = std::min(band, o.floorDb);
    const float floor = std::min(c.floorDb, band + kBandCapDb);
    const float on = std::pow(10.f, (floor + kOnDb) / 10);
    for (int i = 0; i < kBinsPerFrame; i++) {
        const float v = p.frame[(size_t)i];
        if (v >= on) {
            c.busyBins++;
            c.powerSum += v;
            if (!p.inRun) { p.inRun = true; p.runBins = 0; p.runFromStart = p.first && i == 0; }
            p.runBins++;
        } else if (p.inRun) {
            p.inRun = false;
            if (!p.runFromStart && p.runBins >= kMinBurstBins) {
                const int slots = std::max(1, (int)std::lround((double)p.runBins / kBinsPerSlot));
                c.slots += (uint64_t)slots;
                c.bursts++;
                p.frameSlots += slots;
            }
        }
    }
    c.maxSlots = std::max(c.maxSlots, std::min(kSlots, p.frameSlots));
    p.frameSlots = 0;
    c.frames++;
    c.bins += kBinsPerFrame;
    p.first = false;
    p.frame.clear();
}

void DectRx::onSamples(const uint8_t* cu8, size_t nBytes) {
    std::lock_guard<std::mutex> l(mtx_);
    if (skip_ >= nBytes) { skip_ -= nBytes; return; }
    cu8 += skip_;
    nBytes -= skip_;
    skip_ = 0;
    if (window_ < 0) return;
    const size_t taps = h_.size();
    const float* h = h_.data();
    for (size_t i = 0; i + 1 < nBytes; i += 2) {
        const float a = (float)cu8[i] - 127.5f, b = (float)cu8[i + 1] - 127.5f;
        // carrier 0 at +R/4: times (-j)^n; carrier 1 at -R/4: times j^n
        float r0, i0, r1, i1;
        switch (n_ & 3) {
            case 0: r0 = a; i0 = b; r1 = a; i1 = b; break;
            case 1: r0 = b; i0 = -a; r1 = -b; i1 = a; break;
            case 2: r0 = -a; i0 = -b; r1 = -a; i1 = -b; break;
            default: r0 = -b; i0 = a; r1 = b; i1 = -a; break;
        }
        const float in[2][2] = {{r0, i0}, {r1, i1}};
        const bool out = (n_ % kDecim) == kDecim - 1;
        n_++;
        for (int k = 0; k < 2; k++) {
            Path& p = p_[k];
            p.hr[p.pos] = p.hr[p.pos + taps] = in[k][0];
            p.hi[p.pos] = p.hi[p.pos + taps] = in[k][1];
            if (++p.pos == taps) p.pos = 0;
            if (!out) continue;
            const float* wr = &p.hr[p.pos];
            const float* wi = &p.hi[p.pos];
            float yr = 0, yi = 0;
            for (size_t j = 0; j < taps; j++) { yr += h[j] * wr[j]; yi += h[j] * wi[j]; }
            p.binSum += (yr * yr + yi * yi) / kFullScale;
            if (++p.binN < kBinSamples) continue;
            p.frame.push_back(p.binSum / kBinSamples);
            p.binSum = 0;
            p.binN = 0;
            if ((int)p.frame.size() == kBinsPerFrame) endFrame(k);
        }
    }
}

std::string DectRx::record(const Stats& s) {
    std::string r;
    char b[256];
    snprintf(b, sizeof b, "%llu\x1f%d", (unsigned long long)s.dwells, s.window);
    r = b;
    for (const Carrier& c : s.c) {
        if (std::isnan(c.floorDb)) snprintf(b, sizeof b, "\x1e%llu\x1f%llu\x1f%llu\x1f%llu\x1f%llu\x1f%d\x1f%.6e\x1f-",
                                            (unsigned long long)c.frames, (unsigned long long)c.bins, (unsigned long long)c.busyBins,
                                            (unsigned long long)c.slots, (unsigned long long)c.bursts, c.maxSlots, c.powerSum);
        else snprintf(b, sizeof b, "\x1e%llu\x1f%llu\x1f%llu\x1f%llu\x1f%llu\x1f%d\x1f%.6e\x1f%.1f",
                      (unsigned long long)c.frames, (unsigned long long)c.bins, (unsigned long long)c.busyBins,
                      (unsigned long long)c.slots, (unsigned long long)c.bursts, c.maxSlots, c.powerSum, c.floorDb);
        r += b;
    }
    return r;
}
