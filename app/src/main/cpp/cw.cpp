// SPDX-License-Identifier: GPL-2.0-or-later
// Morse (CW) decoder, see cw.h.
#include "cw.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr size_t kLag = 8;        // elements (marks and gaps) the decoder stays behind the key
constexpr size_t kPast = 8;       // decoded elements kept for the speed estimate
constexpr float kNoiseMean = 2.2f;  // mean of the noise level / its 15 % quantile (Rayleigh)
constexpr float kPresent = 4.f;   // peak above the noise mean that counts as a tone
constexpr float kGone = 2.5f;     // peak above the noise mean below which the tone is gone
constexpr float kKeyDown = 3.f;   // level above the noise mean a mark must start with
constexpr float kMisfit = 0.25f;  // elements off their length by a factor of e^0.25 on average: no Morse
constexpr float kMinWordGap = 21;  // 4.5 units at 50 WPM: no word ends before
constexpr int kWarm = 100;
constexpr float kMaxDur = 4000;   // 20 s: longer gaps are all the same

struct Entry {
    const char* code;
    const char* text;
};
const Entry kTable[] = {
    {".-", "A"}, {"-...", "B"}, {"-.-.", "C"}, {"-..", "D"}, {".", "E"}, {"..-.", "F"}, {"--.", "G"},
    {"....", "H"}, {"..", "I"}, {".---", "J"}, {"-.-", "K"}, {".-..", "L"}, {"--", "M"}, {"-.", "N"},
    {"---", "O"}, {".--.", "P"}, {"--.-", "Q"}, {".-.", "R"}, {"...", "S"}, {"-", "T"}, {"..-", "U"},
    {"...-", "V"}, {".--", "W"}, {"-..-", "X"}, {"-.--", "Y"}, {"--..", "Z"},
    {"-----", "0"}, {".----", "1"}, {"..---", "2"}, {"...--", "3"}, {"....-", "4"},
    {".....", "5"}, {"-....", "6"}, {"--...", "7"}, {"---..", "8"}, {"----.", "9"},
    {".-.-.-", "."}, {"--..--", ","}, {"..--..", "?"}, {".----.", "'"}, {"-.-.--", "!"}, {"-..-.", "/"},
    {"-.--.-", ")"}, {"---...", ":"}, {"-.-.-.", ";"}, {"-....-", "-"}, {"..--.-", "_"}, {".-..-.", "\""},
    {".--.-.", "@"},
    // prosigns (AR, BT and KN are also sent for + = and the opening bracket)
    {".-.-.", "<AR>"}, {"...-.-", "<SK>"}, {"-...-", "<BT>"}, {"-.--.", "<KN>"}, {".-...", "<AS>"}, {"-.-.-", "<KA>"},
};
}  // namespace

const char* CwDecoder::lookup(const std::string& code) {
    for (const Entry& e : kTable)
        if (code == e.code) return e.text;
    return nullptr;
}

CwDecoder::CwDecoder(float pitchHz) {
    const float w = 2 * kPi * pitchHz / kRate;
    rot_ = {std::cos(w), -std::sin(w)};
    for (int b = 0; b < kBins; b++) {
        const float f = (float)((b - kBins / 2) * kBinHz) * kDecim / kRate;  // cycles per 2 kHz sample
        for (int i = 0; i < kWin; i++) {
            const float hann = 0.5f - 0.5f * std::cos(2 * kPi * (i + 0.5f) / kWin);
            tab_[b][i] = std::polar(hann, -2 * kPi * f * i);
        }
    }
    reset();
}

void CwDecoder::reset() {
    std::fill(std::begin(ring_), std::end(ring_), std::complex<float>(0, 0));
    std::fill(std::begin(binPow_), std::end(binPow_), 0.f);
    sel_.store(kBins / 2);
    acc_ = {0, 0};
    accN_ = hopN_ = ringAt_ = 0;
    lo_ = pk_ = gapMean_ = 0;
    warm_ = 0;
    mark_ = gapPushed_ = tone_ = false;
    run_ = gapBefore_ = pendMark_ = 0;
    q_.clear();
    past_.clear();
    longGaps_.clear();
    unit_ = 0;
    code_.clear();
    garbled_ = false;
    misfit_ = 0;
    sinceText_ = 0;
    wpm_.store(0);
}

std::string CwDecoder::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::string s;
    s.swap(out_);
    return s;
}

void CwDecoder::emit(const char* s) {
    std::lock_guard<std::mutex> l(mtx_);
    if (out_.size() < 4096) out_ += s;  // nobody polls: keep the start
}

