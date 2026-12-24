// SPDX-License-Identifier: GPL-2.0-or-later
// Iridium recogniser, see iridium.h.
#include "iridium.h"
// welle.io's KISS FFT, as spectrum.cpp includes it
#include "libs/kiss_fft/kiss_fft.h"
#include <algorithm>
#include <cstdio>
#include <set>

namespace {
constexpr int kHalf = IridiumRx::kFft / 2;
constexpr int kAcc = 25, kAccHalf = kAcc / 2;
constexpr int kGapTicks = 2;            // a burst may be off this many ticks and go on
constexpr int kPreTicks = 3;            // its start that must be a carrier (duplex preamble: 0.64 ms)
constexpr float kFloorAlpha = 1.f / 2000;  // the floor's mean: about 0.4 s
constexpr int kDcBins = 3;              // the stick's own line at the centre
// the bins used: within kUsedHalfHz of the centre, the 5-bin windows inside them
const int kLo = kHalf - (int)(IridiumRx::kUsedHalfHz / IridiumRx::kBinHz);
const int kHi = kHalf + (int)(IridiumRx::kUsedHalfHz / IridiumRx::kBinHz);
}  // namespace

IridiumRx::IridiumRx() {
    cfg_ = kiss_fft_alloc(kFft, 0, nullptr, nullptr);
    win_.resize(kFft);
    for (int i = 0; i < kFft; i++) win_[i] = 0.5f - 0.5f * std::cos(2.0f * (float)M_PI * (float)i / kFft);
    frame_.resize(kFft);
    out_.resize(kFft);
    p_.assign(kFft, 0.f);
    floor_.assign(kFft, 0.f);
    p1_.assign(kFft, 0.f);
    p2_.assign(kFft, 0.f);
    ps_.assign(kFft, 0.f);
    on_.assign(kFft, 0);
    reset();
}

IridiumRx::~IridiumRx() { kiss_fft_free(cfg_); }

void IridiumRx::reset() {
    fill_ = 0;
    std::fill(floor_.begin(), floor_.end(), 0.f);
    std::fill(p1_.begin(), p1_.end(), 0.f);
    std::fill(p2_.begin(), p2_.end(), 0.f);
    ticks_ = 0;
    open_.clear();
    seen_.clear();
    seenChanged_ = true;
    taken_.clear();
    st_ = Stats();
    publish();
}

void IridiumRx::onSamples(const uint8_t* cu8, size_t nBytes) {
    const size_t n = nBytes / 2;
    if (conv_.size() < n) conv_.resize(n);
    cu8ToComplex(cu8, conv_.data(), n);
    process(conv_.data(), n);
}

void IridiumRx::process(const cf* x, size_t n) {
    for (size_t i = 0; i < n; i++) {
        const cf v = x[i];
        frame_[fill_] = (std::isfinite(v.real()) && std::isfinite(v.imag())) ? v * win_[fill_] : cf(0, 0);
        if (++fill_ < kFft) continue;
        fill_ = 0;
        kiss_fft(cfg_, reinterpret_cast<kiss_fft_cpx*>(frame_.data()), reinterpret_cast<kiss_fft_cpx*>(out_.data()));
        for (int j = 0; j < kFft; j++) p_[j] = std::norm(out_[(j + kHalf) % kFft]);
        tick();
    }
    publish();
}

