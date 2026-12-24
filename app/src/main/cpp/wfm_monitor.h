// SPDX-License-Identifier: GPL-2.0-or-later
// FM broadcast channel monitor for the automatic bandwidth and the stereo blend.
// Every 50 ms it takes a 1024-point FFT of the 1.92 MS/s input (512 points of UKW's 960 kS/s in
// Fokus: the same bins; the wanted station already mixed to 0 Hz) and keeps an averaged power
// spectrum. From it come:
//   cnrDb  carrier to noise: median power density in the own channel (|f| < 60 kHz) against the
//          noise floor (low percentile 250-600 kHz away, inside the stick's passband and inside the
//          tuner filter, see setPassband)
//   adjDb  neighbour: median density 115-185 kHz beside the station (the part of a station 100 or
//          200 kHz away that falls into a wide filter) above the noise floor, against the own
//          channel, stronger side (noise alone is no neighbour)
// Medians make both robust against the stick's DC spike and single carriers.
//   snrDb  for every analog mode (also the narrow ones, see setChannel): mean power in the
//          channel above the noise floor against the noise in the same width, the value of the
//          global SNR display. 0 dB = nothing above the noise.
// Header only, so every host test that builds AnalogRx gets it without extra sources.
#pragma once
#include "common.h"
#include <cmath>
#include <vector>

class WfmMonitor {
public:
    static constexpr int kN = 1024;  // points per FFT at 1.92 MS/s (and at 240 kS/s); see setRate
    static constexpr int kRate = 1920000;  // normal input; setRate() for the narrow one
    // selectable FM filter widths, widest first; 200 kHz = no extra channel filter
    static constexpr int kWidths[4] = {200000, 150000, 110000, 80000};

    WfmMonitor() { setPoints(kN); reset(); }

    // Channel the SNR is measured over, relative to the station (USB e.g. 0..+2.7 kHz).
    // At least the bin of the station itself is always included.
    void setChannel(float loHz, float hiHz) {
        chanLo_ = loHz;
        chanHi_ = hiHz;
    }

    // Half width (Hz) of the tuner's filter around the stick centre, 0 = no narrower than the band.
    // The noise floor is looked for only inside it: outside, the filter has taken the noise away.
    void setPassband(double halfHz) { passHalf_ = halfHz > 0 ? halfHz : 1e12; }

    // Input sample rate. The noise floor is then looked for at the same share of the band
    // (250-600 kHz away at 1.92 MS/s, 31-75 kHz at 240 kS/s). At UKW's input in Fokus (960 kS/s)
    // the FFT has half the points, so its bins (1875 Hz) and frames (0.53 ms) are those of the full
    // input, and the floor lies from 250 kHz on as there (beyond the neighbours 200 kHz away) to
    // 0.4 of the rate: the widths and the stereo blend decide on the same measurements.
    void setRate(int rate) {
        if (rate == rate_) return;
        rate_ = rate;
        setPoints(rate * 2 == kRate ? kN / 2 : kN);
        reset();
    }

    void reset() {
        avg_.assign(n_, 0.f);
        snrDb_ = NAN;
        frames_ = 0;
        fill_ = 0;
        since_ = 0;
        cnrDb_ = 0;
        adjDb_ = -60;
        autoIdx_ = 0;
        pendIdx_ = 0;
        pendSince_ = 0;
        t_ = 0;
    }

    // n samples at 1.92 MS/s; centreOffsetHz is where the stick centre lies relative to the
    // station (to keep the noise floor inside the stick's passband). Returns true after a new FFT.
    bool feed(const cf* in, size_t n, double centreOffsetHz) {
        bool fresh = false;
        for (size_t i = 0; i < n;) {
            if (fill_ == 0 && since_ < rate_ / 20) {  // wait 50 ms between frames
                size_t k = std::min(n - i, (size_t)(rate_ / 20 - since_));
                since_ += (int64_t)k;
                t_ += (int64_t)k;
                i += k;
                continue;
            }
            size_t k = std::min(n - i, (size_t)(n_ - fill_));
            if (frame_.size() < (size_t)n_) frame_.resize(n_);
            for (size_t j = 0; j < k; j++) frame_[fill_ + j] = in[i + j] * win_[fill_ + j];
            fill_ += (int)k;
            t_ += (int64_t)k;
            i += k;
            if (fill_ == n_) {
                analyse(centreOffsetHz);
                fill_ = 0;
                since_ = 0;
                fresh = true;
            }
        }
        return fresh;
    }