void CwDecoder::feed(const float* x, size_t n) {
    for (size_t i = 0; i < n; i++) {
        acc_ += x[i] * osc_;
        osc_ *= rot_;
        if (++accN_ < kDecim) continue;
        accN_ = 0;
        osc_ /= std::abs(osc_);  // the rotation must not drift in length
        ring_[ringAt_] = acc_;
        ringAt_ = (ringAt_ + 1) % kWin;
        acc_ = {0, 0};
        if (++hopN_ < kHop) continue;
        hopN_ = 0;
        float mag[kBins];
        for (int b = 0; b < kBins; b++) {
            std::complex<float> s(0, 0);
            for (int k = 0; k < kWin; k++) s += ring_[(ringAt_ + k) % kWin] * tab_[b][k];
            mag[b] = std::abs(s) + 1e-12f;
        }
        step(mag);
    }
}

// One 5 ms step: follow the tone, decide key down or up, turn runs into marks and gaps.
void CwDecoder::step(const float* mag) {
    int sel = sel_.load(std::memory_order_relaxed), best = sel;
    for (int b = 0; b < kBins; b++) {
        binPow_[b] += 0.005f * (mag[b] * mag[b] - binPow_[b]);
        if (binPow_[b] > binPow_[best]) best = b;
    }
    if (best != sel && binPow_[best] > 1.5f * binPow_[sel]) sel_.store(sel = best);
    const float m = mag[sel];

    if (warm_ < kWarm) {  // first half second: the mean level is the noise to start from
        lo_ += m / (kWarm * kNoiseMean);
        gapMean_ += m / kWarm;
        warm_++;
        return;
    }
    // Noise: the mean level while the key is up. A key that never comes up (noise got louder, a
    // carrier) is caught by the quantile, which settles where 15 % of all levels lie below and
    // reads up to 1.5 times too high while a station is keying.
    lo_ *= m > lo_ ? 1.0015f : 0.9915f;
    if (!mark_ || run_ > 400) gapMean_ += 0.005f * (m - gapMean_);
    const float noise = std::min(kNoiseMean * lo_, gapMean_);
    if (m > pk_) pk_ += 0.3f * (m - pk_);
    else pk_ *= 0.9983f;  // 3 s
    pk_ = std::max(pk_, noise);
    const float thr = noise + 0.5f * (pk_ - noise);
    // a tone is there when the peak stands clearly above the noise, until it has almost sunk into it
    if (pk_ > kPresent * noise) tone_ = true;
    else if (pk_ < kGone * noise) tone_ = false;
    // key down: above the threshold and well out of the noise (the peak takes seconds to sink
    // after a transmission, the threshold with it); it stays down a little below the threshold
    const bool on = tone_ && m > (mark_ ? 0.8f * thr : std::max(thr, kKeyDown * noise));

    // runs shorter than this are a crackle or a drop-out, not an element
    const float minRun = std::max(2.f, 0.3f * unit_);
    if (on == mark_) {
        run_ = std::min(run_ + 1, kMaxDur);
        if (!mark_) {
            if (pendMark_ > 0 && run_ >= minRun) {
                push(true, pendMark_);
                pendMark_ = 0;
                gapPushed_ = false;
            }
            // end of a word, at the speed of the last elements: nothing more to wait for
            if (pendMark_ == 0 && run_ >= kMinWordGap && (!q_.empty() || !code_.empty()) && run_ >= wordGap(fitUnit(nullptr))) flush();
        }
    } else if (on) {
        if (pendMark_ > 0) {  // drop-out: the mark goes on
            run_ += pendMark_;
            pendMark_ = 0;
        } else {
            gapBefore_ = run_;
            run_ = 0;
        }
        mark_ = true;
        run_++;
    } else {
        if (run_ < minRun) {  // crackle: the gap goes on
            run_ += gapBefore_;
        } else {
            if (!gapPushed_) push(false, gapBefore_);
            gapPushed_ = true;
            pendMark_ = run_;
            run_ = 0;
        }
        mark_ = false;
        run_++;
    }
    if (++sinceText_ > 600) wpm_.store(0);  // 3 s without a character
}

void CwDecoder::push(bool mark, float dur) {
    q_.push_back({mark, dur});
    while (q_.size() > kLag) {
        unit_ = fitUnit(&misfit_);
        decode(q_.front());
        past_.push_back(q_.front());
        q_.pop_front();
        if (past_.size() > kPast) past_.pop_front();
    }
}

// The key has been up for a word gap: decode what is left. The space follows when the next
// word shows how long the gap was at its speed.
void CwDecoder::flush() {
    while (!q_.empty()) {
        unit_ = fitUnit(&misfit_);
        decode(q_.front());
        past_.push_back(q_.front());
        q_.pop_front();
        if (past_.size() > kPast) past_.pop_front();
    }
    endChar();
}

