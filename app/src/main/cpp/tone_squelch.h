// SPDX-License-Identifier: GPL-2.0-or-later
// Tone squelch for NFM: finds the sub-audible signalling of PMR and amateur radios in the
// discriminator output (48 kHz) and opens the audio only for the selected one.
//   CTCSS: one of 50 tones 67.0-254.1 Hz. Lowpass 300 Hz, every 48th sample (1 kHz), Goertzel
//          over 0.4 s (Hann) for every tone, every 0.1 s. To open, the strongest tone must hold
//          most of the sub-audio power, two hits in a row, and the receiver's noise measurement
//          must have seen quieting (a carrier) in each hit's step or the one before. Once open, the tone only has to stand
//          out from its neighbours and the median (loud speech has its fundamental in the same
//          range and pushes the share far down for a few tenths of a second), and it closes after
//          seven misses in a row. Three hard misses close as before: while the carrier squelch is
//          closed, after it was closed until the opening rule found the tone again, when the
//          receiver's noise measurement saw no quieting (no carrier) for two decisions in a row,
//          and when the tone's own power fell 9 dB (gone, not drowned). Another tone that passes
//          the opening rule twice while the found one does not hold takes over.
//   DCS:   23-bit Golay word (9-bit octal code, "100", 11 parity bits), sent LSB first without
//          pause at 134.4 bit/s. Lowpass 300 Hz and 200 Hz, bit clock from the zero crossings, every bit
//          the last 23 form a rotation of the word: a table of all rotations of all codes (both
//          polarities) gives the code. It counts after one complete word in a row.
// The voice band above 300 Hz is untouched (the receiver's audio highpass removes the tone).
// Header only, shared by the app and the host test (tests/tone), which also uses encode().
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

class ToneSquelch {
public:
    static constexpr int kRate = 48000;
    static constexpr int kNumTones = 50;
    static constexpr float kTones[kNumTones] = {
        67.0f, 69.3f, 71.9f, 74.4f, 77.0f, 79.7f, 82.5f, 85.4f, 88.5f, 91.5f,
        94.8f, 97.4f, 100.0f, 103.5f, 107.2f, 110.9f, 114.8f, 118.8f, 123.0f, 127.3f,
        131.8f, 136.5f, 141.3f, 146.2f, 151.4f, 156.7f, 159.8f, 162.2f, 165.5f, 167.9f,
        171.3f, 173.8f, 177.3f, 179.9f, 183.5f, 186.2f, 189.9f, 192.8f, 196.6f, 199.5f,
        203.5f, 206.5f, 210.7f, 218.1f, 225.7f, 229.1f, 233.6f, 241.8f, 250.3f, 254.1f,
    };
    static constexpr int kNumCodes = 104;
    // standard DCS codes, octal digits written as decimal (023 = 23)
    static constexpr int kCodes[kNumCodes] = {
        23, 25, 26, 31, 32, 36, 43, 47, 51, 53, 54, 65, 71, 72, 73, 74, 114, 115, 116, 122,
        125, 131, 132, 134, 143, 145, 152, 155, 156, 162, 165, 172, 174, 205, 212, 223, 225, 226, 243, 244,
        245, 246, 251, 252, 255, 261, 263, 265, 266, 271, 274, 306, 311, 315, 325, 331, 332, 343, 346, 351,
        356, 364, 365, 371, 411, 412, 413, 423, 431, 432, 445, 446, 452, 454, 455, 462, 464, 465, 466, 503,
        506, 516, 523, 526, 532, 546, 565, 606, 612, 624, 627, 631, 632, 654, 662, 664, 703, 712, 723, 731,
        732, 734, 743, 754,
    };
    static constexpr float kDcsBaud = 134.4f;

