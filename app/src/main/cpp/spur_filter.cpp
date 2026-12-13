// SPDX-License-Identifier: GPL-2.0-or-later
// Automatic spur filter, see spur_filter.h.
#include "spur_filter.h"
#include <algorithm>
#include <functional>
#include <cmath>

namespace {
constexpr double kTwoPi = 6.283185307179586;
constexpr int kSeg = 32;           // bins per noise floor segment
constexpr double kMatchHz = 3000;  // a peak belongs to a candidate within this distance
constexpr double kCombTolHz = 3000;
constexpr float kPresenceSteady = 0.95f;
constexpr int kGoneBlocks = 20;    // a confirmed spur missing this long (10 s, in view) is dropped
constexpr size_t kMaxCands = 400;
constexpr long kForgetBlocks = 600;  // 5 minutes

inline float dbToPow(float db) { return std::pow(10.f, db / 10.f); }

// Envelope of the Hann window's sidelobes, dB below the peak, j bins away (j >= 2.5)
float hannLeakDb(int j) { return -31.5f - 60.f * std::log10(j / 2.5f); }
}  // namespace

// ---------------------------------------------------------------- detector

// Multiple of the stick's 28.8 MHz crystal, tested in the stick's own frequency frame. The stick
// tunes with the same crystal; librtlsdr's correction (setPpm) scales every frequency shown by
// (1 + ppm 1e-6), so a harmonic n x 28.8 MHz of the stick appears at n x 28.8 MHz x (1 + ppm 1e-6),
// whatever the crystal's real error. Tolerance one bin: the line's centre is estimated to half a
// bin, and the tuner's synthesizer (fractional-N on the same crystal) may set the oscillator off its
// nominal frequency by up to half its step, a few tens to about a hundred Hz below 1.8 GHz, which is
// less than half a bin even at the narrow input (234 Hz per bin).
bool SpurDetector::crystalHarmonic(double hz, double binHz, int ppm) {
    const double stick = hz / (1.0 + ppm * 1e-6);
    const double n = std::round(stick / 28.8e6);
    if (n < 1) return false;
    return std::fabs(stick - n * 28.8e6) <= binHz;
}

// Switches the automatic part: the lines found are dropped, the marked ones stay.
void SpurDetector::setEnabled(bool on) {
    if (on == enabled_.load()) return;
    enabled_.store(on);
    std::lock_guard<std::mutex> l(mtx_);
    if (!on) resetReq_ = true;
    out_.erase(std::remove_if(out_.begin(), out_.end(), [](const SpurLine& s) { return !s.manual; }), out_.end());
    count_.store((int)out_.size());
    version_.fetch_add(1);
}

// Forgets the lines found automatically (another stick or another place); the marked ones stay.
void SpurDetector::reset() {
    std::lock_guard<std::mutex> l(mtx_);
    resetReq_ = true;
    out_.erase(std::remove_if(out_.begin(), out_.end(), [](const SpurLine& s) { return !s.manual; }), out_.end());
    count_.store((int)out_.size());
    version_.fetch_add(1);
}

void SpurDetector::relevel() { relevel_.store(2); }

std::vector<SpurLine> SpurDetector::lines() const {
    std::lock_guard<std::mutex> l(mtx_);
    return out_;
}

void SpurDetector::feed(const float* db, int n, int64_t centerHz, uint32_t fs) {
    if (centerHz == 0 || fs == 0 || n < 4 * kSeg) return;
    {
        std::lock_guard<std::mutex> l(mtx_);
        bool changed = false;
        if (resetReq_) {  // applied here: the candidates belong to the processing thread
            resetReq_ = false;
            cands_.erase(std::remove_if(cands_.begin(), cands_.end(), [](const Cand& c) { return !c.manual; }), cands_.end());
            views_.clear();
            frames_ = 0;
            changed = true;
        }
        for (auto& c : manualAdd_) {
            // one line, one candidate: a learned line at the same place becomes the marked one
            cands_.erase(std::remove_if(cands_.begin(), cands_.end(), [&](const Cand& o) {
                return std::fabs(o.hz - c.hz) <= std::max(kMatchHz, 0.5 * (o.width + c.width)); }), cands_.end());
            cands_.push_back(c);
            changed = true;
        }
        manualAdd_.clear();
        if (factoryReplace_) {
            factoryReplace_ = false;
            cands_.erase(std::remove_if(cands_.begin(), cands_.end(), [](const Cand& o) { return o.factory; }), cands_.end());
            for (auto& c : factoryAdd_) {
                // a line marked by hand at the same place stays the one in the list
                const bool marked = std::any_of(cands_.begin(), cands_.end(), [&](const Cand& o) {
                    return o.manual && std::fabs(o.hz - c.hz) <= std::max(kMatchHz, 0.5 * (o.width + c.width)); });
                if (marked) continue;
                cands_.erase(std::remove_if(cands_.begin(), cands_.end(), [&](const Cand& o) {
                    return std::fabs(o.hz - c.hz) <= std::max(kMatchHz, 0.5 * (o.width + c.width)); }), cands_.end());
                cands_.push_back(c);
            }
            factoryAdd_.clear();
            changed = true;
        }
        for (double hz : manualDel_) {
            cands_.erase(std::remove_if(cands_.begin(), cands_.end(), [&](const Cand& o) {
                return o.manual && !o.factory && (std::fabs(o.markHz - hz) <= kMatchHz || std::fabs(o.hz - hz) <= kMatchHz); }), cands_.end());
            changed = true;
        }
        manualDel_.clear();
        if (changed) publish();
        // running average of the raw spectrum (about 0.5 s) for marking by hand
        if ((int)snap_.size() != n || centerHz != snapCenter_ || fs != snapFs_) {
            snap_.assign(n, 0.f);
            snapCenter_ = centerHz;
            snapFs_ = fs;
            snapFrames_ = 0;
        }
        const float a = 1.f / std::min(++snapFrames_, kFramesPerBlock);
        for (int i = 0; i < n; i++) snap_[i] += a * (dbToPow(db[i]) - snap_[i]);
        snapGen_.fetch_add(1);
    }
    // the marked lines are followed also while the automatic part is off (level after a restart, drift)
    const bool autoOn = enabled_.load();
    if (!autoOn && std::none_of(cands_.begin(), cands_.end(), [](const Cand& c) { return c.manual; })) {
        frames_ = 0;
        return;
    }
    if ((int)acc_.size() != n || centerHz != accCenter_ || fs != accFs_) {
        acc_.assign(n, 0.f);
        frames_ = 0;
        accCenter_ = centerHz;
        accFs_ = fs;
    }
    for (int i = 0; i < n; i++) acc_[i] += dbToPow(db[i]);
    if (++frames_ < kFramesPerBlock) return;
    block(centerHz, fs, autoOn);
    std::fill(acc_.begin(), acc_.end(), 0.f);
    frames_ = 0;
}

