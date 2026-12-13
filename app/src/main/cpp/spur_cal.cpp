// SPDX-License-Identifier: GPL-2.0-or-later
// Factory calibration, see spur_cal.h.
#include "spur_cal.h"
#include "dsp.h"
#include "libs/kiss_fft/kiss_fft.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr int kSeg = 64;             // bins per segment of the noise floor
constexpr float kWideHz = 25000.f;   // a peak wider than this is a signal, not a line
float pct(std::vector<float> v, float q) {
    if (v.empty()) return 0.f;
    size_t k = std::min(v.size() - 1, (size_t)(q * (float)(v.size() - 1)));
    std::nth_element(v.begin(), v.begin() + (long)k, v.end());
    return v[k];
}
}  // namespace

FactoryCal::FactoryCal() {
    cfg_ = kiss_fft_alloc(kN, 0, nullptr, nullptr);
    win_.resize(kN);
    float sum = 0;
    for (int i = 0; i < kN; i++) {
        win_[i] = 0.5f - 0.5f * std::cos(2 * dsp::kPi * i / (kN - 1));
        sum += win_[i];
    }
    for (auto& w : win_) w /= sum;  // the spectrum's scale: a full-scale tone is ~0 dBFS
    frame_.resize(kN);
    out_.resize(kN);
    acc_.assign(kN, 0.f);
}

FactoryCal::~FactoryCal() { kiss_fft_free(cfg_); }

void FactoryCal::start(uint32_t fs) {
    std::lock_guard<std::mutex> l(mtx_);
    windows_.clear();
    fs_.store(fs);
    doneGen_.store(reqGen_.load());  // nothing asked
}

void FactoryCal::retuned(int64_t centerHz, int skipSamples) {
    reqCenter_.store(centerHz);
    reqSkip_.store(std::max(0, skipSamples));
    reqGen_.fetch_add(1);
}

int FactoryCal::windows() const {
    std::lock_guard<std::mutex> l(mtx_);
    return (int)windows_.size();
}

void FactoryCal::onSamples(const uint8_t* cu8, size_t nBytes) {
    const uint32_t g = reqGen_.load();
    if (g != workGen_) {  // a new centre: start the window afresh
        workGen_ = g;
        center_ = reqCenter_.load();
        skip_ = reqSkip_.load();
        fill_ = 0;
        count_ = 0;
        std::fill(acc_.begin(), acc_.end(), 0.f);
    }
    if (doneGen_.load() == workGen_) return;  // this centre's window is taken
    const size_t n = nBytes / 2;
    size_t i = 0;
    while (i < n) {
        if (skip_ > 0) {
            size_t s = std::min<size_t>((size_t)skip_, n - i);
            skip_ -= (int64_t)s;
            i += s;
            continue;
        }
        size_t take = std::min<size_t>((size_t)(kN - fill_), n - i);
        cu8ToComplex(cu8 + 2 * i, &frame_[fill_], take);
        fill_ += (int)take;
        i += take;
        if (fill_ < kN) continue;
        fill_ = 0;
        for (int k = 0; k < kN; k++) frame_[k] *= win_[k];
        kiss_fft(cfg_, reinterpret_cast<kiss_fft_cpx*>(frame_.data()), reinterpret_cast<kiss_fft_cpx*>(out_.data()));
        for (int k = 0; k < kN; k++) acc_[k] += std::norm(out_[k]);
        if (++count_ < kAvg) continue;
        std::vector<float> db(kN);
        for (int k = 0; k < kN; k++) db[k] = 10.f * std::log10(acc_[(k + kN / 2) % kN] / (float)count_ + 1e-12f);
        Window w = analyse(center_, db, fs_.load());
        {
            std::lock_guard<std::mutex> l(mtx_);
            windows_.push_back(std::move(w));
        }
        doneGen_.store(workGen_);
        return;
    }
}

void FactoryCal::addWindow(int64_t centerHz, const std::vector<float>& db) {
    Window w = analyse(centerHz, db, fs_.load());
    std::lock_guard<std::mutex> l(mtx_);
    windows_.push_back(std::move(w));
}