void IridiumRx::tick() {
    ticks_++;
    const float thr = std::pow(10.f, kOnDb / 10);
    for (int j = 0; j < kFft; j++) ps_[j] = p_[j] + p1_[j] + p2_[j];
    // windows that are on (their floor as it was before this tick; 3 ticks: 3 times the floor)
    std::fill(on_.begin(), on_.end(), 0);
    if (ticks_ > 200) {
        for (int j = kLo + 2; j <= kHi - 2; j++) {
            if (std::abs(j - kHalf) <= kDcBins) continue;
            float w = 0, f = 0;
            for (int k = -2; k <= 2; k++) { w += ps_[j + k]; f += floor_[j + k]; }
            on_[j] = f > 0 && w > thr * 3 * f;
        }
    }
    // the floor: mean of the values below 3 times it; above, a slow creep (a level that rose for good)
    for (int j = kLo; j <= kHi; j++) {
        float& fl = floor_[j];
        if (ticks_ <= 200) fl += (p_[j] - fl) / (float)ticks_;
        else if (p_[j] < 3 * fl) fl += (p_[j] - fl) * kFloorAlpha;
        else fl += (p_[j] - fl) * (kFloorAlpha / 20);
    }
    // segments of neighbouring windows that are on, each joined to the burst it continues
    fed_.assign(open_.size(), 0);  // a member: no allocation in every tick
    std::vector<char>& fed = fed_;
    for (int j = kLo + 2; j <= kHi - 2; j++) {
        if (!on_[j]) continue;
        int a = j;
        while (j + 1 <= kHi - 2 && on_[j + 1]) j++;
        const int b = j;
        int peak = a;
        float best = 0;
        for (int k = a; k <= b; k++) {
            float w = 0, f = 0;
            for (int d = -2; d <= 2; d++) { w += ps_[k + d]; f += floor_[k + d]; }
            if (w / f > best) { best = w / f; peak = k; }
        }
        int hit = -1;
        for (size_t i = 0; i < open_.size() && hit < 0; i++) {
            const Open& o = open_[i];
            // the same segment as last tick (it overlaps), or its peak near where the burst began
            if ((a <= o.hi + 1 && b >= o.lo - 1) || std::abs(o.first - peak) <= 3) hit = (int)i;
        }
        auto begin = [&](Open& o) {
            o = Open();
            o.first = peak;
            o.t0 = ticks_;
            float fl = 0;
            int nfl = 0;
            for (int k = peak - kAccHalf; k <= peak + kAccHalf; k++)
                if (k >= 0 && k < kFft) { fl += floor_[k]; nfl++; }
            o.floor = nfl ? fl / (float)nfl : 0;
        };
        if (hit < 0) {
            open_.emplace_back();
            begin(open_.back());
            fed.push_back(0);
            hit = (int)open_.size() - 1;
        } else if (open_[hit].ticks <= 2 && std::abs(open_[hit].first - peak) > 1 && 4 * open_[hit].peakRatio < best && !fed[hit]) {
            // a young, weak burst (one or two ticks of noise) that a 6 dB stronger one runs into: it starts anew there
            begin(open_[hit]);
        }
        Open& o = open_[hit];
        o.lo = a;
        o.hi = b;
        o.t1 = ticks_;
        o.peakRatio = std::max(o.peakRatio, best);
        if (!fed[hit]) {
            fed[hit] = 1;
            // the burst's start: the first tick its own window is on without the smoothing (a
            // window can come on by noise a tick or two before the burst)
            float w = 0, f = 0;
            for (int d = -2; d <= 2; d++) { w += p_[o.first + d]; f += floor_[o.first + d]; }
            const bool raw = w > thr * f;
            if (raw && o.tStart < 0) o.tStart = ticks_;
            // the carrier preamble: its first kPreTicks ticks, then every tick while the tick on its
            // own is still a carrier at the same bins (a simplex preamble lasts 2.56 ms, 12 ticks)
            bool pre = false;
            if (o.tStart >= 0 && o.preN < kPreTicks) {
                pre = true;
            } else if (o.tStart >= 0 && o.tone) {
                int mp = 0;
                for (int i = 1; i < kAcc; i++) if (o.pre[i] > o.pre[mp]) mp = i;
                double in = 0, all = 0;
                for (int i = std::max(0, mp - 8); i <= std::min(kAcc - 1, mp + 8); i++) {
                    const int k = o.first - kAccHalf + i;
                    if (k < 0 || k >= kFft) continue;
                    const double x = std::max(0.f, p_[k] - floor_[k]);
                    all += x;
                    if (std::abs(i - mp) <= 1) in += x;
                }
                pre = all > 0 && in >= kPreambleShare * all;
                if (!pre) o.tone = false;
            }
            if (pre) o.preN++;
            for (int i = 0; i < kAcc; i++) {
                const int k = o.first - kAccHalf + i;
                if (k < 0 || k >= kFft) continue;
                const float v = p_[k] - floor_[k];
                o.acc[i] += v;
                if (pre) o.pre[i] += v;
            }
            o.ticks++;
        }
    }
    std::swap(p2_, p1_);
    p1_ = p_;
    // bursts that ended
    for (size_t i = 0; i < open_.size();) {
        if (ticks_ - open_[i].t1 > kGapTicks) {
            close(open_[i]);
            open_.erase(open_.begin() + (long)i);
        } else {
            i++;
        }
    }
}