void SpurDetector::block(int64_t centerHz, uint32_t fs, bool autoOn) {
    const int n = (int)acc_.size();
    const double binHz = (double)fs / n;
    lvl_.resize(n);
    floor_.resize(n);
    for (int i = 0; i < n; i++) lvl_[i] = 10.f * std::log10(acc_[i] / frames_ + 1e-20f);

    // noise floor: 25th percentile per segment, interpolated between the segment centres
    const int nSeg = n / kSeg;
    std::vector<float> segF(nSeg);
    for (int s = 0; s < nSeg; s++) {
        tmp_.assign(lvl_.begin() + s * kSeg, lvl_.begin() + (s + 1) * kSeg);
        std::nth_element(tmp_.begin(), tmp_.begin() + kSeg / 4, tmp_.end());
        segF[s] = tmp_[kSeg / 4];
    }
    for (int i = 0; i < n; i++) {
        float p = (i - kSeg / 2.f) / kSeg;
        int a = std::clamp((int)std::floor(p), 0, nSeg - 1), b = std::min(a + 1, nSeg - 1);
        float t = std::clamp(p - a, 0.f, 1.f);
        floor_[i] = segF[a] + t * (segF[b] - segF[a]);
    }

    // usable part: not the band edges (anti-alias roll-off) and not the DC spike in the middle
    const int lo = (int)(n * 0.06), hi = (int)(n * 0.94);
    const int dcLo = n / 2 - 4, dcHi = n / 2 + 4;
    const double viewLo = centerHz + (lo - n / 2) * binHz, viewHi = centerHz + (hi - n / 2) * binHz;
    const double dcViewLo = centerHz + (dcLo - n / 2) * binHz, dcViewHi = centerHz + (dcHi - n / 2) * binHz;

    // sb: how far the bins 3..8 away on both sides lie above what a pure carrier leaves there (the
    // window's sidelobes or the noise floor), mean in dB: modulation sidebands outside the main lobe
    struct Peak { double hz; float width, level, prom, sb; bool used; };
    std::vector<Peak> peaks;
    for (int k = lo + 2; k < hi - 2; k++) {
        if (k >= dcLo - 2 && k <= dcHi + 2) continue;
        const float v = lvl_[k];
        if (v - floor_[k] < kMinPromDb) continue;
        bool isMax = true;
        for (int j = std::max(lo, k - 4); j <= std::min(hi - 1, k + 4) && isMax; j++)
            if (j != k && lvl_[j] > v) isMax = false;
        if (!isMax) continue;
        int l = k, r = k;
        while (l > lo && lvl_[l - 1] > v - 6.f) l--;
        while (r < hi - 1 && lvl_[r + 1] > v - 6.f) r++;
        if (l <= lo || r >= hi - 1) continue;  // runs into the edge: not a whole line
        const float width = (float)((r - l + 1) * binHz);
        if (width > kMaxWidthHz) { k = r; continue; }
        // parabolic interpolation of the centre
        float a = lvl_[k - 1], b = v, c = lvl_[k + 1];
        float den = a - 2 * b + c;
        float d = std::fabs(den) > 1e-6f ? std::clamp(0.5f * (a - c) / den, -0.5f, 0.5f) : 0.f;
        float sb = 0;
        int nsb = 0;
        for (int j = 3; j <= 8; j++)
            for (int i : {k - j, k + j}) {
                if (i < lo || i >= hi) continue;
                const float expect = std::max(floor_[i], v + hannLeakDb(j));
                sb += std::max(0.f, lvl_[i] - expect);
                nsb++;
            }
        peaks.push_back({centerHz + (k + d - n / 2) * binHz, width, v, v - floor_[k], nsb ? sb / nsb : 99.f, false});
        k = r;
    }

    const int rl = relevel_.load();
    if (rl > 0) relevel_.store(rl - 1);
    const bool relevel = rl == 1;
    addView(viewLo, viewHi);
    // after a gain change the levels of lines out of view are unknown until they are seen again
    if (relevel)
        for (auto& c : cands_)
            if (c.hz < viewLo || c.hz > viewHi) c.levelKnown = false;
    const double tol = std::max(kMatchHz, 2 * binHz);
    auto inView = [&](double hz) { return hz >= viewLo && hz <= viewHi && !(hz > dcViewLo && hz < dcViewHi); };
    block_++;
    if (!autoOn)  // the automatic part is off: only the marked lines are followed
        cands_.erase(std::remove_if(cands_.begin(), cands_.end(), [](const Cand& c) { return !c.manual; }), cands_.end());
    for (auto& c : cands_) {
        if (!inView(c.hz)) continue;
        c.inView++;
        c.lastBlock = block_;
        Peak* best = nullptr;
        // a wobbling line (switching supply) moves its centre by a part of its width
        const double t = std::max(tol, 1.0 * c.width);
        for (auto& p : peaks)
            if (!p.used && std::fabs(p.hz - c.hz) <= t && (!best || std::fabs(p.hz - c.hz) < std::fabs(best->hz - c.hz))) best = &p;
        // a retune smaller than the matching distance cannot tell a fixed line from one that moves
        const bool retuned = std::llabs(centerHz - c.lastCenter) > t;
        if (best && retuned) {
            // the same absolute frequency under another stick centre: a signal on the air, not of the stick
            c.tuneHits = 0;
            c.fixedHits++;
        }
        // its old place must be clearly inside the view and empty down to the noise floor
        const int oldBin = (int)std::lround((c.hz - (double)centerHz) / binHz) + n / 2;
        const bool emptyThere = oldBin >= lo + 5 && oldBin < hi - 5 && lvl_[oldBin] - floor_[oldBin] < 3.f;
        if (!best && retuned && !c.manual && emptyThere) {
            // Not where it was, but at the same place relative to the stick centre (and its old place
            // is in view and empty): a line made inside the receiver, it moves with the tuning
            const double target = (double)centerHz + (c.hz - (double)c.lastCenter);
            // and with the same level and width: a line of the receiver keeps them, a station that
            // happens to sit there has its own
            for (auto& p : peaks)
                if (!p.used && std::fabs(p.hz - target) <= tol && std::fabs(p.level - c.level) <= 1.5f && p.width <= c.width + 1.5 * binHz &&
                    (!best || std::fabs(p.hz - target) < std::fabs(best->hz - target))) best = &p;
            if (best) {
                // a fixed hit earlier was a peak that happened to sit at the old place: the line has
                // moved with the tuning again since, so that one does not count against it any more
                c.fixedHits = 0;
                c.tuneHits++;
                c.hz = best->hz;  // follows the tuning
            }
        }
        if (best) c.lastCenter = centerHz;
        if (!best && c.manual && !c.levelKnown) {
            // a marked line can be weaker than the automatic peaks need (6 dB against 10): after a
            // restart its level is read at its place
            const int k0 = (int)std::lround((c.hz - (double)centerHz) / binHz) + n / 2, w = std::max(1, (int)(0.5 * c.width / binHz));
            float lv = -1e9f, fl = 0;
            for (int i = std::max(lo, k0 - w); i <= std::min(hi - 1, k0 + w); i++)
                if (lvl_[i] > lv) { lv = lvl_[i]; fl = floor_[i]; }
            if (lv - fl >= kManualPromDb && lv <= c.capDb) { c.level = lv; c.levelKnown = true; }
        }
        if (!best) {
            c.presence *= 0.9f;
            c.gone++;
            continue;
        }
        best->used = true;
        c.presence = 0.9f * c.presence + 0.1f;
        c.gone = 0;
        const float a = 0.2f;
        double dh = best->hz - c.hz;
        c.hz += a * dh;
        c.hzVar = (1 - a) * (c.hzVar + a * dh * dh);
        float dl = best->level - c.level;
        // a confirmed spur keeps its learned level against a signal on top of it (that is
        // what lets the notch step aside); a gain change (relevel) takes the new level at once
        if ((relevel || !c.levelKnown) && best->level > c.capDb) {
            // a line of the factory calibration far stronger than the stick made it with the input
            // terminated: a signal on the air sits on it now. Its level is not taken (the line is not
            // notched until it is seen at its own level again).
            c.levelKnown = false;
        } else if (relevel || !c.levelKnown) {
            c.level = best->level;
            c.levelKnown = true;
            c.shiftN = 0;
        } else if (!c.confirmed || std::fabs(dl) <= 3.f) {
            c.level += a * dl;
            c.levelVar = (1 - a) * (c.levelVar + a * dl * dl);
            c.shiftN = 0;
        } else {
            // a confirmed line off its level: a signal on top of it, or the line itself changed. Steady
            // at the new level for 8 blocks (4 s): the line's new level.
            if (c.shiftN == 0) { c.shiftMin = c.shiftMax = best->level; }
            c.shiftMin = std::min(c.shiftMin, best->level);
            c.shiftMax = std::max(c.shiftMax, best->level);
            if (c.shiftMax - c.shiftMin > 4.f) c.shiftN = 0;
            else if (++c.shiftN >= 8) { c.level = best->level; c.levelVar = 0; c.shiftN = 0; }
        }
        c.width += a * (best->width - c.width);
        c.prom += a * (best->prom - c.prom);
        c.sb += a * (best->sb - c.sb);
    }
    for (auto& p : peaks) {
        if (p.used || !autoOn) continue;
        Cand c;
        c.hz = p.hz;
        c.width = p.width;
        c.level = p.level;
        c.prom = p.prom;
        c.sb = p.sb;
        c.inView = 1;
        c.lastCenter = centerHz;
        c.lastBlock = block_;
        cands_.push_back(c);
    }
    // one line, one candidate: a wobbling line can leave several close candidates behind
    std::sort(cands_.begin(), cands_.end(), [](const Cand& a, const Cand& b) { return a.hz < b.hz; });
    for (size_t i = 0; i + 1 < cands_.size();) {
        Cand& a = cands_[i];
        Cand& b = cands_[i + 1];
        if (b.hz - a.hz <= std::max(kMatchHz, 1.0 * std::max(a.width, b.width))) {
            Cand& keep = (a.manual != b.manual) ? (a.manual ? a : b)
                       : (a.confirmed != b.confirmed) ? (a.confirmed ? a : b) : (a.inView >= b.inView ? a : b);
            Cand k = keep;
            k.presence = std::max(a.presence, b.presence);
            cands_[i] = k;
            cands_.erase(cands_.begin() + i + 1);
        } else {
            i++;
        }
    }
    // forget what was not a line after all, and confirmed spurs that went away
    // (and lines not confirmed that were not in view for 5 minutes: the list must not grow without
    // end while the user tunes through the bands)
    const long now = block_;
    cands_.erase(std::remove_if(cands_.begin(), cands_.end(), [now](const Cand& c) {
        if (c.manual) return false;  // marked by hand: stays until removed
        if (c.confirmed) return c.gone >= kGoneBlocks;
        return (c.inView >= 4 && c.presence < 0.5f) || now - c.lastBlock > kForgetBlocks;
    }), cands_.end());
    if (cands_.size() > kMaxCands) {
        std::stable_sort(cands_.begin(), cands_.end(), [](const Cand& a, const Cand& b) {
            return (a.manual ? 2e9f : a.confirmed ? 1e9f : a.presence * a.inView) > (b.manual ? 2e9f : b.confirmed ? 1e9f : b.presence * b.inView);
        });
        cands_.resize(kMaxCands);
    }
    // Unmodulated and steady over a long observation: present in nearly every block, no level change
    // as fading or modulation would bring, a fixed frequency, no wider than a carrier through the
    // window and no sidebands beside it. A station can look like this (an idle carrier), so a line
    // is only taken as interference when it also has a property no station has (classify()).
    for (auto& c : cands_) {
        c.steady = c.inView >= kSteadyBlocks && c.presence >= kPresenceSteady && std::sqrt(c.levelVar) <= 1.f &&
                   std::sqrt(c.hzVar) <= 0.5 * binHz && c.width <= 2.5 * binHz && c.sb <= 2.f;
        c.binHz = binHz;
    }
    classify(autoOn);
#ifdef SPUR_DEBUG
    for (auto& c : cands_)
        if (c.inView > 0 && c.prom > 8)
            fprintf(stderr, "cand %.4f MHz w %.1fk lv %.1f sd %.2f hzsd %.0f prom %.1f pres %.2f in %d st %d cf %d\n", c.hz / 1e6,
                    c.width / 1e3, c.level, std::sqrt(c.levelVar), std::sqrt(c.hzVar), c.prom, c.presence, c.inView, c.steady, c.confirmed);
    fprintf(stderr, "--\n");
#endif

    std::lock_guard<std::mutex> l(mtx_);
    publish();
}

