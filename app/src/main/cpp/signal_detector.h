// SPDX-License-Identifier: GPL-2.0-or-later
// Signal detector for the scanner's automatic squelch: decides whether a channel carries a real
// transmission instead of only looking at its power. Works on the 48 kHz channel samples.
//   NFM  noise squelch as in hand-held radios: noise alone gives a loud, wideband discriminator
//        output; a carrier "quiets" it. Measured above 8 kHz (no speech there), relative to half the
//        channel width, so it does not depend on the filter.
//   AM   a carrier stays coherent with itself 5 ms later, noise does not (|sum x * conj(x(t-5ms))|
//        against the power); with speech modulation the product stays positive.
// Both also tell whether the signal is modulated (speech 300-3000 Hz / AM envelope), so an
// unmodulated carrier (stick spur, power supply, idle repeater) can be told from a call.
// Header only, so the host tests that build AnalogRx get it without extra sources.
#pragma once
#include "common.h"
#include <atomic>
#include <cmath>
#include <vector>

class SignalDetector {
public:
    static constexpr int kRate = 48000;
    static constexpr int kBlock = kRate / 20;  // 50 ms
    static constexpr int kLag = kRate / 200;   // 5 ms

    enum Kind { kNone = 0, kFm = 1, kAm = 2 };

    void reset(Kind k, int bandwidthHz) {
        kind_ = k;
        bw_ = std::max(bandwidthHz, 1000);
        hfLp_ = lpLo_ = lpHi_ = 0;
        hfPow_ = modPow_ = 0;
        cohAcc_ = {0, 0};
        powAcc_ = 0;
        envSum_ = envSq_ = 0;
        count_ = 0;
        lag_.assign(kLag, cf(0, 0));
        lagPos_ = 0;
        lagFill_ = 0;
        modAvg_ = 0;
        open_ = false;
        quality_.store(k == kNone ? -1.f : 0.f);
        present_.store(false);
        modulated_.store(false);
        seq_.fetch_add(1);
    }

    // NFM: discriminator output in Hz
    void feedFm(float hz) {
        // 1-pole filters at 48 kHz: lowpass 8 kHz -> highpass part above it; 300 and 3000 Hz for speech
        hfLp_ += 0.65f * (hz - hfLp_);
        float hf = hz - hfLp_;
        lpHi_ += 0.32f * (hz - lpHi_);   // ~3 kHz
        lpLo_ += 0.039f * (hz - lpLo_);  // ~300 Hz
        float sp = lpHi_ - lpLo_;
        hfPow_ += hf * hf;
        modPow_ += sp * sp;
        if (++count_ >= kBlock) finishFm();
    }

    // AM: complex channel sample
    void feedAm(cf x) {
        if (lagFill_ >= kLag) cohAcc_ += x * std::conj(lag_[lagPos_]);
        else lagFill_++;
        lag_[lagPos_] = x;
        lagPos_ = (lagPos_ + 1) % kLag;
        float p = std::norm(x);
        powAcc_ += p;
        float e = std::sqrt(p);
        envSum_ += e;
        envSq_ += p;
        if (++count_ >= kBlock) finishAm();
    }

    float quality() const { return quality_.load(); }  // 0..1, -1 = not supported for this mode
    bool present() const { return present_.load(); }
    Kind kind() const { return kind_; }
    bool modulated() const { return modulated_.load(); }
    int seq() const { return seq_.load(); }            // counts the 50 ms decisions
    float lastMetric() const { return metric_.load(); } // NFM quieting dB / AM coherence (tests)
    float lastMetric2() const { return metric2_.load(); } // NFM speech/HF ratio / AM depth^2 above noise
    // speech/HF ratio of an unmodulated carrier, measured in the host test (tests/scan, "ratio");
    // it depends on how much of the HF band the channel filter lets through
    static float fmCarrierRatio(int bw) {
        static constexpr float kBw[] = {6250, 8330, 12500, 20000, 25000, 40000};
        static constexpr float kR[] = {19.4f, 9.8f, 3.41f, 1.01f, 0.586f, 0.295f};
        if (bw <= kBw[0]) return kR[0];
        for (int i = 1; i < 6; i++)
            if (bw <= kBw[i]) {
                float t = std::log(bw / kBw[i - 1]) / std::log(kBw[i] / kBw[i - 1]);
                return std::exp(std::log(kR[i - 1]) + t * (std::log(kR[i]) - std::log(kR[i - 1])));
            }
        return kR[5];
    }
    static constexpr float kAmModExcess = 0.01f;

private:
    void decide(float q, float mod, float modOn) {
        quality_.store(q);
        // speech comes and goes: modulation is averaged over ~0.5 s
        modAvg_ += 0.2f * (mod - modAvg_);
        if (open_ && q < 0.3f) open_ = false;
        else if (!open_ && q > 0.5f) open_ = true;
        present_.store(open_);
        modulated_.store(open_ && modAvg_ > modOn);
        seq_.fetch_add(1);
        count_ = 0;
    }

    void finishFm() {
        float hfRms = std::sqrt(hfPow_ / count_);
        // noise alone gives ~0.3x half the channel width here (host test): 0 dB = no quieting
        float quiet = 20.f * std::log10(0.3f * bw_ / 2.f / (hfRms + 1e-3f));
        metric_.store(quiet);
        float q = std::clamp((quiet - 2.f) / 8.f, 0.f, 1.f);
        // speech band against the noise above 8 kHz: the FM noise of a carrier has a fixed ratio
        // between the two (rising with frequency), speech adds to the lower band only
        float ratio = modPow_ / (hfPow_ + 1e-9f);
        metric2_.store(ratio);
        hfPow_ = modPow_ = 0;
        decide(q, ratio, 2.f * fmCarrierRatio(bw_));
    }

    void finishAm() {
        float coh = std::abs(cohAcc_) / (powAcc_ + 1e-20f);
        metric_.store(coh);
        float q = std::clamp((coh - 0.15f) / 0.4f, 0.f, 1.f);
        float mean = envSum_ / count_;
        float var = std::max(envSq_ / count_ - mean * mean, 0.f);
        float depth2 = var / (mean * mean + 1e-20f);  // envelope variation (modulation + noise)
        // part of it is noise: coherence ~ C / (C + N), noise adds ~N / 2C to depth^2
        float nc = (1.f - std::min(coh, 0.999f)) / std::max(coh, 0.02f);
        float excess = depth2 - 0.5f * nc;
        metric2_.store(excess);
        cohAcc_ = {0, 0};
        powAcc_ = envSum_ = envSq_ = 0;
        decide(q, excess, kAmModExcess);
    }

    Kind kind_ = kNone;
    int bw_ = 12500;
    float hfLp_ = 0, lpLo_ = 0, lpHi_ = 0, hfPow_ = 0, modPow_ = 0;
    cf cohAcc_{0, 0};
    float powAcc_ = 0, envSum_ = 0, envSq_ = 0;
    int count_ = 0;
    std::vector<cf> lag_;
    int lagPos_ = 0, lagFill_ = 0;
    float modAvg_ = 0;
    bool open_ = false;
    std::atomic<float> quality_{-1.f}, metric_{0.f}, metric2_{0.f};
    std::atomic<bool> present_{false}, modulated_{false};
    std::atomic<int> seq_{0};
};