void IridiumRx::close(const Open& o) {
    Burst b;
    const long long t0 = o.tStart >= 0 ? o.tStart : o.t0;
    b.startMs = (double)(t0 - 1) * kTickMs;
    // the 3-tick sum stays on 2 ticks after the end
    b.lengthMs = (double)std::max(1LL, o.t1 - t0 - 1) * kTickMs;
    // the modulated part: the whole burst without its carrier preamble; width and centre come from
    // it (with a 2.56 ms preamble a short burst would otherwise look as narrow as a carrier)
    float body[kAcc];
    double eBody = 0, ePre = 0;
    for (int i = 0; i < kAcc; i++) {
        body[i] = o.acc[i] - o.pre[i];
        eBody += std::max(0.f, body[i]);
        ePre += std::max(0.f, o.pre[i]);
    }
    const int bodyTicks = o.ticks - o.preN - 2;  // the 3-tick sum is on 2 ticks after the end
    // a body worth its name: at least 2 ticks with at least 30 % of the preamble's power per tick
    // (a constant-envelope burst has the same power in both; a pulsed carrier has no body)
    const bool hasBody = bodyTicks >= 2 && o.preN > 0 && eBody / bodyTicks >= 0.3 * ePre / o.preN;
    const float* shape = hasBody ? body : o.acc;
    int m = 0;
    for (int i = 1; i < kAcc; i++) if (shape[i] > shape[m]) m = i;
    const float top = shape[m];
    int lo = m, hi = m;
    while (lo > 0 && shape[lo - 1] >= top / 10) lo--;
    while (hi < kAcc - 1 && shape[hi + 1] >= top / 10) hi++;
    b.widthHz = (hi - lo + 1) * kBinHz;
    double sw = 0, swf = 0, sig = 0;
    for (int i = lo; i <= hi; i++) {
        const double v = std::max(0.f, shape[i]);
        const double f = (double)(o.first - kAccHalf + i - kHalf) * kBinHz;
        sw += v;
        swf += v * f;
        sig += o.acc[i];
    }
    b.hz = (double)kCenterHz + (sw > 0 ? swf / sw : (double)(o.first - kHalf) * kBinHz);
    // the floor of one bin is the noise in kBinHz (the window scales signal and noise alike)
    const double noise = (double)o.floor * (kRasterHz / kBinHz);
    b.snrDb = (float)(sig > 0 && noise > 0 && o.ticks > 0 ? 10 * std::log10(sig / std::max(1, o.ticks - 2) / noise) : -99.0);
    // a carrier at the start: most of the preamble's power in three bins, clearly more than of the
    // body's (a modulated burst without a carrier is as wide at its start as later)
    auto share = [](const float* v) {
        int mp = 0;
        for (int i = 1; i < kAcc; i++) if (v[i] > v[mp]) mp = i;
        double in = 0, all = 0;
        for (int i = std::max(0, mp - 8); i <= std::min(kAcc - 1, mp + 8); i++) {
            const double x = std::max(0.f, v[i]);
            all += x;
            if (std::abs(i - mp) <= 1) in += x;
        }
        return all > 0 ? in / all : 0.0;
    };
    const double pre = share(o.pre), bodyShare = share(body);
    b.preamble = hasBody && pre >= kPreambleShare && pre - bodyShare >= kPreambleContrast;
    const bool steady = o.ticks >= kMinOnShare * (double)(o.t1 - o.t0 + 1);
    b.shaped = steady && b.preamble && b.lengthMs >= kMinBurstMs && b.lengthMs <= kMaxBurstMs && b.widthHz >= kMinWidthHz && b.widthHz <= kMaxWidthHz;
    if (keep_) taken_.push_back(b);
    if (!b.shaped) {
        // shorter ones are mostly noise; only bursts of a real length count as "other"
        if (b.lengthMs >= kMinBurstMs) st_.other++;
        return;
    }
    st_.bursts++;
    Seen s{t0, b.startMs, b.hz, false};
    // the previous burst on the same channel: the only one that counts further back than 1.44 s
    // (one partner more per burst at most, so bursts at random times rarely line up by chance)
    const Seen* prev = nullptr;
    for (auto it = seen_.rbegin(); it != seen_.rend() && !prev; ++it)
        if (std::fabs(s.hz - it->hz) <= kSameChannelHz) prev = &*it;
    for (Seen& e : seen_) {
        const double d = std::fabs(s.startMs - e.startMs);
        if (d > kSameChannelFrames * kFrameMs + kGridTolMs) continue;
        const int k = (int)std::lround(d / kFrameMs);
        if (std::fabs(d - k * kFrameMs) > kGridTolMs) continue;
        if (k < 1) continue;
        // further back than 1.44 s: that previous burst only, and not where TETRA's frame lines up
        if (k > kGridFrames && (&e != prev || k % kTetraFrames == 0)) continue;
        if (!e.onGrid) { e.onGrid = true; st_.onGrid++; }
        if (!s.onGrid) { s.onGrid = true; st_.onGrid++; }
    }
    seen_.push_back(s);
    seenChanged_ = true;
    st_.lastLengthMs = (float)b.lengthMs;
    st_.lastWidthHz = (float)b.widthHz;
    st_.snrDb = b.snrDb;
    st_.minSnrDb = std::isfinite(st_.minSnrDb) ? std::min(st_.minSnrDb, b.snrDb) : b.snrDb;
    st_.maxSnrDb = std::isfinite(st_.maxSnrDb) ? std::max(st_.maxSnrDb, b.snrDb) : b.snrDb;
}