// The confirmed and marked lines as the list for the receivers and the display. Under mtx_.
void SpurDetector::publish() {
    std::vector<SpurLine> out;
    const bool autoOn = enabled_.load();
    for (auto& c : cands_)
        if (c.confirmed && c.levelKnown && (c.manual || autoOn)) out.push_back({c.hz, c.width, c.level, c.manual, c.factory});
    std::sort(out.begin(), out.end(), [](const SpurLine& a, const SpurLine& b) { return a.hz < b.hz; });
    // pieces of one wobbling line (overlapping) become one line spanning both
    std::vector<SpurLine> merged;
    for (auto& o : out) {
        if (!merged.empty()) {
            SpurLine& m = merged.back();
            double lo = m.hz - m.widthHz / 2, hi = m.hz + m.widthHz / 2;
            if (o.hz - o.widthHz / 2 <= hi) {
                hi = std::max(hi, o.hz + o.widthHz / 2.0);
                m.hz = (lo + hi) / 2;
                m.widthHz = (float)(hi - lo);
                m.levelDb = std::max(m.levelDb, o.levelDb);
                m.manual = m.manual || o.manual;
                m.factory = m.factory && o.factory;  // by hand wins: shown as marked
                continue;
            }
        }
        merged.push_back(o);
    }
    out = std::move(merged);
    if (out.size() != out_.size()) LOGI("spur filter: %zu spur lines (comb %.1f kHz)", out.size(), combHz_.load() / 1000);
    out_ = std::move(out);
    count_.store((int)out_.size());
    version_.fetch_add(1);
}

// Remembers which parts of the band were seen (merged intervals of absolute frequency).
void SpurDetector::addView(double lo, double hi) {
    views_.push_back({lo, hi});
    std::sort(views_.begin(), views_.end());
    std::vector<std::pair<double, double>> m;
    for (auto& v : views_) {
        if (!m.empty() && v.first <= m.back().second) m.back().second = std::max(m.back().second, v.second);
        else m.push_back(v);
    }
    if (m.size() > 64) m.erase(m.begin(), m.end() - 64);
    views_ = std::move(m);
}

