// SPDX-License-Identifier: GPL-2.0-or-later
// Automatic spur filter, see spur_filter.h.
#include "spur_filter.h"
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

// Multiple of the stick's 28.8 MHz crystal. The stick tunes with the same crystal, so its own
// harmonics appear exactly on n x 28.8 MHz on the receiver's frequency scale whatever the crystal's
// error: tolerance is the measurement (a bin), not ppm.
bool crystalHarmonic(double hz, double binHz) {
    double n = std::round(hz / 28.8e6);
    if (n < 1) return false;
    return std::fabs(hz - n * 28.8e6) <= std::max(500.0, binHz);
}

// Envelope of the Hann window's sidelobes, dB below the peak, j bins away (j >= 2.5)
float hannLeakDb(int j) { return -31.5f - 60.f * std::log10(j / 2.5f); }
}  // namespace

// ---------------------------------------------------------------- detector

void SpurDetector::setEnabled(bool on) {
    if (on == enabled_.load()) return;
    enabled_.store(on);
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
    count_.store(0);
    version_.fetch_add(1);
}

void SpurDetector::reset() {
    std::lock_guard<std::mutex> l(mtx_);
    resetReq_ = true;
    out_.clear();
    count_.store(0);
    combHz_.store(0);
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
        for (double hz : manualDel_) {
            cands_.erase(std::remove_if(cands_.begin(), cands_.end(), [&](const Cand& o) {
                return o.manual && std::fabs(o.hz - hz) <= kMatchHz; }), cands_.end());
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
    }
    if (!enabled_.load()) return;
    if ((int)acc_.size() != n || centerHz != accCenter_ || fs != accFs_) {
        acc_.assign(n, 0.f);
        frames_ = 0;
        accCenter_ = centerHz;
        accFs_ = fs;
    }
    for (int i = 0; i < n; i++) acc_[i] += dbToPow(db[i]);
    if (++frames_ < kFramesPerBlock) return;
    block(centerHz, fs);
    std::fill(acc_.begin(), acc_.end(), 0.f);
    frames_ = 0;
}