    // 23-bit DCS word of [code] (octal digits as decimal), bit 0 is sent first; inverted = all bits flipped
    static uint32_t encode(int code, bool inverted) {
        uint32_t c = (uint32_t)((code / 100) << 6 | (code / 10 % 10) << 3 | (code % 10));
        uint32_t data = c | 0x800u;  // code in bits 0-8, then "001" in bits 9-11
        uint32_t w = data;
        for (int i = 0; i < 12; i++) {  // Golay(23,12) parity
            w <<= 1;
            if (w & 0x1000) w ^= 0x08EA;
        }
        uint32_t word = data | ((w & 0x0FFE) << 11);
        return inverted ? word ^ 0x7FFFFFu : word;
    }

    ToneSquelch() {
        for (int c : kCodes)
            for (int inv = 0; inv < 2; inv++) {
                uint32_t w = encode(c, inv);
                for (int r = 0; r < 23; r++) {
                    w = ((w >> 1) | ((w & 1) << 22)) & 0x7FFFFF;
                    dcsTable_.emplace(w, inv ? -c : c);  // aliases: the first code keeps the rotation
                }
            }
        const double K = std::tan(3.14159265358979 * 300.0 / kRate), q = std::sqrt(0.5), n = 1 / (1 + K / q + K * K);
        b0_ = (float)(K * K * n);
        a1_ = (float)(2 * (K * K - 1) * n);
        a2_ = (float)((1 - K / q + K * K) * n);
        const double K2 = std::tan(3.14159265358979 * 200.0 / kRate), n2 = 1 / (1 + K2 / q + K2 * K2);
        c0_ = (float)(K2 * K2 * n2);
        c1_ = (float)(2 * (K2 * K2 - 1) * n2);
        c2_ = (float)((1 - K2 / q + K2 * K2) * n2);
        win_.resize(kWin);
        for (int i = 0; i < kWin; i++) win_[i] = 0.5f - 0.5f * std::cos(2 * 3.14159265f * i / (kWin - 1));
        for (int k = 0; k < kNumTones; k++) {
            coef_[k] = 2 * std::cos(2 * 3.14159265f * kTones[k] / kLowRate);
            // power gain of the two 300 Hz lowpasses at the tone (each |H|^2 = 1 / (1 + (f/300)^4))
            const float r4 = std::pow(kTones[k] / 300.f, 4.f);
            lpGain_[k] = 1.f / ((1.f + r4) * (1.f + r4));
        }
        reset();
    }

    void reset() {
        z1_ = z2_ = z3_ = z4_ = z5_ = z6_ = z7_ = z8_ = 0;
        buf_.assign(kWin, 0.f);
        pos_ = 0;
        dec_ = 0;
        since_ = 0;
        filled_ = 0;
        ctcss_ = -1;
        cand_ = -1;
        hits_ = misses_ = hardMisses_ = 0;
        carrier_ = true;
        carrierLost_ = false;
        closedRun_ = 0;
        noiseSeen_ = noisePrev_ = false;
        back_ = kWin;
        confirmed_ = false;
        toneP_ = 0;
        dc_ = 0;
        bitPh_ = 0;
        last_ = 0;
        reg_ = 0;
        dcsCand_ = 0;
        dcsRun_ = 0;
        dcs_ = 0;
        dcsMiss_ = 0;
    }

    // one discriminator sample: any scale while setMinTone is 0 (only the shape counts), else the
    // scale setMinTone was given in (AnalogRx: 1.0 = 10 kHz)
    void feed(float x) {
        // the carrier squelch closed for kLostRun samples in a row: the hold has to be earned again,
        // by the opening rule on a window that lies wholly after the carrier came back
        if (carrier_) closedRun_ = 0;
        else if (++closedRun_ >= kLostRun) { carrierLost_ = true; back_ = 0; }
        // two-stage 2nd-order lowpass at 300 Hz (Butterworth biquads)
        float y = lp(x, z1_, z2_);
        y = lp(y, z3_, z4_);
        // DCS sits almost entirely below 135 Hz: another 4th order at 200 Hz keeps speech out
        float d = lp2(y, z5_, z6_);
        dcsStep(lp2(d, z7_, z8_));
        if (++dec_ < kRate / kLowRate) return;
        dec_ = 0;
        if (carrier_ && back_ < kWin) back_++;
        buf_[pos_] = y;
        pos_ = (pos_ + 1) % kWin;
        if (filled_ < kWin) filled_++;
        if (++since_ >= kHop && filled_ == kWin) {
            since_ = 0;
            ctcssStep();
        }
    }