// Dot length that explains the elements around the one being decoded best: marks as 1 or 3
// units, gaps below 2 units as 1 unit. Candidates are the durations themselves.
// [misfit] (decoding): how far the 1 and 3 unit elements are from that, as a mean ratio (natural
// logarithm). Without it: the dot length at the key right now, for the end of a word.
float CwDecoder::fitUnit(float* misfit) const {
    // elements count less the further they are from the one in question: the next one to decode
    // (the front of q_), or the last one keyed
    struct Dur {
        float d, w;
    };
    std::vector<Dur> marks, gaps;
    const float at = misfit ? (float)past_.size() : (float)(past_.size() + q_.size()) - 1;
    for (size_t i = 0; i < past_.size() + q_.size(); i++) {
        const Event& e = i < past_.size() ? past_[i] : q_[i - past_.size()];
        (e.mark ? marks : gaps).push_back({e.dur, 1 / (1 + 0.3f * std::fabs((float)i - at))});
    }
    if (marks.empty()) return unit_;
    float bestU = 0, bestCost = 1e9f;
    for (size_t c = 0; c < 2 * marks.size(); c++) {
        const float u = c % 2 ? marks[c / 2].d / 3 : marks[c / 2].d;
        if (u < 4.8f || u > 48) continue;  // 50 .. 5 WPM
        float cost = 0;
        for (const Dur& m : marks) cost += m.w * std::min({std::fabs(std::log(m.d / u)), std::fabs(std::log(m.d / (3 * u))), 0.7f});
        // a longer gap may be any length (stretched spacing), but a dot length that turns the
        // gaps inside the characters into long ones must not come for free
        for (const Dur& g : gaps) cost += g.w * (g.d < 2 * u ? std::min(std::fabs(std::log(g.d / u)), 0.7f) : 0.15f);
        // equal fits: stay with the speed so far, else take the longer dot (all dots, no dashes)
        if (unit_ > 0 && std::fabs(std::log(u / unit_)) < 0.25f) cost -= 0.05f;
        cost -= 0.0001f * u;
        if (cost < bestCost) {
            bestCost = cost;
            bestU = u;
        }
    }
    if (bestU == 0) return unit_;
    // mean over everything that is 1 or 3 units long (marks come out longer, gaps shorter)
    float sum = 0, n = 0, off = 0, all = 0;
    for (const Dur& m : marks) {
        const float r = m.d / bestU;
        if (r > 0.6f && r < 1.6f) sum += m.w * m.d, n += m.w;
        else if (r > 2.2f && r < 4.f) sum += m.w * m.d / 3, n += m.w;
        off += m.w * std::min({std::fabs(std::log(r)), std::fabs(std::log(r / 3)), 0.7f});
        all += m.w;
    }
    for (const Dur& g : gaps) {
        if (g.d > 0.6f * bestU && g.d < 1.6f * bestU) sum += g.w * g.d, n += g.w;
        if (g.d < 2 * bestU) off += g.w * std::min(std::fabs(std::log(g.d / bestU)), 0.7f), all += g.w;
    }
    if (misfit) *misfit = off / all;
    return n > 0 ? sum / n : bestU;
}

// Shortest gap between words, in 5 ms steps.
float CwDecoder::wordGap(float unit) const {
    if (unit <= 0) return 300;
    float between = 3;
    if (longGaps_.size() >= 4) {
        std::vector<float> s(longGaps_.begin(), longGaps_.end());
        std::sort(s.begin(), s.end());
        between = s[s.size() * 2 / 5];
    }
    return std::max(4.5f, 1.6f * between) * unit;
}

void CwDecoder::decode(const Event& e) {
    if (unit_ <= 0) return;
    // lengths that are no dots and dashes (noise keying the threshold): the character is left out
    if (misfit_ > kMisfit) garbled_ = true;
    if (e.mark) {
        if (code_.size() < 8) code_ += e.dur > 2 * unit_ ? '-' : '.';
        else garbled_ = true;  // longer than any character
        return;
    }
    if (e.dur < 2 * unit_) return;
    const bool word = e.dur >= wordGap(unit_);
    if (e.dur < 25 * unit_) {
        longGaps_.push_back(e.dur / unit_);
        if (longGaps_.size() > 15) longGaps_.pop_front();
    }
    endChar();
    if (word) {
        if (!spaced_) emit(" ");
        spaced_ = true;
        past_.clear();  // the next word may come from another station at another speed
    }
}

void CwDecoder::endChar() {
    if (garbled_) code_.clear();
    garbled_ = false;
    if (code_.empty()) return;
    const char* t = lookup(code_);
    emit(t ? t : "*");
    code_.clear();
    spaced_ = false;
    sinceText_ = 0;
    wpm_.store((int)std::lround(1200.f / (unit_ * kHopMs)));
}