void SpurDetector::block(int64_t centerHz, uint32_t fs) {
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
    const double tol = std::max(kMatchHz, 2 * binHz);
    auto inView = [&](double hz) { return hz >= viewLo && hz <= viewHi && !(hz > dcViewLo && hz < dcViewHi); };
    block_++;
    for (auto& c : cands_) {
        if (!inView(c.hz)) continue;
        c.inView++;
        c.lastBlock = block_;
        Peak* best = nullptr;
        // a wobbling line (switching supply) moves its centre by a part of its width
        const double t = std::max(tol, 1.0 * c.width);
        for (auto& p : peaks)
            if (!p.used && std::fabs(p.hz - c.hz) <= t && (!best || std::fabs(p.hz - c.hz) < std::fabs(best->hz - c.hz))) best = &p;
        const bool retuned = std::llabs(centerHz - c.lastCenter) > tol;
        if (best && retuned) {
            // the same absolute frequency under another stick centre: a signal on the air, not of the stick
            c.tuneHits = 0;
            c.fixedHits++;
        }
        if (!best && retuned && !c.manual) {
            // Not where it was, but at the same place relative to the stick centre (and its old place
            // is in view and empty): a line made inside the receiver, it moves with the tuning
            const double target = (double)centerHz + (c.hz - (double)c.lastCenter);
            for (auto& p : peaks)
                if (!p.used && std::fabs(p.hz - target) <= tol && (!best || std::fabs(p.hz - target) < std::fabs(best->hz - target))) best = &p;
            if (best) {
                if (c.fixedHits == 0) c.tuneHits++;
                c.hz = best->hz;  // follows the tuning
            }
        }
        if (best) c.lastCenter = centerHz;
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
        if (relevel || !c.levelKnown) {
            c.level = best->level;
            c.levelKnown = true;
        } else if (!c.confirmed || std::fabs(dl) <= 3.f) {
            c.level += a * dl;
            c.levelVar = (1 - a) * (c.levelVar + a * dl * dl);
        }
        c.width += a * (best->width - c.width);
        c.prom += a * (best->prom - c.prom);
        c.sb += a * (best->sb - c.sb);
    }
    for (auto& p : peaks) {
        if (p.used) continue;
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
    classify();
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
    if (enabled_.load())
        for (auto& c : cands_)
            if (c.confirmed && c.levelKnown) out.push_back({c.hz, c.width, c.level, c.manual});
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
void SpurDetector::classify() {
    for (auto& c : cands_) {
        if (c.manual) continue;
        const bool tuning = c.tuneHits >= 2 && c.fixedHits == 0;
        const bool clock = crystalHarmonic(c.hz, c.binHz);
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
    combHarm_.store(best > 0);
}

SpurMark SpurDetector::mark(double hz, double searchHz) {
    SpurMark r;
    if (!std::isfinite(hz) || hz <= 0 || !std::isfinite(searchHz) || searchHz <= 0) return r;  // NoData
    std::lock_guard<std::mutex> l(mtx_);
    const int n = (int)snap_.size();
    if (n < 4 * kSeg || snapFrames_ < kFramesPerBlock || snapFs_ == 0) return r;  // NoData
    const double binHz = (double)snapFs_ / n;
    auto bin = [&](double f) { return (int)std::lround((f - (double)snapCenter_) / binHz) + n / 2; };
    const int lo = (int)(n * 0.06), hi = (int)(n * 0.94);
    int a = std::max(lo + 2, bin(hz - searchHz)), b = std::min(hi - 3, bin(hz + searchHz));
    if (a > b) return r;  // NoData: not in the band received now
    // the stick's own DC offset sits in the centre (hidden in the display): nothing to mark there
    if (std::abs(bin(hz) - n / 2) <= 6) { r.code = SpurMark::AtCentre; return r; }
    std::vector<float> lv(n);
    for (int i = 0; i < n; i++) lv[i] = 10.f * std::log10(snap_[i] + 1e-20f);
    // noise floor around the place: 25th percentile of the neighbouring segments
    const int c0 = std::clamp((a + b) / 2, 0, n - 1);
    const int fLo = std::max(0, c0 - 3 * kSeg), fHi = std::min(n, c0 + 3 * kSeg);
    std::vector<float> t(lv.begin() + fLo, lv.begin() + fHi);
    std::nth_element(t.begin(), t.begin() + t.size() / 4, t.end());
    const float floor = t[t.size() / 4];
    int k = a;
    for (int i = a; i <= b; i++) if (lv[i] > lv[k]) k = i;
    r.promDb = lv[k] - floor;
    if (r.promDb < kManualPromDb) { r.code = SpurMark::NoSignal; return r; }
    if (std::abs(k - n / 2) <= 6) { r.code = SpurMark::AtCentre; return r; }
    int le = k, ri = k;
    while (le > lo && lv[le - 1] > lv[k] - 6.f) le--;
    while (ri < hi - 1 && lv[ri + 1] > lv[k] - 6.f) ri++;
    r.widthHz = (float)((ri - le + 1) * binHz);
    float y0 = lv[k - 1], y1 = lv[k], y2 = lv[k + 1], den = y0 - 2 * y1 + y2;
    float d = std::fabs(den) > 1e-6f ? std::clamp(0.5f * (y0 - y2) / den, -0.5f, 0.5f) : 0.f;
    r.hz = (double)snapCenter_ + (k + d - n / 2) * binHz;
    if (r.widthHz > kMaxWidthHz) { r.code = SpurMark::TooWide; return r; }
    for (auto& m : manual_)
        if (std::fabs(m.hz - r.hz) <= std::max(kMatchHz, 0.5 * (m.widthHz + r.widthHz))) { r.code = SpurMark::Already; return r; }
    Cand c;
    c.hz = r.hz; c.width = r.widthHz; c.level = lv[k]; c.prom = r.promDb;
    c.inView = kSteadyBlocks; c.steady = true; c.confirmed = true; c.manual = true;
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
    manualAdd_.push_back(c);
    manual_.push_back({hz, c.width, 0.f, true});
}

void SpurDetector::removeManual(double hz) {
    if (!std::isfinite(hz)) return;
    std::lock_guard<std::mutex> l(mtx_);
    manual_.erase(std::remove_if(manual_.begin(), manual_.end(), [&](const SpurLine& m) { return std::fabs(m.hz - hz) <= kMatchHz; }), manual_.end());
    manualDel_.push_back(hz);
}

std::vector<SpurLine> SpurDetector::manualLines() const {
    std::lock_guard<std::mutex> l(mtx_);
    return manual_;
}

void SpurDetector::hide(float* db, int n, int64_t centerHz, uint32_t fs) const {
    if (!enabled_.load() || centerHz == 0 || fs == 0) return;
    std::lock_guard<std::mutex> l(mtx_);
    const double binHz = (double)fs / n;
    for (auto& s : out_) {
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

void SpurCanceller::setSpurs(const std::vector<SpurLine>& rel, double combHz, int64_t centerHz) {
    combHz_ = combHz;
    center_ = centerHz;
    std::vector<Notch> next;
    next.reserve(rel.size());
    for (auto& s : rel) {
        Notch* old = nullptr;
        for (auto& o : notches_)
            if (!o.used && std::fabs(o.relHz - s.hz) < kMatchHz) { old = &o; break; }
        Notch nt;
        if (old) {
            old->used = true;
            nt = std::move(*old);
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
        // harmonic number on the comb: the line must sit on n * comb (within its wobble)
        long h = 0;
        if (combHz > 0 && centerHz != 0) {
            double abs = s.hz + (double)centerHz;
            h = std::lround(abs / combHz);
            if (std::fabs(abs - h * combHz) > std::max(kCombTolHz, 0.5 * s.widthHz)) h = 0;
        }
        if (h != nt.harm) nt.repOn = false;
        nt.harm = h;
        next.push_back(std::move(nt));
    }
    notches_ = std::move(next);
}

void SpurCanceller::reset() {
    notches_.clear();
    refHarm_ = 0;
    refOk_ = false;
    active_ = 0;
}

void SpurCanceller::track(const cf* x, size_t n, float fsIn, double tunedHz, float chanBw, const dsp::DecimatorC& dec1) {
    auto off = [&] {
        refOk_ = false;
        refHarm_ = 0;
        for (auto& nt : notches_) nt.repOn = false;
    };
    if (combHz_ <= 0 || center_ == 0 || n == 0) return off();
    // reference: the strongest comb line outside the channel, inside the band, away from DC
    Notch* best = nullptr;
    for (auto& nt : notches_) {
        if (!nt.harm) continue;
        double nom = nt.harm * combHz_ - (double)center_;
        if (std::fabs(nom) < 30000 || std::fabs(nom) > 0.42 * fsIn) continue;
        if (std::fabs(nom - tunedHz) < chanBw / 2 + 30000) continue;
        if (!best || nt.pow > best->pow) best = &nt;
    }
    if (!best) return off();
    if (best->harm != refHarm_) {  // new reference line: start the loop from scratch
        refHarm_ = best->harm;
        refNom_ = refWob_ = cf(1, 0);
        refLp_ = cf(0, 0);
        refFreq_ = 0;
        refSig_ = 0;
        refOk_ = false;
        for (auto& nt : notches_) nt.repOn = false;
    }
    // loop: 2nd order, 10 kHz noise bandwidth (follows the wobble of a switching supply), the
    // phase detector sees the line through a 30 kHz lowpass
    const float zeta = 0.707f, wnT = 2.f * 10000.f / (zeta + 1.f / (4 * zeta)) / fsIn;
    const float kp = 2 * zeta * wnT, ki = wnT * wnT, kf = 0.005f;
    const float aLp = 1.f - std::exp(-(float)kTwoPi * 30000.f / fsIn);
    const float aLock = 1.f - std::exp(-1.f / (0.02f * fsIn));
    const float fMax = (float)(kTwoPi * 20000.0 / fsIn);
    const cf refStep = std::polar(1.f, (float)(kTwoPi * (refHarm_ * combHz_ - (double)center_ - tunedHz) / fsIn));
    struct Rep { Notch* nt; cf step; float ratio; };
    std::vector<Rep> reps;
    for (auto& nt : notches_) {
        bool in = nt.harm && nt.harm != refHarm_ && std::fabs(nt.relHz - tunedHz) <= chanBw / 2 + 2000.f;
        if (!in) { nt.repOn = false; continue; }
        if (!nt.repOn) {
            nt.dec = dec1;
            nt.dec.clearHistory();
            nt.nomPh = nt.wobPh = cf(1, 0);
            nt.w = cf(0, 0);
            nt.repPow = 1;
            nt.repOn = true;
        }
        nt.repIn.resize(n);
        double nom = nt.harm * combHz_ - (double)center_ - tunedHz;
        reps.push_back({&nt, std::polar(1.f, (float)(kTwoPi * nom / fsIn)), (float)nt.harm / (float)refHarm_});
    }
    float lock = refSig_;
    for (size_t i = 0; i < n; i++) {
        refNom_ *= refStep;
        cf z = x[i] * std::conj(refNom_ * refWob_);
        cf prev = refLp_;
        refLp_ += aLp * (z - refLp_);
        float err = dsp::fastAtan2(refLp_.imag(), refLp_.real());
        // frequency-assisted: the rotation of the lowpass output pulls the loop in from a few kHz off
        cf rot = refLp_ * std::conj(prev);
        float df = dsp::fastAtan2(rot.imag(), rot.real());
        refFreq_ = std::clamp(refFreq_ + ki * err + kf * df, -fMax, fMax);
        float d = refFreq_ + kp * err;
        refWob_ *= cf(1.f - 0.5f * d * d, d);
        lock += aLock * (std::cos(err) - lock);
        for (auto& r : reps) {
            Notch& nt = *r.nt;
            nt.nomPh *= r.step;
            float dk = r.ratio * d;
            nt.wobPh *= cf(1.f - 0.5f * dk * dk, dk);
            nt.repIn[i] = nt.nomPh * nt.wobPh;
        }
        if ((i & 511) == 511) {
            refNom_ /= std::abs(refNom_);
            refWob_ /= std::abs(refWob_);
            for (auto& r : reps) {
                r.nt->nomPh /= std::abs(r.nt->nomPh);
                r.nt->wobPh /= std::abs(r.nt->wobPh);
            }
        }
    }
    refNom_ /= std::abs(refNom_);
    refWob_ /= std::abs(refWob_);
    refSig_ = lock;
    // locked: mean cos of the phase error above 0.7 (about 45 degrees)
    refOk_ = lock > 0.7f;
    for (auto& r : reps) {
        Notch& nt = *r.nt;
        nt.rep.resize(n / 2 + 16);
        nt.repN = nt.dec.process(nt.repIn.data(), n, nt.rep.data());
    }
}

void SpurCanceller::process(cf* x, size_t n, float fs, double tunedHz, float chanBw) {
    active_ = 0;
    if (notches_.empty() || n == 0) return;
    chanBw = std::min(chanBw, 0.96f * fs);
    const float protect = std::clamp(0.1f * chanBw, 500.f, 10000.f);
    const float maxB = std::min(0.15f * chanBw, 8000.f);
    // time constants: short (~10 ms) to see a signal appear, long (~5 s) for the spur level
    const float aShort = 1.f - std::exp(-1.f / (0.01f * fs));
    const float aLong = 1.f - std::exp(-1.f / (5.f * fs));
    // reference mode: the replica of each line (from track()) is subtracted with an adaptive
    // complex weight; the weight follows only what is coherent with the replica (the spur),
    // within about 10 Hz, so a station on the same frequency is not taken away
    const float mu = 1.f - std::exp(-(float)kTwoPi * 10.f / fs);
    for (auto& nt : notches_) {
        if (nt.repOn && nt.repN == n && refOk_) {
            for (size_t i = 0; i < n; i++) {
                cf s = nt.rep[i];
                nt.repPow += 0.001f * (std::norm(s) - nt.repPow);
                cf y = x[i] - nt.w * s;
                nt.w += (mu / std::max(nt.repPow, 1e-6f)) * y * std::conj(s);
                x[i] = y;
            }
            active_++;
            continue;
        }
        double f = nt.relHz + nt.fll - tunedHz;
        if (std::fabs(f) > chanBw / 2 + 2000.f || std::fabs(f) > 0.48f * fs) {  // outside: the channel filter does it
            nt.warm = 0;
            continue;
        }
        // the wanted carrier: never touched, unless the user marked this line by hand
        const bool centre = !nt.manual && std::fabs(f) < protect;
        // a line wider than a quarter of the channel cannot be notched without taking the signal
        // with it (that is the reference mode's job): leave it alone
        if (nt.width > 0.25f * chanBw) {
            nt.warm = 0;
            continue;
        }
        // a phase-locked loop follows the line (switching supplies wobble), so the estimate that
        // is subtracted can be very narrow and takes almost nothing from the station around it.
        // The loop's phase detector sees the line through a lowpass about as wide as the line.
        const float bt = std::clamp(0.01f * nt.width, 30.f, 150.f);
        const float alpha = 1.f - std::exp(-(float)kTwoPi * bt / fs);
        const float lpHz = std::clamp(nt.width, 1000.f, std::max(1000.f, 2.f * maxB));
        const float aLp = 1.f - std::exp(-(float)kTwoPi * lpHz / fs);
        const float zeta = 0.707f, wnT = 2.f * (0.2f * lpHz) / (zeta + 1.f / (4 * zeta)) / fs;
        const float kp = 2 * zeta * wnT, ki = wnT * wnT;
        const float aLock = 1.f - std::exp(-1.f / (0.02f * fs));
        // the loop may not wander off the line (it would lock onto the station)
        const float fllMax = std::clamp(1.0f * nt.width, 300.f, std::max(300.f, 0.5f * chanBw));
        const float toRad = (float)(kTwoPi / fs);
        const double f0 = nt.relHz - tunedHz;  // nominal line frequency in the channel
        const cf step0 = std::polar(1.f, (float)(kTwoPi * f0 / fs));
        cf ph = nt.ph, e = nt.e, lp = nt.lp;
        float fr = nt.fll * toRad;
        bool working = false;
        for (size_t i = 0; i < n; i++) {
            cf b = x[i] * std::conj(ph);
            lp += aLp * (b - lp);
            e += alpha * (b - e);
            float p = std::norm(e);
            nt.ePow += aShort * (p - nt.ePow);
            if (nt.warm < (int)(0.2f * fs)) {
                nt.warm++;
                nt.ref = nt.ref > 0 && nt.warm > 1 ? nt.ref + (p - nt.ref) / nt.warm : p;
            } else if (!nt.bypass) {
                nt.ref += aLong * (p - nt.ref);
            }
            // a real signal on the line: step aside (6 dB up), come back below 3 dB
            if (!nt.bypass && nt.ePow > 4.f * nt.ref && nt.warm >= (int)(0.2f * fs)) nt.bypass = true;
            else if (nt.bypass && nt.ePow < 2.f * nt.ref) nt.bypass = false;
            // the line must be there: the learned power not far below the level the detector saw
            // (the spur went away, e.g. the supply was switched off) and not far above it (the
            // line is buried in a station: removing it would take part of the station)
            const bool present = nt.ref > 0.1f * nt.pow && nt.ref < 10.f * nt.pow;
            float err = dsp::fastAtan2(lp.imag(), lp.real());
            float d = 0;
            if (!nt.bypass) {  // a station on the line would pull the loop away: hold it meanwhile
                nt.lock += aLock * (std::cos(err) - nt.lock);
                fr = std::clamp(fr + ki * err, -fllMax * toRad, fllMax * toRad);
                d = fr + kp * err;
            } else {
                d = fr;
            }
            // never into the protected centre
            float fHz = (float)f0 + d / toRad;
            if (!nt.manual && std::fabs(fHz) < protect) d = ((fHz >= 0 ? protect : -protect) - (float)f0) * toRad;
            if (!nt.bypass && !centre && present && nt.lock > 0.5f && nt.warm >= (int)(0.2f * fs)) {
                x[i] -= e * ph;
                working = true;
            }
            ph *= step0 * cf(1.f - 0.5f * d * d, d);
            if ((i & 255) == 255) ph /= std::abs(ph);
        }
        ph /= std::abs(ph);
        nt.lp = lp;
        nt.fll = fr / toRad;
        nt.ph = ph;
        nt.e = e;
        if (working) active_++;
    }
}

void SpurCanceller::processWide(cf* x, size_t n, float fs) {
    active_ = 0;
    if (notches_.empty() || n == 0) return;
    constexpr int K = 64;                     // samples per loop update
    const float fsB = fs / K;
    const float protect = 5000.f;             // stick DC offset and its residue: never a spur
    const float aShort = 1.f - std::exp(-1.f / (0.01f * fsB));
    const float aLong = 1.f - std::exp(-1.f / (5.f * fsB));
    const float aLock = 1.f - std::exp(-1.f / (0.02f * fsB));
    const int warmBlocks = (int)(0.2f * fsB);
    // at most kMaxWide notches, the strongest lines (a 100 kHz comb puts 20 into the band; each
    // costs about 2 % of a phone core at 2.4 MS/s)
    auto eligible = [&](const Notch& nt) {
        return std::fabs(nt.relHz) >= protect && std::fabs(nt.relHz) <= 0.48 * fs && nt.width <= SpurDetector::kMaxWidthHz;
    };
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
            if (!nt.bypass && nt.ePow > 4.f * nt.ref && nt.warm >= warmBlocks) nt.bypass = true;
            else if (nt.bypass && nt.ePow < 2.f * nt.ref) nt.bypass = false;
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
        if (working) active_++;
    }
}

void SpurCanceller::processCu8(uint8_t* cu8, size_t nBytes, float fs) {
    const size_t n = nBytes / 2;
    if (notches_.empty() || n == 0) { active_ = 0; return; }
    if (wideBuf_.size() < n) wideBuf_.resize(n);
    cf* x = wideBuf_.data();
    cu8ToComplex(cu8, x, n);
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