    float cnrDb() const { return cnrDb_; }
    float snrDb() const { return snrDb_; }  // NaN until the first frames are in
    float adjDb() const { return adjDb_; }
    // station 100 kHz away: density 90-110 kHz beside the station (its centre), like adjDb
    float nearDb() const { return nearDb_; }
    bool ready() const { return frames_ >= 4; }

    // Filter width index (into kWidths) the measurement asks for. The host test (tests/wfm) shows
    // where a narrower filter really helps; everywhere else the stereo blend does more:
    //   - a station 100 kHz away that is about as strong as the wanted one (its centre lies in
    //     the wide filter): 110 kHz, from +0 dB on 80 kHz. A station 200 kHz away only reaches
    //     the filter edge (nearDb clearly below adjDb), narrowing does not help there.
    //   - a station near the FM threshold (CNR < 8 dB): 110 kHz, below 6 dB 80 kHz (fewer clicks).
    // Narrow filters distort loud passages, so they are used only in these cases. While narrow,
    // the thresholds are 2-3 dB easier, so a value on the border does not flip.
    static int wantedIndex(float nearDb, float adjDb, float cnrDb, int current) {
        const bool narrow = current > 0;
        const float h = narrow ? 3.f : 0.f;
        const bool hundred = nearDb > adjDb - (narrow ? 2.f : 0.f);
        int want = 0;
        if ((hundred && nearDb > -2.f - h) || cnrDb < 8.f + (narrow ? 2.f : 0.f)) want = 2;
        if ((hundred && nearDb > 0.f - h) || cnrDb < 6.f + (narrow ? 2.f : 0.f)) want = 3;
        return want;
    }

    // Automatic width with hysteresis: narrowing after 0.5 s, widening only after 3 s of
    // consistent measurements, so the audio does not pump.
    int autoWidth() {
        if (!ready()) return kWidths[autoIdx_];
        int want = wantedIndex(nearDb_, adjDb_, cnrDb_, autoIdx_);
        if (want != pendIdx_) {
            pendIdx_ = want;
            pendSince_ = t_;
        }
        int64_t hold = want > autoIdx_ ? rate_ / 2 : rate_ * (int64_t)3;
        if (want != autoIdx_ && t_ - pendSince_ >= hold) autoIdx_ = want;
        return kWidths[autoIdx_];
    }