FactoryCal::Window FactoryCal::analyse(int64_t center, const std::vector<float>& db, uint32_t fs) {
    Window w{center, {}, 0.f, false};
    const int n = (int)db.size();
    if (n < 4 * kSeg || fs == 0) return w;
    const double binHz = (double)fs / n;
    const int c = n / 2, half = (int)(kUsable * n);
    const int lo = std::max(1, c - half), hi = std::min(n - 1, c + half);
    // noise floor per segment (25th percentile), so a line or a station does not lift it
    std::vector<float> floor(n, 0.f), segs;
    for (int s = lo; s < hi; s += kSeg) {
        const int e = std::min(hi, s + kSeg);
        std::vector<float> v;
        for (int k = s; k < e; k++) if (std::abs(k - c) > kDcBins) v.push_back(db[k]);
        const float f = v.empty() ? (segs.empty() ? -120.f : segs.back()) : pct(v, 0.25f);
        segs.push_back(f);
        for (int k = s; k < e; k++) floor[k] = f;
    }
    w.floor = pct(segs, 0.5f);
    for (int k = lo + 2; k < hi - 2; k++) {
        if (std::abs(k - c) <= kDcBins) continue;
        if (!(db[k] >= db[k - 1] && db[k] > db[k + 1])) continue;
        const float prom = db[k] - floor[k];
        if (prom < kPromDb) continue;
        int le = k, ri = k;
        while (le > lo && db[le - 1] > db[k] - 6.f) le--;
        while (ri < hi - 1 && db[ri + 1] > db[k] - 6.f) ri++;
        const float width = (float)((ri - le + 1) * binHz);
        if (width > kWideHz) w.wide = true;
        if (width <= kMaxWidthHz) {
            const float y0 = db[k - 1], y1 = db[k], y2 = db[k + 1], den = y0 - 2 * y1 + y2;
            const float d = std::fabs(den) > 1e-6f ? std::clamp(0.5f * (y0 - y2) / den, -0.5f, 0.5f) : 0.f;
            w.peaks.push_back({(k + d - c) * binHz, width, db[k], prom});
        }
        k = std::max(k, ri);  // one peak per plateau
    }
    return w;
}

FactoryCal::Result FactoryCal::finish() const {
    std::lock_guard<std::mutex> l(mtx_);
    Result r;
    const uint32_t fs = fs_.load();
    const double binHz = (double)fs / kN, tol = 1.5 * binHz;
    const double usable = kUsable * fs - 2 * binHz, dc = (kDcBins + 1) * binHz;
    const int nw = (int)windows_.size();
    r.windows = nw;
    std::vector<float> floors;
    for (auto& w : windows_) {
        floors.push_back(w.floor);
        if (w.wide) r.wideWindows++;
    }
    r.floorDb = pct(floors, 0.5f);
    // every peak: (window, relative Hz)
    struct P { int w; double rel, abs; float width, level, prom; bool used; };
    std::vector<P> all;
    for (int i = 0; i < nw; i++)
        for (auto& p : windows_[i].peaks) all.push_back({i, p.rel, (double)windows_[i].center + p.rel, p.width, p.level, p.prom, false});
    // clusters of nearby values (sorted by key), each as indices into all
    auto clusters = [&](bool rel) {
        std::vector<int> idx;
        for (int i = 0; i < (int)all.size(); i++) if (!all[i].used) idx.push_back(i);
        std::sort(idx.begin(), idx.end(), [&](int a, int b) { return (rel ? all[a].rel : all[a].abs) < (rel ? all[b].rel : all[b].abs); });
        std::vector<std::vector<int>> out;
        for (int i : idx) {
            const double v = rel ? all[i].rel : all[i].abs;
            if (!out.empty()) {
                const P& last = all[out.back().back()];
                if (v - (rel ? last.rel : last.abs) <= tol) { out.back().push_back(i); continue; }
            }
            out.push_back({i});
        }
        return out;
    };
    auto distinct = [&](const std::vector<int>& cl) {
        std::vector<int> ws;
        for (int i : cl) ws.push_back(all[i].w);
        std::sort(ws.begin(), ws.end());
        return (int)(std::unique(ws.begin(), ws.end()) - ws.begin());
    };
    auto line = [&](const std::vector<int>& cl, bool rel, int kind) {
        Line ln;
        ln.levelDb = -1e9f;
        double sum = 0;
        for (int i : cl) {
            sum += rel ? all[i].rel : all[i].abs;
            ln.widthHz = std::max(ln.widthHz, all[i].width);
            ln.promDb = std::max(ln.promDb, all[i].prom);
            ln.levelDb = std::max(ln.levelDb, all[i].level);
        }
        ln.hz = sum / (double)cl.size();
        ln.kind = kind;
        ln.seen = distinct(cl);
        return ln;
    };
    // lines that move with the tuning: the same place relative to the centre in half the windows
    if (nw >= 4) {
        for (auto& cl : clusters(true)) {
            const int seen = distinct(cl);
            if (seen < std::max(3, (nw + 1) / 2)) continue;
            Line ln = line(cl, true, 1);
            ln.looked = nw;
            r.lines.push_back(ln);
            for (int i : cl) all[i].used = true;
        }
    }
    // fixed lines: the same absolute frequency from most of the centres that saw the place
    for (auto& cl : clusters(false)) {
        Line ln = line(cl, false, 0);
        int looked = 0;
        for (auto& w : windows_) {
            const double d = std::fabs(ln.hz - (double)w.center);
            if (d <= usable && d > dc) looked++;
        }
        ln.looked = std::max(looked, ln.seen);
        const bool edge = ln.looked <= 1;  // the end of the range: only one centre could see it
        if ((ln.seen >= 2 && ln.seen * 10 >= ln.looked * 6) || edge) r.lines.push_back(ln);
        else if (ln.seen == 1) r.unstable++;
    }
    std::sort(r.lines.begin(), r.lines.end(), [](const Line& a, const Line& b) { return a.kind != b.kind ? a.kind < b.kind : a.hz < b.hz; });
    // with the input terminated hardly a window has a wide signal; many of them: an antenna is on
    r.antennaSuspect = nw >= 4 && r.wideWindows * 10 > nw;
    return r;
}