// Automatic lines: a steady, unmodulated line that moves with the stick's tuning (it is made inside
// the receiver) or sits exactly on a harmonic of the stick's 28.8 MHz crystal. Nothing else is
// classified automatically: equal spacing, a channel raster or a steady carrier are what real
// stations have too. A line loses the status as soon as it shows modulation or level changes.
// The comb spacing (display) is only looked for among the lines marked by hand.
void SpurDetector::classify(bool autoOn) {
    const int ppm = ppm_.load();
    for (auto& c : cands_) {
        if (c.manual || !autoOn) continue;
        const bool tuning = c.tuneHits >= 3 && c.fixedHits == 0;
        const bool clock = crystalHarmonic(c.hz, c.binHz, ppm);
        if (!c.confirmed) {
            if (c.steady && (tuning || clock)) c.confirmed = true;
        } else if (c.inView >= kSteadyBlocks && (std::sqrt(c.levelVar) > 2.f || c.sb > 4.f || c.width > 3 * c.binHz || !(tuning || clock))) {
            c.confirmed = false;  // modulation, fading or a station after all
        }
    }
    // comb of the marked lines: n * f0 for the smallest spacing that fits all of them
    std::vector<double> m;
    for (auto& c : cands_) if (c.manual) m.push_back(c.hz);
    double best = 0;
    if (m.size() >= 3) {
        std::sort(m.begin(), m.end());
        const double d = m[1] - m[0];
        for (int k = 1; k <= 12 && best == 0; k++) {
            const double f0 = d / k;
            if (f0 < kMinCombHz) break;
            bool all = true;
            for (double hz : m) { double r = hz / f0; all &= std::fabs(r - std::round(r)) * f0 <= kCombTolHz; }
            if (all) best = f0;
        }
    }
    combHz_.store(best);
}

namespace {
using Guards = std::vector<std::pair<double, double>>;
// The averaged spectrum around a receive channel (SpurDetector::mark and ::carrier): levels in dB,
// the noise floor there, the channel's bins [a, b] and the tests both use.
struct ChanView {
    int n = 0, lo = 0, hi = 0, a = 0, b = 0;
    double binHz = 0, center = 0;
    float floor = 0;
    std::vector<float> lv;
    int bin(double f) const { return (int)std::lround((f - center) / binHz) + n / 2; }
    double freq(int i) const { return center + (i - n / 2) * binHz; }
    // the stick's own DC offset sits in the centre (hidden in the display): nothing to mark there
    bool atDc(int i) const { return std::abs(i - n / 2) <= 6; }
    // real peaks only: a local maximum, not within the Hann window's leakage of a stronger peak
    // nearby (6 dB above its sidelobe envelope); beside a strong carrier its skirt is not a line
    bool peak(int k, float minProm) const {
        if (lv[k] < lv[k - 1] || lv[k] < lv[k + 1] || lv[k] - floor < minProm) return false;
        for (int j = std::max(lo, k - 64); j < std::min(hi, k + 65); j++) {
            const int d = std::abs(j - k);
            if (d < 2 || lv[j] <= lv[k]) continue;
            if (lv[k] < lv[j] + hannLeakDb(d) + 6.f) return false;
        }
        return true;
    }
    bool in(int k, const Guards& g) const {
        for (auto& x : g) if (std::fabs(freq(k) - x.first) <= x.second) return true;
        return false;
    }
    // a tone modulated onto a carrier at centreHz: a peak of about the same level mirrored across it
    // (AM and FM sidebands come in pairs, a whistle beside the carrier does not)
    bool mirrored(int k, double centreHz) const {
        const int m = bin(2 * centreHz - freq(k));
        for (int j = std::max(1, m - 1); j <= std::min(n - 2, m + 1); j++)
            if (j != k && std::fabs(lv[j] - lv[k]) <= 3.f && lv[j] >= lv[j - 1] && lv[j] >= lv[j + 1]) return true;
        return false;
    }    // sidebands on both sides, 300-3000 Hz away, of about the same level: a modulated carrier (a
    // second carrier of the same station: offset-carrier systems in the air band); a whistle beside
    // a station has the station on one side only. Not at the full rate: there the sidebands lie in
    // the carrier's own bin.
    bool modulated(int k) const {
        if (binHz > 500) return false;
        const int d0 = std::max(2, (int)std::ceil(300 / binHz)), d1 = std::max(d0, (int)(3000 / binHz));
        double pl = 0, pr = 0;
        int nl = 0, nr = 0;
        for (int d = d0; d <= d1; d++) {
            if (k - d >= 0) { pl += std::pow(10.0, lv[k - d] / 10.0); nl++; }
            if (k + d < n) { pr += std::pow(10.0, lv[k + d] / 10.0); nr++; }
        }
        if (nl == 0 || nr == 0) return false;
        const double l = 10 * std::log10(pl / nl) - floor, r = 10 * std::log10(pr / nr) - floor;
        return l >= 6 && r >= 6 && std::fabs(l - r) <= 6;
    }
    // level above the median of its surroundings (8 bins each side, its own main lobe left out): a
    // carrier stands far above the modulation around it, a bump in a station's sidebands does not
    float localProm(int k) const {
        std::vector<float> t;
        for (int j = k - 10; j <= k + 10; j++)
            if (j >= 0 && j < n && std::abs(j - k) > 2) t.push_back(lv[j]);
        if (t.empty()) return 0;
        std::nth_element(t.begin(), t.begin() + t.size() / 2, t.end());
        return lv[k] - t[t.size() / 2];
    }
};
}  // namespace

// The channel [loHz, hiHz] in the averaged spectrum (under mtx_). NoData: no spectrum of it yet.
static int channelView(const std::vector<float>& snap, int64_t snapCenter, uint32_t snapFs, int snapFrames, int framesNeeded,
                       double loHz, double hiHz, ChanView& v) {
    if (!std::isfinite(loHz) || !std::isfinite(hiHz) || loHz <= 0 || hiHz <= loHz) return SpurMark::NoData;
    v.n = (int)snap.size();
    if (v.n < 4 * kSeg || snapFrames < framesNeeded || snapFs == 0) return SpurMark::NoData;
    v.binHz = (double)snapFs / v.n;
    v.center = (double)snapCenter;
    v.lo = (int)(v.n * 0.06);
    v.hi = (int)(v.n * 0.94);
    v.a = std::max(v.lo + 2, v.bin(loHz));
    v.b = std::min(v.hi - 3, v.bin(hiHz));
    if (v.a > v.b) return SpurMark::NoData;  // not in the band received now
    v.lv.resize(v.n);
    for (int i = 0; i < v.n; i++) v.lv[i] = 10.f * std::log10(snap[i] + 1e-20f);
    // noise floor around the place: 25th percentile of the neighbouring segments
    const int c0 = std::clamp((v.a + v.b) / 2, 0, v.n - 1);
    const int fLo = std::max(0, c0 - 3 * kSeg), fHi = std::min(v.n, c0 + 3 * kSeg);
    std::vector<float> t(v.lv.begin() + fLo, v.lv.begin() + fHi);
    std::nth_element(t.begin(), t.begin() + t.size() / 4, t.end());
    v.floor = t[t.size() / 4];
    return SpurMark::Ok;
}