    // Stereo share 0..1. Noise: mono below 20 dB CNR, full stereo from 32 dB. Neighbours: their
    // interference lands mostly in the L-R band, so mono helps far more than any filter (20-25 dB
    // in the host test); a station 200 kHz away weighs 10 dB less than one 100 kHz away.
    float stereoShare() const {
        if (!ready()) return 1.f;
        float noise = std::clamp((cnrDb_ - 20.f) / 12.f, 0.f, 1.f);
        float inter = std::max(nearDb_, adjDb_ - 10.f);
        float nb = std::clamp((-6.f - inter) / 12.f, 0.f, 1.f);
        return std::min(noise, nb);
    }

private:
    void analyse(double centreOffsetHz) {
        fft(frame_.data());
        const float a = frames_ == 0 ? 1.f : 0.3f;
        for (int k = 0; k < n_; k++) avg_[k] += a * (std::norm(frame_[k]) - avg_[k]);
        frames_++;
        const double df = (double)rate_ / n_;
        const double sc = (double)rate_ / kRate;  // floor region scales with the band
        const double flLo = sc >= 0.5 ? 250000 : 250000 * sc, flHi = sc >= 0.5 ? std::min(600000.0, 0.4 * rate_) : 600000 * sc;
        own_.clear();
        lo_.clear();
        hi_.clear();
        nlo_.clear();
        nhi_.clear();
        fl_.clear();
        for (int k = 0; k < n_; k++) {
            double f = (k < n_ / 2 ? k : k - n_) * df;
            double af = std::fabs(f);
            if (af <= 60000)
                own_.push_back(avg_[k]);
            else if (af >= 90000 && af <= 110000)
                (f > 0 ? nhi_ : nlo_).push_back(avg_[k]);
            else if (af >= 115000 && af <= 185000)
                (f > 0 ? hi_ : lo_).push_back(avg_[k]);
            else if (af >= flLo && af <= flHi && std::fabs(f - centreOffsetHz) < std::min(800000 * sc, passHalf_ - 25000))
                fl_.push_back(avg_[k]);
        }
        float own = pct(own_, 0.5f);
        float adj = std::max(pct(lo_, 0.5f), pct(hi_, 0.5f));
        float fl = fl_.size() >= 32 ? pct(fl_, 0.15f) : 0.f;
        float ex = std::max(adj - 1.5f * fl, 0.f);  // what lies clearly above the noise
        adjDb_ = 10.f * std::log10((ex + 1e-20f) / (own + 1e-20f));
        adjDb_ = std::max(adjDb_, -60.f);
        float near = std::max(pct(nlo_, 0.5f), pct(nhi_, 0.5f));
        nearDb_ = std::max(10.f * std::log10((std::max(near - 1.5f * fl, 0.f) + 1e-20f) / (own + 1e-20f)), -60.f);
        cnrDb_ = fl > 0 ? 10.f * std::log10((own + 1e-20f) / fl) : 40.f;

        // SNR over the set channel. The 15th percentile of the averaged noise bins lies
        // kFloorToMean below their mean (measured with the host test, noise only -> 0 dB).
        double sum = 0;
        int nb = 0;
        for (int k = 0; k < n_; k++) {
            double f = (k < n_ / 2 ? k : k - n_) * df;
            bool in = (f >= chanLo_ - df / 2 && f <= chanHi_ + df / 2) || k == 0;
            if (in) { sum += avg_[k]; nb++; }
        }
        float noise = fl * kFloorToMean;
        if (fl > 0 && ready()) {
            float s = (float)(sum / nb) - noise;
            snrDb_ = std::clamp(10.f * std::log10(std::max(s, noise * 1e-3f) / noise), 0.f, 60.f);
        }
    }
    static constexpr float kFloorToMean = 1.65f;  // 2.2 dB, tests/snr

    static float pct(std::vector<float>& v, float q) {
        if (v.empty()) return 0.f;
        size_t i = std::min(v.size() - 1, (size_t)(q * v.size()));
        std::nth_element(v.begin(), v.begin() + (long)i, v.end());
        return v[i];
    }

    // Hann window of [n] points (a power of two) for the frames
    void setPoints(int n) {
        n_ = n;
        win_.resize(n);
        for (int i = 0; i < n; i++) win_[i] = 0.5f - 0.5f * std::cos(2 * 3.14159265f * i / (n - 1));
    }

    // in-place radix-2 FFT, n_ points
    void fft(cf* x) const {
        const int N = n_;
        for (int i = 1, j = 0; i < N; i++) {
            int bit = N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(x[i], x[j]);
        }
        for (int len = 2; len <= N; len <<= 1) {
            float ang = -2 * 3.14159265358979f / len;
            cf wl(std::cos(ang), std::sin(ang));
            for (int i = 0; i < N; i += len) {
                cf w(1, 0);
                for (int j = 0; j < len / 2; j++) {
                    cf u = x[i + j], v = x[i + j + len / 2] * w;
                    x[i + j] = u + v;
                    x[i + j + len / 2] = u - v;
                    w *= wl;
                }
            }
        }
    }

    std::vector<float> win_, avg_, own_, lo_, hi_, nlo_, nhi_, fl_;
    float nearDb_ = -60;
    std::vector<cf> frame_;
    int frames_ = 0, fill_ = 0;
    int64_t since_ = 0, t_ = 0;  // samples; 64 bits: a 32-bit long overflows after 19 min at 1.92 MS/s
    float cnrDb_ = 0, adjDb_ = -60, snrDb_ = NAN;
    float chanLo_ = -60000, chanHi_ = 60000;
    int rate_ = kRate;
    int n_ = kN;  // points per FFT (setPoints)
    double passHalf_ = 1e12;
    int autoIdx_ = 0, pendIdx_ = 0;
    int64_t pendSince_ = 0;
};