    // detected CTCSS tone index (into kTones) or -1
    int ctcss() const { return ctcss_; }
    // the receiver's carrier squelch, per block: the long hold of a found tone only applies while
    // it is open, and after it was closed for 50 ms or more (also between two decisions) only once
    // the opening rule has found the tone again on a window wholly after it
    void setCarrier(bool on) { carrier_ = on; }
    // the noise squelch measurement, per block: false = the discriminator is not quieted, no carrier
    void setQuiet(bool on) { if (!on) noiseSeen_ = true; }
    // detected DCS code: >0 normal, <0 inverted, 0 none
    int dcs() const { return dcs_; }
    // The name dcs() gives for the setting [code] (>0 normal, <0 inverted). The codes come in pairs
    // with the same bit stream (023 inverted is a rotation of 047 normal) and the table keeps one
    // name per pair, so a setting is compared through this, not by its own name.
    int dcsName(int code) const {
        auto it = dcsTable_.find(encode(std::abs(code), code < 0));
        return it == dcsTable_.end() ? code : it->second;
    }
    // Smallest tone amplitude (peak, in the units fed) the opening rule takes; 0 = any (the detector
    // alone works on any scale). A carrier's hum is a pure sub-audible tone too: mains hum on a
    // transmitter or interference (100 Hz), a train's 16.7 Hz harmonics (133.3, 200 Hz), a few
    // tens of Hz of deviation; CTCSS is sent with 10-20 % of the peak deviation, hundreds of Hz.
    void setMinTone(float amp) { minToneP_ = amp > 0 ? amp * amp * kWin * kWin / 16.f : 0.f; }

private:
    static constexpr int kLowRate = 1000;
    static constexpr int kWin = 400;   // 0.4 s
    static constexpr int kHop = 100;   // decision every 0.1 s
    static constexpr int kOpenMisses = 3;   // misses that close: carrier squelch closed (0.3 s)
    static constexpr int kHoldMisses = 7;   // misses that close: carrier present (0.7 s)
    static constexpr float kHoldRatio = 4;  // 6 dB above the strongest tone two or three places away
    static constexpr float kHoldMedian = 2; // 3 dB above the median of all other tones
    static constexpr float kHoldFall = 0.125f;  // the tone's own power at most 9 dB under what it was
    static constexpr int kLostRun = kRate / 20;  // 50 ms: a closed block or two of a fading signal do not count
    static constexpr int kNear = 3;         // the hold compares the found tone with the tones this close

    // The found tone [k] still holds: it is the strongest of the tones next to it, 6 dB above the
    // strongest tone two or three places away and 3 dB above the median of all the others. The
    // next one up or down lies within the window's main lobe (2.3-4 Hz apart, the Hann main lobe
    // is 5 Hz wide on each side) and gets a good part of the tone itself, so it is only compared,
    // not held to the margin.
    bool holds(const float* pw, int k, float median) const {
        float n1 = 0, n23 = 0;
        for (int d = -kNear; d <= kNear; d++) {
            int j = k + d;
            if (d == 0 || j < 0 || j >= kNumTones) continue;
            if (std::abs(d) == 1) n1 = std::max(n1, pw[j]);
            else n23 = std::max(n23, pw[j]);
        }
        return pw[k] > 0 && pw[k] >= n1 && pw[k] > kHoldRatio * n23 && pw[k] > kHoldMedian * median;
    }