void IridiumRx::publish() {
    const long long window = (long long)(kRecentMs / kTickMs);
    while (!seen_.empty() && ticks_ - seen_.front().t0 > window) {
        seen_.pop_front();
        seenChanged_ = true;
    }
    const int n = (int)seen_.size();
    int grid = 0;
    for (const Seen& s : seen_) if (s.onGrid) grid++;
    const double span = std::min((double)window, std::max((double)ticks_, 1000.0 / kTickMs)) * kTickMs / 1000.0;
    st_.perSecond = (float)(n / span);
    st_.gridFit = n > 0 ? (float)grid / (float)n : NAN;
    if (seenChanged_) {
        seenChanged_ = false;
        raster();
    }
    st_.recognised = grid >= kMinOnGrid && 2 * grid >= n;
    std::lock_guard<std::mutex> l(mtx_);
    pub_ = st_;
    lastFeed_ = std::chrono::steady_clock::now();
}

// The bursts' place on the 41.667 kHz raster. Each satellite has its own Doppler (up to about
// +-37 kHz), so the centres of two satellites' bursts lie on two shifted rasters: the largest group
// of centres within kRasterTolHz of one offset, then the largest of the rest (at least 2 each).
void IridiumRx::raster() {
    std::vector<double> hz(seen_.size());
    for (size_t i = 0; i < seen_.size(); i++) hz[i] = seen_[i].hz;
    rasterOf(hz, st_);
}