SpurDetector::CarrierAt SpurDetector::carrier(double loHz, double hiHz, const std::vector<std::pair<double, double>>& guards) const {
    CarrierAt c;
    std::lock_guard<std::mutex> l(mtx_);
    ChanView v;
    if (channelView(snap_, snapCenter_, snapFs_, snapFrames_, kFramesPerBlock, loHz, hiHz, v) != SpurMark::Ok) return c;
    c.known = true;
    int p = -1, g = -1;  // strongest line in the channel; strongest clear line at the tuned frequency
    for (int i = v.a; i <= v.b; i++) {
        if (v.atDc(i) || !v.peak(i, kManualPromDb)) continue;
        if (p < 0 || v.lv[i] > v.lv[p]) p = i;
    }
    if (p < 0) return c;  // no line in the channel
    for (int i = v.a; i <= v.b; i++) {
        if (v.atDc(i) || !v.in(i, guards) || !v.peak(i, kManualPromDb) || v.localProm(i) < kMinPromDb) continue;
        if (i != p && v.mirrored(i, v.freq(p))) continue;  // a sideband of the stronger line
        if (g < 0 || v.lv[i] > v.lv[g]) g = i;
    }
    c.hz = v.freq(g >= 0 ? g : p);
    return c;
}

SpurMark SpurDetector::mark(double loHz, double hiHz, const std::vector<std::pair<double, double>>& guards) {
    SpurMark r;
    if (!std::isfinite(loHz) || !std::isfinite(hiHz) || loHz <= 0 || hiHz <= loHz) return r;  // NoData
    std::lock_guard<std::mutex> l(mtx_);
    ChanView v;
    if (channelView(snap_, snapCenter_, snapFs_, snapFrames_, kFramesPerBlock, loHz, hiHz, v) != SpurMark::Ok) return r;
    if (v.atDc(v.bin(0.5 * (loHz + hiHz)))) { r.code = SpurMark::AtCentre; return r; }
    const std::vector<float>& lv = v.lv;
    const float floor = v.floor;
    const int lo = v.lo, hi = v.hi;
    const double binHz = v.binHz;
    int p = -1;  // the strongest real peak in the channel
    for (int i = v.a; i <= v.b; i++)
        if (!v.atDc(i) && v.peak(i, kManualPromDb) && (p < 0 || lv[i] > lv[p])) p = i;
    int k = p;
    if (!guards.empty() && p >= 0) {
        // a channel with a carrier: the strongest line is taken as the carrier, wherever it lies
        // (tuned beside an AM station, offset carriers, an idle carrier at the channel edge), and so
        // is every line with sidebands on both sides (another carrier of the station). Of the rest
        // the strongest that stands out of its surroundings (a line, not a bump in a station's
        // modulation), is not in a guard, not within a guard's width of a carrier and not a sideband
        // (mirrored across the tuned frequency or a carrier) is marked.
        const double gw = guards[0].second;
        std::vector<int> peaks, carriers = {p};
        for (int i = v.a; i <= v.b; i++)
            if (i != p && !v.atDc(i) && v.peak(i, kManualPromDb) && v.localProm(i) >= kManualPromDb) {
                peaks.push_back(i);
                if (v.modulated(i)) carriers.push_back(i);
            }
        k = -1;
        for (int i : peaks) {
            if (v.in(i, guards)) continue;
            bool skip = false;
            for (int c : carriers) skip |= std::fabs(v.freq(i) - v.freq(c)) <= gw || v.mirrored(i, v.freq(c));
            for (auto& g : guards) skip |= v.mirrored(i, g.first);
            if (skip) continue;
            if (k < 0 || lv[i] > lv[k]) k = i;
        }
        if (k < 0) {
            r.code = SpurMark::AtCarrier;
            r.hz = v.freq(p);
            r.promDb = lv[p] - floor;
            return r;
        }
    }
    if (k < 0) {
        int m = v.a;  // for the report: the strongest bin
        for (int i = v.a; i <= v.b; i++) if (!v.atDc(i) && lv[i] > lv[m]) m = i;
        r.promDb = lv[m] - floor;
        r.code = v.atDc(m) ? SpurMark::AtCentre : SpurMark::NoSignal;
        return r;
    }
    r.promDb = lv[k] - floor;
    // the -6 dB width; the walk also stops at a clearly stronger neighbour (a carrier beside a whistle
    // is not part of its width), not at the ripple on top of a broad signal
    int le = k, ri = k;
    auto within = [&](int i) { return lv[i] > lv[k] - 6.f && lv[i] < lv[k] + 3.f; };
    while (le > lo && within(le - 1)) le--;
    while (ri < hi - 1 && within(ri + 1)) ri++;
    r.widthHz = (float)((ri - le + 1) * binHz);
    float y0 = lv[k - 1], y1 = lv[k], y2 = lv[k + 1], den = y0 - 2 * y1 + y2;
    float d = std::fabs(den) > 1e-6f ? std::clamp(0.5f * (y0 - y2) / den, -0.5f, 0.5f) : 0.f;
    r.hz = v.center + (k + d - v.n / 2) * binHz;
    if (r.widthHz > kMaxWidthHz) { r.code = SpurMark::TooWide; return r; }
    for (auto& m : manual_)
        if (std::fabs(m.hz - r.hz) <= std::max(kMatchHz, 0.5 * (m.widthHz + r.widthHz))) { r.code = SpurMark::Already; return r; }
    Cand c;
    c.hz = r.hz; c.width = r.widthHz; c.level = lv[k]; c.prom = r.promDb;
    c.inView = kSteadyBlocks; c.steady = true; c.confirmed = true; c.manual = true;
    c.markHz = r.hz;
    manualAdd_.push_back(c);
    manual_.push_back({r.hz, r.widthHz, lv[k], true});
    r.code = SpurMark::Ok;
    return r;
}

void SpurDetector::addManual(double hz, float widthHz) {
    // values from storage: a damaged one must not become a line (NaN would also break the sorting)
    if (!std::isfinite(hz) || hz <= 0) return;
    if (!std::isfinite(widthHz)) widthHz = 0;
    std::lock_guard<std::mutex> l(mtx_);
    for (auto& m : manual_) if (std::fabs(m.hz - hz) <= kMatchHz) return;
    Cand c;
    c.hz = hz; c.width = std::clamp(widthHz, 100.f, kMaxWidthHz);
    c.inView = kSteadyBlocks; c.steady = true; c.confirmed = true; c.manual = true;
    c.levelKnown = false;  // the level is taken when the line is next in view
    c.markHz = hz;
    manualAdd_.push_back(c);
    manual_.push_back({hz, c.width, 0.f, true});
}

void SpurDetector::removeManual(double hz) {
    if (!std::isfinite(hz)) return;
    std::lock_guard<std::mutex> l(mtx_);
    manual_.erase(std::remove_if(manual_.begin(), manual_.end(), [&](const SpurLine& m) { return std::fabs(m.hz - hz) <= kMatchHz; }), manual_.end());
    manualDel_.push_back(hz);
}