    // biquad lowpass 300 Hz at 48 kHz (bilinear, Q 0.707), transposed direct form II
    float lp2(float x, float& s1, float& s2) const {
        float y = c0_ * x + s1;
        s1 = 2 * c0_ * x - c1_ * y + s2;
        s2 = c0_ * x - c2_ * y;
        return y;
    }
    float lp(float x, float& s1, float& s2) const {
        float y = b0_ * x + s1;
        s1 = 2 * b0_ * x - a1_ * y + s2;
        s2 = b0_ * x - a2_ * y;
        return y;
    }

    void ctcssStep() {
        // Hann-windowed copy, mean removed
        float mean = 0;
        for (float v : buf_) mean += v;
        mean /= kWin;
        float tot = 0;
        for (int i = 0; i < kWin; i++) {
            float v = (buf_[(pos_ + i) % kWin] - mean) * win_[i];
            w_[i] = v;
            tot += v * v;
        }
        int best = -1;
        float bestP = 0;
        float pw[kNumTones];
        for (int k = 0; k < kNumTones; k++) {
            float s1 = 0, s2 = 0;
            for (int i = 0; i < kWin; i++) {
                float s = w_[i] + coef_[k] * s1 - s2;
                s2 = s1;
                s1 = s;
            }
            pw[k] = s1 * s1 + s2 * s2 - coef_[k] * s1 * s2;
            if (pw[k] > bestP) { bestP = pw[k]; best = k; }
        }
        // a tone must stand out: 15 dB above the median of the other tone frequencies (speech and
        // noise spread over all of them), and hold at least 5 % of the sub-audio power (a pure
        // tone gives bestP = tot * kWin / 3 with the Hann window)
        float other[kNumTones];
        int no = 0;
        for (int k = 0; k < kNumTones; k++) if (std::abs(k - best) > 2) other[no++] = pw[k];
        std::nth_element(other, other + no / 2, other + no);
        // and (setMinTone) be strong enough for a CTCSS tone: a pure tone of peak amplitude A gives
        // bestP = A^2 kWin^2 / 16 with the Hann window, times the lowpasses' gain at the tone
        bool tone = best >= 0 && tot > 1e-12f && bestP > 0.05f * tot * kWin / 3 && bestP > 30.f * other[no / 2] && bestP >= minToneP_ * lpGain_[best];
        int found = tone ? best : -1;
        // noise without quieting (no carrier, also with the carrier squelch fully open) before this
        // decision and the one before: no hold, a hard miss. One such step alone is a fade, as a
        // carrier at the edge of the range shows them every few seconds, and only stops the hold.
        const bool noise = noiseSeen_ && noisePrev_, noiseNow = noiseSeen_;
        noisePrev_ = noiseSeen_;
        noiseSeen_ = false;
        // the opening rule counts only with a carrier: not in a step that, like the one before it,
        // saw no quieting (the hold's hard miss). Without a carrier the discriminator gives noise
        // whatever lines it carries; one such step alone is a fade of a weak carrier, as before.
        const int opening = noise ? -1 : found;
        if (opening >= 0 && opening == cand_) {
            hits_ = std::min(hits_ + 1, 100);
        } else {
            cand_ = opening;
            hits_ = opening >= 0 ? 1 : 0;
        }
        // the carrier squelch closed since the last decision: the hold has to be earned again
        if (carrierLost_) confirmed_ = false;
        carrierLost_ = false;
        if (ctcss_ < 0) {
            if (hits_ >= 2) take(cand_, pw);
            return;
        }
        // the median of the tones away from the found one, for the hold's floor
        float rest[kNumTones];
        int nr = 0;
        for (int k = 0; k < kNumTones; k++) if (std::abs(k - ctcss_) > 2) rest[nr++] = pw[k];
        std::nth_element(rest, rest + nr / 2, rest + nr);
        // found before: held by the opening rule, or (carrier present, opening rule passed since
        // it was last closed) by its neighbours; a tone whose own power fell 9 dB is gone, not
        // drowned by speech (that only adds power), and counts as a hard miss
        const bool gone = pw[ctcss_] < kHoldFall * toneP_;
        if (found == ctcss_) {
            misses_ = hardMisses_ = 0;
            if (back_ >= kWin) {  // not the tail of the tone from before the carrier was lost
                toneP_ = pw[ctcss_];
                confirmed_ = true;
            }
        } else if (confirmed_ && carrier_ && !noiseNow && !gone && holds(pw, ctcss_, rest[nr / 2])) {
            misses_ = hardMisses_ = 0;
        } else if (hits_ >= 2) {
            take(cand_, pw);  // the found tone does not hold, another one passed the opening rule twice
        } else {
            misses_++;
            if (!carrier_ || noise || !confirmed_ || gone) hardMisses_++;
            if (misses_ >= kHoldMisses || hardMisses_ >= kOpenMisses) ctcss_ = -1;
        }
    }