// With a good antenna there are well over a thousand bursts in the window and this runs after
// nearly every one of them: the neighbours of each centre are counted in the sorted offsets
// (n log n), not by comparing every centre with every other.
void IridiumRx::rasterOf(const std::vector<double>& hz, Stats& st) {
    const int n = (int)hz.size();
    std::vector<double> ph(n);
    for (int i = 0; i < n; i++) ph[i] = std::fmod(std::fmod(hz[i] - kRasterBaseHz, kRasterHz) + kRasterHz, kRasterHz);
    auto dist = [](double a, double b) {
        const double d = std::fabs(a - b);
        return std::min(d, kRasterHz - d);
    };
    std::vector<char> used(n, 0);
    std::vector<double> sorted;
    sorted.reserve(n);
    // the offsets in `sorted` within kRasterTolHz of a, around the raster's wrap: four runs of the
    // sorted list, each found with the comparison dist() makes
    auto near = [&](double a) {
        const auto b = sorted.begin(), e = sorted.end();
        const auto farBelow = std::partition_point(b, e, [&](double v) { return v < a && a - v > kRasterTolHz; });
        const auto nearAbove = std::partition_point(b, e, [&](double v) { return v < a || v - a <= kRasterTolHz; });
        const auto wrapBelow = std::partition_point(b, e, [&](double v) { return v < a && kRasterHz - (a - v) <= kRasterTolHz; });
        const auto wrapAbove = std::partition_point(b, e, [&](double v) { return v <= a || !(kRasterHz - (v - a) <= kRasterTolHz); });
        return (int)((nearAbove - farBelow) + (wrapBelow - b) + (e - wrapAbove));
    };
    double off[2] = {NAN, NAN};
    int groups = 0, grouped = 0;
    for (int g = 0; g < 2; g++) {
        sorted.clear();
        for (int i = 0; i < n; i++) if (!used[i]) sorted.push_back(ph[i]);
        std::sort(sorted.begin(), sorted.end());
        int best = -1, bestN = 0;
        for (int i = 0; i < n; i++) {
            if (used[i]) continue;
            const int c = near(ph[i]);
            if (c > bestN) { bestN = c; best = i; }
        }
        if (bestN < 2) break;
        std::complex<double> sum(0, 0);
        for (int j = 0; j < n; j++)
            if (!used[j] && dist(ph[best], ph[j]) <= kRasterTolHz) sum += std::polar(1.0, 2 * M_PI * ph[j] / kRasterHz);
        const double o = std::arg(sum) / (2 * M_PI) * kRasterHz;  // -R/2 .. R/2
        const double po = std::fmod(o + kRasterHz, kRasterHz);
        for (int j = 0; j < n; j++)
            if (!used[j] && dist(po, ph[j]) <= kRasterTolHz) { used[j] = 1; grouped++; }
        off[groups++] = o;
    }
    std::set<long long> ch;
    for (int i = 0; i < n; i++) {
        double o = 0;  // without a group: the nominal raster
        if (groups > 0) {
            o = off[0];
            if (groups > 1 && dist(std::fmod(off[1] + kRasterHz, kRasterHz), ph[i]) < dist(std::fmod(off[0] + kRasterHz, kRasterHz), ph[i])) o = off[1];
        }
        ch.insert(std::llround((hz[i] - o - kRasterBaseHz) / kRasterHz));
    }
    st.channels = (int)ch.size();
    st.rasterFit = n >= 2 ? (float)grouped / (float)n : NAN;
    st.rasterOffsetHz = groups > 0 ? (float)off[0] : NAN;
    st.rasterOffset2Hz = groups > 1 ? (float)off[1] : NAN;
}

IridiumRx::Stats IridiumRx::stats() const {
    std::lock_guard<std::mutex> l(mtx_);
    Stats s = pub_;
    if (std::chrono::steady_clock::now() - lastFeed_ > std::chrono::milliseconds(kStallMs)) s.recognised = false;
    return s;
}

std::vector<IridiumRx::Burst> IridiumRx::takeBursts() {
    std::vector<Burst> b;
    b.swap(taken_);
    return b;
}

std::string IridiumRx::record(const Stats& s) {
    auto num = [](float v, const char* fmt) {
        char b[32];
        if (std::isfinite(v)) snprintf(b, sizeof b, fmt, v);
        else snprintf(b, sizeof b, "-");
        return std::string(b);
    };
    char b[256];
    snprintf(b, sizeof b, "%d\x1f%lld\x1f%lld\x1f%lld\x1f%.3f\x1f%d\x1f", s.recognised ? 1 : 0, s.bursts, s.onGrid, s.other,
             s.perSecond, s.channels);
    return b + num(s.gridFit, "%.3f") + "\x1f" + num(s.rasterFit, "%.3f") + "\x1f" + num(s.rasterOffsetHz, "%.0f") + "\x1f" + num(s.rasterOffset2Hz, "%.0f") + "\x1f" +
           num(s.lastLengthMs, "%.2f") + "\x1f" + num(s.lastWidthHz, "%.0f") + "\x1f" + num(s.snrDb, "%.1f") + "\x1f" + num(s.minSnrDb, "%.1f") +
           "\x1f" + num(s.maxSnrDb, "%.1f");
}