void SpurDetector::setFactory(const std::vector<SpurLine>& lines) {
    std::lock_guard<std::mutex> l(mtx_);
    factoryReplace_ = true;
    factoryAdd_.clear();
    for (auto& f : lines) {
        if (!std::isfinite(f.hz) || f.hz <= 0) continue;  // a damaged stored value
        Cand c;
        c.hz = f.hz;
        c.width = std::clamp(std::isfinite(f.widthHz) ? f.widthHz : 0.f, 100.f, kMaxWidthHz);
        c.inView = kSteadyBlocks; c.steady = true; c.confirmed = true; c.manual = true; c.factory = true;
        // the level of the calibration is that of a terminated input at another gain: taken anew
        // when the line is next in view
        c.levelKnown = false;
        c.markHz = f.hz;
        // the calibration ran at the highest gain: the stick never makes the line much stronger
        if (std::isfinite(f.levelDb) && f.levelDb < 0) c.capDb = f.levelDb + kFactoryCapDb;
        factoryAdd_.push_back(c);
    }
    factoryN_.store((int)factoryAdd_.size());
}

std::vector<SpurLine> SpurDetector::manualLines() const {
    std::lock_guard<std::mutex> l(mtx_);
    return manual_;
}

void SpurDetector::setFiltered(const std::vector<double>& absHz, std::vector<std::pair<double, double>> keep) {
    std::lock_guard<std::mutex> l(mtx_);
    filtered_ = absHz;
    keep_ = std::move(keep);
}

// a marked line in the guard of the tuned station (under mtx_)
bool SpurDetector::kept(const SpurLine& s) const {
    if (!s.manual) return false;
    for (auto& k : keep_) if (std::fabs(s.hz - k.first) <= k.second + 0.5 * s.widthHz) return true;
    return false;
}

// The cancellers report the frequency they were given (the listed line's, a little older at most): a
// line matches only within its own width, so a neighbour of a removed line is not taken for it.
static bool isFiltered(const std::vector<double>& f, const SpurLine& s) {
    for (double hz : f) if (std::fabs(hz - s.hz) <= 0.5 * s.widthHz + 100.0) return true;
    return false;
}

std::vector<SpurDetector::Active> SpurDetector::active() const {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Active> a;
    for (auto& s : out_) a.push_back({s.hz, s.widthHz, s.levelDb, s.manual, !kept(s) && isFiltered(filtered_, s), s.factory});
    return a;
}

void SpurDetector::hide(float* db, int n, int64_t centerHz, uint32_t fs, bool all) const {
    if (centerHz == 0 || fs == 0) return;
    std::lock_guard<std::mutex> l(mtx_);
    const double binHz = (double)fs / n;
    for (auto& s : out_) {
        if (!all && !isFiltered(filtered_, s)) continue;  // not removed from the signal: not hidden either
        if (kept(s)) continue;  // marked on the tuned station's carrier: the station stays visible
        double k = (s.hz - centerHz) / binHz + n / 2;
        double half = s.widthHz / 2 / binHz + 1.5;
        int a = (int)std::floor(k - half) - 1, b = (int)std::ceil(k + half) + 1;
        if (a < 0 || b >= n) continue;
        for (int i = a + 1; i < b; i++) {
            float t = (float)(i - a) / (b - a);
            db[i] = db[a] + t * (db[b] - db[a]);
        }
    }
}

// ---------------------------------------------------------------- canceller

void SpurCanceller::setSpurs(const std::vector<SpurLine>& rel) {
    std::vector<Notch> next;
    next.reserve(rel.size());
    for (auto& s : rel) {
        Notch* old = nullptr;
        for (auto& o : notches_)
            if (!o.used && std::fabs(o.relHz - s.hz) < kMatchHz) { old = &o; break; }
        Notch nt;
        if (old) {
            old->used = true;
            nt = *old;
            nt.fll -= (float)(s.hz - old->relHz);  // keep the tracked frequency where it is
            float p = dbToPow(s.levelDb);
            if (nt.pow > 0 && nt.ref > 0) nt.ref *= p / nt.pow;  // gain change: the reference follows
            nt.pow = p;
        } else {
            nt.pow = dbToPow(s.levelDb);
        }
        nt.relHz = s.hz;
        nt.width = s.widthHz;
        nt.manual = s.manual;
        nt.used = false;
        next.push_back(nt);
    }
    notches_ = std::move(next);
}

void SpurCanceller::reset() {
    notches_.clear();
    working_.clear();
    active_ = 0;
}

bool SpurCanceller::occupied(double relHz, float width) const {
    const double half = 0.5 * width + 1000.0;
    for (auto& o : occupied_)
        if (relHz + half >= o.first && relHz - half <= o.second) return true;
    return false;
}

// A notch may work on this line: not on the stick's DC offset and its residue (5 kHz), inside the band,
// narrow enough; an automatic line never inside the decoder's spectrum, a marked one wherever it is.
bool SpurCanceller::eligible(const Notch& nt, float fs) const {
    return std::fabs(nt.relHz) >= 5000.0 && std::fabs(nt.relHz) <= 0.48 * fs && nt.width <= SpurDetector::kMaxWidthHz &&
           (nt.manual || !occupied(nt.relHz, nt.width));
}