    // the opening rule found [k]: lock on it
    void take(int k, const float* pw) {
        ctcss_ = k;
        toneP_ = pw[k];
        confirmed_ = true;
        misses_ = hardMisses_ = 0;
    }

    void dcsStep(float y) {
        // slow DC removal (frequency offset), then bit clock on the sign changes
        dc_ += 0.0005f * (y - dc_);
        float v = y - dc_;
        const float spb = kRate / kDcsBaud;  // 357.1 samples per bit
        bitPh_ += 1.f;
        if ((v > 0) != (last_ > 0)) {
            // a transition belongs to a bit boundary: pull the phase towards 0
            float e = bitPh_ > spb / 2 ? bitPh_ - spb : bitPh_;
            bitPh_ -= 0.1f * e;
        }
        last_ = v;
        if (bitPh_ >= spb / 2 && bitPh_ - 1.f < spb / 2) {  // middle of the bit
            reg_ = ((reg_ >> 1) | ((v > 0 ? 1u : 0u) << 22)) & 0x7FFFFF;  // LSB first: newest at the top
            auto it = dcsTable_.find(reg_);
            int c = it == dcsTable_.end() ? 0 : it->second;
            if (c != 0 && c == dcsCand_) {
                if (++dcsRun_ >= 23) { dcs_ = c; dcsMiss_ = 0; }
            } else {
                dcsCand_ = c;
                dcsRun_ = c != 0 ? 1 : 0;
            }
            if (c != dcs_ && dcs_ != 0 && ++dcsMiss_ >= 46) dcs_ = 0;  // two words without it
            if (c == dcs_) dcsMiss_ = 0;
        }
        if (bitPh_ >= spb) bitPh_ -= spb;
    }

    std::unordered_map<uint32_t, int> dcsTable_;
    std::vector<float> win_, buf_;
    float w_[kWin];
    float coef_[kNumTones], lpGain_[kNumTones];
    float z1_, z2_, z3_, z4_;
    float b0_ = 0, a1_ = 0, a2_ = 0, c0_ = 0, c1_ = 0, c2_ = 0;
    float z5_ = 0, z6_ = 0, z7_ = 0, z8_ = 0;
    int pos_, dec_, since_, filled_;
    int ctcss_, cand_, hits_, misses_, hardMisses_ = 0;
    bool carrier_ = true, carrierLost_ = false;
    int closedRun_ = 0;
    bool noiseSeen_ = false, noisePrev_ = false;
    int back_ = kWin;  // samples (1 kHz) in the window since the carrier squelch last opened after a loss
    bool confirmed_ = false;  // the opening rule passed for the found tone since the carrier squelch last closed
    float toneP_ = 0;          // the found tone's power when the opening rule last passed
    float minToneP_ = 0;       // setMinTone, as a Goertzel power
    float dc_, bitPh_, last_;
    uint32_t reg_;
    int dcsCand_, dcsRun_, dcs_, dcsMiss_;
};