void SpurCanceller::processWide(cf* x, size_t n, float fs) {
    active_ = 0;
    working_.clear();
    if (notches_.empty() || n == 0) return;
    constexpr int K = 64;                     // samples per loop update
    const float fsB = fs / K;
    const float aShort = 1.f - std::exp(-1.f / (0.01f * fsB));
    const float aLong = 1.f - std::exp(-1.f / (5.f * fsB));
    const float aLock = 1.f - std::exp(-1.f / (0.02f * fsB));
    const int warmBlocks = (int)(0.2f * fsB);
    const int newLevelBlocks = (int)(4.f * fsB);
    const float aNl = 1.f - std::exp(-1.f / (0.5f * fsB));
    // at most kMaxWide notches, the strongest lines (a 100 kHz comb puts 20 into the band; each
    // costs about 2 % of a phone core at 2.4 MS/s)
    auto eligible = [&](const Notch& nt) { return this->eligible(nt, fs); };
    constexpr int kMaxWide = 8;
    float minPow = 0;
    {
        std::vector<float> p;
        for (auto& nt : notches_) if (eligible(nt)) p.push_back(nt.pow);
        if ((int)p.size() > kMaxWide) {
            std::nth_element(p.begin(), p.begin() + (kMaxWide - 1), p.end(), std::greater<float>());
            minPow = p[kMaxWide - 1];
        }
    }
    int used = 0;
    for (auto& nt : notches_) {
        const double f0 = nt.relHz;           // relative to the stick centre = 0 Hz here
        if (!eligible(nt) || nt.pow < minPow || used >= kMaxWide) {
            nt.warm = 0;
            continue;
        }
        used++;
        const float bt = std::clamp(0.01f * nt.width, 30.f, 150.f);
        const float alpha = 1.f - std::exp(-(float)kTwoPi * bt / fs);
        const float lpHz = std::clamp(nt.width, 1000.f, 5000.f);
        const float aLp = 1.f - std::exp(-(float)kTwoPi * lpHz / fs);
        // loop at the block rate (rad per block)
        const float zeta = 0.707f, wnT = 2.f * (0.2f * lpHz) / (zeta + 1.f / (4 * zeta)) / fsB;
        const float kp = 2 * zeta * wnT, ki = wnT * wnT;
        const float fllMax = std::clamp(1.0f * nt.width, 300.f, 5000.f);
        const float toRadB = (float)(kTwoPi / fsB);
        const cf step0 = std::polar(1.f, (float)(kTwoPi * f0 / fs));
        cf ph = nt.ph, e = nt.e, lp = nt.lp;
        float frB = nt.fll * toRadB;
        bool working = false;
        for (size_t i0 = 0; i0 < n; i0 += K) {
            // checks and loop once per block
            float p = std::norm(e);
            nt.ePow += aShort * (p - nt.ePow);
            if (nt.warm < warmBlocks) {
                nt.warm++;
                nt.ref = nt.ref > 0 && nt.warm > 1 ? nt.ref + (p - nt.ref) / nt.warm : p;
            } else if (!nt.bypass) {
                nt.ref += aLong * (p - nt.ref);
            }
            if (!nt.bypass && nt.ePow > 4.f * nt.ref && nt.warm >= warmBlocks) {
                nt.bypass = true;
                nt.newLevel = 0;
            } else if (nt.bypass && nt.ePow < 2.f * nt.ref) {
                nt.bypass = false;
            } else if (nt.bypass) {
                // stepped aside: a station keys up and down, fades, is modulated; a line that just got
                // stronger stays where it is. Steady for 4 s (std <= 2 dB): the line's new level.
                const float l = 10.f * std::log10(nt.ePow + 1e-30f);
                if (nt.newLevel == 0) { nt.nlMean = l; nt.nlVar = 0; }
                const float d = l - nt.nlMean;
                nt.nlMean += aNl * d;
                nt.nlVar = (1 - aNl) * (nt.nlVar + aNl * d * d);
                if (nt.nlVar > 4.f) nt.newLevel = 1;
                else if (++nt.newLevel > newLevelBlocks) {
                    nt.ref = nt.ePow;
                    nt.pow = nt.ePow;
                    nt.bypass = false;
                }
            }
            const bool present = nt.ref > 0.1f * nt.pow && nt.ref < 10.f * nt.pow;
            float err = dsp::fastAtan2(lp.imag(), lp.real());
            float dB = frB;
            if (!nt.bypass) {
                nt.lock += aLock * (std::cos(err) - nt.lock);
                frB = std::clamp(frB + ki * err, -fllMax * toRadB, fllMax * toRadB);
                dB = frB + kp * err;
            }
            const cf step = step0 * std::polar(1.f, dB / K);
            const bool on = !nt.bypass && present && nt.lock > 0.5f && nt.warm >= warmBlocks;
            const size_t end = std::min(n, i0 + K);
            if (on) {
                for (size_t i = i0; i < end; i++) {
                    cf b = x[i] * std::conj(ph);
                    e += alpha * (b - e);
                    lp += aLp * (b - lp);
                    x[i] -= e * ph;
                    ph *= step;
                }
                working = true;
            } else {
                for (size_t i = i0; i < end; i++) {
                    cf b = x[i] * std::conj(ph);
                    e += alpha * (b - e);
                    lp += aLp * (b - lp);
                    ph *= step;
                }
            }
            ph /= std::abs(ph);
        }
        nt.lp = lp;
        nt.fll = frB / toRadB;
        nt.ph = ph;
        nt.e = e;
        if (working) { active_++; working_.push_back(nt.relHz); }
    }
}

void SpurCanceller::processCu8(uint8_t* cu8, size_t nBytes, float fs) {
    const size_t n = nBytes / 2;
    // nothing that may be notched here (e.g. only automatic lines while ADS-B or 433 MHz use the
    // whole band): the band is not even converted
    const bool any = std::any_of(notches_.begin(), notches_.end(), [&](const Notch& nt) { return eligible(nt, fs); });
    if (!any || n == 0) {
        active_ = 0;
        working_.clear();
        for (auto& nt : notches_) nt.warm = 0;
        return;
    }
    if (wideBuf_.size() < n) wideBuf_.resize(n);
    cf* x = wideBuf_.data();
    cu8ToComplex(cu8, x, n);
    converted_ += n;
    processWide(x, n, fs);
    if (active_ == 0) return;
    uint32_t r = dither_;
    auto dith = [&r] { r = r * 1664525u + 1013904223u; return (float)(r >> 8) * (1.f / 16777216.f) - 0.5f; };
    for (size_t i = 0; i < n; i++) {
        long vi = std::lround(x[i].real() * 128.f + 127.4f + dith());
        long vq = std::lround(x[i].imag() * 128.f + 127.4f + dith());
        cu8[2 * i] = (uint8_t)std::clamp(vi, 0L, 255L);
        cu8[2 * i + 1] = (uint8_t)std::clamp(vq, 0L, 255L);
    }
    dither_ = r;
}

// ---------------------------------------------------------------- marked lines in the analog channel

void ChannelSpurs::setLines(const std::vector<SpurLine>& rel) {
    std::vector<Notch> next;
    for (auto& s : rel) {
        if (!s.manual) continue;  // an automatic line is never removed inside the channel
        Notch* old = nullptr;
        for (auto& o : notches_)
            if (!o.used && std::fabs(o.relHz - s.hz) < kMatchHz) { old = &o; break; }
        Notch nt;
        const float p = dbToPow(s.levelDb);
        if (old) {
            old->used = true;
            nt = *old;
            nt.fll -= (float)(s.hz - old->relHz);  // the detector followed a drift: the loop stays on the line
            if (nt.pow > 0 && nt.ref > 0) nt.ref *= p / nt.pow;  // gain change: the reference follows
        }
        nt.relHz = s.hz;
        nt.width = s.widthHz;
        nt.pow = p;
        nt.used = false;
        next.push_back(nt);
    }
    notches_ = std::move(next);
}

void ChannelSpurs::reset() {
    notches_.clear();
    removed_.clear();
    working_ = 0;
    fs_ = 0;
}

void ChannelSpurs::process(cf* x, size_t n, float fs, double tunedHz, const ChannelBand& band) {
    working_ = 0;
    removed_.clear();
    if (notches_.empty() || n == 0 || !(fs > 0)) return;
    // another rate (demodulator or input change) or another station: every loop starts afresh, its
    // state belongs to the old sample stream. Small changes (the AFC) are followed by the loop.
    if (fs != fs_ || std::fabs(tunedHz - tuned_) > 1000.0) {
        for (auto& nt : notches_) nt.restart();
        fs_ = fs;
    }
    tuned_ = tunedHz;
    // the lines in the passband, the strongest first; the others are removed by the channel filter.
    // A line in a guard is the station's own carrier or centre: left alone, and not reported.
    std::vector<Notch*> in;
    for (auto& nt : notches_) {
        const double f = nt.relHz - tunedHz;
        if (!band.contains(f, nt.width) || std::fabs(f) > 0.48 * fs) {
            removed_.push_back(nt.relHz);
            nt.restart();
            continue;
        }
        if (band.guarded(f, nt.width)) {
            nt.restart();
            continue;
        }
        in.push_back(&nt);
    }
    std::stable_sort(in.begin(), in.end(), [](const Notch* a, const Notch* b) { return a->pow > b->pow; });
    for (size_t i = kMax; i < in.size(); i++) in[i]->restart();  // bounded cost: at most kMax notches
    if (in.size() > (size_t)kMax) in.resize(kMax);

    constexpr int K = 8;  // samples per loop update
    const float fsB = fs / K;
    const float aShort = 1.f - std::exp(-1.f / (0.01f * fsB));
    const float aLong = 1.f - std::exp(-1.f / (5.f * fsB));
    const float aLock = 1.f - std::exp(-1.f / (0.02f * fsB));
    const float aNl = 1.f - std::exp(-1.f / (0.5f * fsB));
    const int warmBlocks = (int)(0.2f * fsB), newLevelBlocks = (int)(4.f * fsB);
    const float aPow = 1.f - std::exp(-1.f / (0.1f * fsB));
    for (Notch* np : in) {
        Notch& nt = *np;
        // the estimate that is subtracted is very narrow (30-150 Hz): it takes the line and almost
        // nothing of the signal around it. The loop's phase detector sees the line through a two-pole
        // lowpass about as wide as the line: inside a channel the station's carrier can be a few
        // hundred Hz away and stronger than the line, it must not pull the loop.
        const float bt = std::clamp(0.01f * nt.width, 30.f, 150.f);
        const float alpha = 1.f - std::exp(-(float)kTwoPi * bt / fs);
        const float lpHz = std::clamp(nt.width, 200.f, std::min(2000.f, 0.25f * fsB));
        const float aLp = 1.f - std::exp(-(float)kTwoPi * lpHz / fs);
        const float zeta = 0.707f, wnT = 2.f * (0.2f * lpHz) / (zeta + 1.f / (4 * zeta)) / fsB;
        const float kp = 2 * zeta * wnT, ki = wnT * wnT;
        const float fllMax = std::clamp(nt.width, 300.f, 2000.f);  // the loop must not wander off to a station
        const float toRadB = (float)(kTwoPi / fsB);
        const double f0 = nt.relHz - tunedHz;
        const cf step0 = std::polar(1.f, (float)(kTwoPi * f0 / fs));
        // the check: a band a quarter of the line's width (30-300 Hz) at the listed frequency, through
        // two poles; a carrier 700 Hz away is 20-50 dB down there, the same before and after the notch
        const float aM = 1.f - std::exp(-(float)kTwoPi * std::clamp(0.25f * nt.width, 30.f, 300.f) / fsB);
        cf ph = nt.ph, e = nt.e, lp = nt.lp, lp2 = nt.lp2, pn = nt.pn;
        float frB = std::clamp(nt.fll, -fllMax, fllMax) * toRadB;
        bool on = false;
        for (size_t i0 = 0; i0 < n; i0 += K) {
            const float p = std::norm(e);
            nt.ePow += aShort * (p - nt.ePow);
            if (nt.warm < warmBlocks) {
                nt.warm++;
                nt.ref = nt.ref > 0 && nt.warm > 1 ? nt.ref + (p - nt.ref) / nt.warm : p;
            } else if (!nt.bypass) {
                nt.ref += aLong * (p - nt.ref);
            }
            if (!nt.bypass && nt.ePow > 4.f * nt.ref && nt.warm >= warmBlocks) {
                nt.bypass = true;  // 6 dB more at the line: a signal sits on it, step aside
                nt.newLevel = 0;
            } else if (nt.bypass && nt.ePow < 2.f * nt.ref) {
                nt.bypass = false;
            } else if (nt.bypass) {
                // a station keys, fades and is modulated; a line that got stronger stays where it is:
                // steady for 4 s (std <= 2 dB) is the line's new level
                const float l = 10.f * std::log10(nt.ePow + 1e-30f);
                if (nt.newLevel == 0) { nt.nlMean = l; nt.nlVar = 0; }
                const float d = l - nt.nlMean;
                nt.nlMean += aNl * d;
                nt.nlVar = (1 - aNl) * (nt.nlVar + aNl * d * d);
                if (nt.nlVar > 4.f) nt.newLevel = 1;
                else if (++nt.newLevel > newLevelBlocks) {
                    nt.ref = nt.pow = nt.ePow;
                    nt.bypass = false;
                }
            }
            // the line must be there: not far below the level the detector saw (switched off) and
            // not far above it (buried in a station)
            const bool present = nt.ref > 0.1f * nt.pow && nt.ref < 10.f * nt.pow;
            const float err = dsp::fastAtan2(lp2.imag(), lp2.real());
            float dB = frB;
            if (!nt.bypass) {  // a signal on the line would pull the loop away: hold it meanwhile
                nt.lock += aLock * (std::cos(err) - nt.lock);
                frB = std::clamp(frB + ki * err, -fllMax * toRadB, fllMax * toRadB);
                dB = frB + kp * err;
            }
            const cf step = step0 * std::polar(1.f, dB / K);
            on = !nt.bypass && present && nt.lock > 0.5f && nt.warm >= warmBlocks;
            const size_t end = std::min(n, i0 + K);
            cf sIn{0, 0}, sOut{0, 0};
            for (size_t i = i0; i < end; i++) {
                const cf b = x[i] * std::conj(ph);
                e += alpha * (b - e);
                lp += aLp * (b - lp);
                lp2 += aLp * (lp - lp2);
                sIn += x[i] * std::conj(pn);
                if (on) x[i] -= e * ph;
                sOut += x[i] * std::conj(pn);
                ph *= step;
                pn *= step0;
            }
            const float inv = 1.f / (float)(end - i0);
            nt.in1 += aM * (sIn * inv - nt.in1);
            nt.in2 += aM * (nt.in1 - nt.in2);
            nt.out1 += aM * (sOut * inv - nt.out1);
            nt.out2 += aM * (nt.out1 - nt.out2);
            nt.pIn += aPow * (std::norm(nt.in2) - nt.pIn);
            nt.pOut += aPow * (std::norm(nt.out2) - nt.pOut);
            nt.measured = on ? nt.measured + 1 : 0;
            ph /= std::abs(ph);
            pn /= std::abs(pn);
        }
        if (!std::isfinite(e.real()) || !std::isfinite(e.imag()) || !std::isfinite(lp2.real()) || !std::isfinite(lp2.imag()) ||
            !std::isfinite(ph.real()) || !std::isfinite(ph.imag()) || !std::isfinite(nt.ref) || !std::isfinite(nt.pIn) || !std::isfinite(nt.pOut)) {
            nt.restart();  // a sample that was not a number: start afresh rather than carry it on
            continue;
        }
        nt.lp = lp;
        nt.lp2 = lp2;
        nt.fll = frB / toRadB;
        nt.ph = ph;
        nt.pn = pn;
        nt.e = e;
        // removed: the notch is on, has been for 0.3 s (the measurement settled), and the line's
        // frequency carries at least 10 dB less after it than before it
        const bool working = on && nt.measured >= (int)(0.3f * fsB) && nt.pIn > 0 && nt.pOut <= 0.1f * nt.pIn;
        if (working) {
            working_++;
            removed_.push_back(nt.relHz);
        }
    }
}
