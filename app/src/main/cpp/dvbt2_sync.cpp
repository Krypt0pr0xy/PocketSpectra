// SPDX-License-Identifier: GPL-2.0-or-later
#include "dvbt2_sync.h"
#include "dvbt2_rx.h"
#include "dvbt2_tables.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <ctime>

namespace dvb::t2 {

namespace {

typedef float v4 __attribute__((vector_size(16)));  // GCC and Clang: SSE, NEON
inline v4 load4(const float* p) { v4 v; memcpy(&v, p, 16); return v; }
constexpr int kPhases = 512;
constexpr int kP1 = 2048, kC = 542, kA = 1024, kB = 482;

double bessel(double x) {
    double s = 1, t = 1;
    for (int k = 1; k < 40; k++) { t *= x / 2 / k; s += t * t; }
    return s;
}

struct Timer {
    double& to; double t0 = threadSeconds();
    explicit Timer(double& d) : to(d) {}
    ~Timer() { to += threadSeconds() - t0; }
};

// scrambler of P1 (9.8.2.2), +-1
const float* p1Scrambler() {
    static const auto t = [] {
        struct T { float v[384]; } x;
        unsigned r = 0;  // bit i - 1 = register i
        const char* init = "100111001000110";
        for (int i = 0; i < 15; i++) if (init[i] == '1') r |= 1u << i;
        for (float& v : x.v) {
            const unsigned o = ((r >> 13) ^ (r >> 14)) & 1;
            r = (r << 1 | o) & 0x7fff;
            v = o ? -1.f : 1.f;
        }
        return x;
    }();
    return t.v;
}
void pattern(const char* hex, float* out) {
    for (; *hex; hex++) {
        const int v = *hex <= '9' ? *hex - '0' : *hex - 'A' + 10;
        for (int b = 3; b >= 0; b--) *out++ = v >> b & 1 ? -1.f : 1.f;
    }
}

}  // namespace

double threadSeconds() {
    timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec;
}

// ---- Front ---------------------------------------------------------------------------------------

void Front::init(double fs, double fe, double offsetHz) {
    fs_ = fs; fe_ = fe; offset_ = offsetHz; hz_ = eps_ = 0;
    // passes 0.425 fe, stops what would fold onto it: from 0.575 fe
    const double width = 0.15 * fe / fs;
    taps_ = 24;
    for (int t : {24, 32, 48, 64, 96, 128}) { taps_ = t; if (t * width >= 3.2) break; }
    const double beta = std::min(9.0, std::max(2.0, 0.1102 * (2.285 * 2 * M_PI * width * taps_ + 8 - 8.7)));
    const double fc = 0.5 * fe / fs;  // cycles per input sample
    h_.assign((size_t)((kPhases + 1) * taps_), 0.f);
    for (int p = 0; p <= kPhases; p++) {
        double sum = 0;
        std::vector<double> c((size_t)taps_);
        for (int t = 0; t < taps_; t++) {
            const double x = t - (taps_ / 2 - 1) - (double)p / kPhases, u = x / (taps_ / 2);
            const double w = std::abs(u) >= 1 ? 0 : bessel(beta * std::sqrt(1 - u * u)) / bessel(beta);
            const double a = 2 * fc * x;
            c[(size_t)t] = w * (std::abs(a) < 1e-9 ? 1 : std::sin(M_PI * a) / (M_PI * a));
            sum += c[(size_t)t];
        }
        for (int t = 0; t < taps_; t++) h_[(size_t)(p * taps_ + t)] = (float)(c[(size_t)t] / sum);
    }
    xr_.assign((size_t)taps_, 0.f); xi_ = xr_;
    xBase_ = 0;
    yr_.clear(); yi_.clear();
    base_ = 0;
    seg_.assign(1, {0, (double)(taps_ / 2), fs / fe});
    phase_ = 0; phaseAt_ = 0; turn_ = 1e9;
    setHz(0);
}

void Front::push(const float* re, const float* im, size_t n) {
    xr_.insert(xr_.end(), re, re + n);
    xi_.insert(xi_.end(), im, im + n);
}

void Front::setHz(double hz) {
    hz_ = hz;
    const Seg& s = seg_.back();
    const int64_t at = (int64_t)(s.in + (double)(made() - s.out) * s.step);
    const double turn = -(offset_ + hz) / fs_;
    if (turn == turn_) return;
    if (turn_ < 1e8) { phase_ += turn_ * (double)(at - phaseAt_); phase_ -= std::floor(phase_); }
    phaseAt_ = at;
    turn_ = turn;
    for (int i = 0; i < 64; i++) { tc_[i] = (float)std::cos(2 * M_PI * turn * i); ts_[i] = (float)std::sin(2 * M_PI * turn * i); }
}

void Front::setClock(double eps) {
    if (eps == eps_) return;
    eps_ = eps;
    const Seg s = seg_.back();
    const Seg n{made(), s.in + (double)(made() - s.out) * s.step, fs_ / fe_ * (1 + eps)};
    if (s.out == n.out) seg_.back() = n; else seg_.push_back(n);
}

void Front::slip(double samples) {
    const Seg s = seg_.back();
    const Seg n{made(), s.in + ((double)(made() - s.out) + samples) * s.step, s.step};
    if (s.out == n.out) seg_.back() = n; else seg_.push_back(n);
}

void Front::rewind(int64_t at) {
    if (at >= made()) return;
    at = std::max(at, base_);
    while (seg_.size() > 1 && seg_.back().out >= at) seg_.pop_back();
    const Seg s = seg_.back();
    const Seg n{at, s.in + (double)(at - s.out) * s.step, fs_ / fe_ * (1 + eps_)};
    if (s.out == n.out) seg_.back() = n; else seg_.push_back(n);
    yr_.resize((size_t)(at - base_)); yi_.resize(yr_.size());
}

void Front::drop(int64_t before) {
    before = std::min(before, made());
    if (before - base_ < 4096) return;
    yr_.erase(yr_.begin(), yr_.begin() + (before - base_));
    yi_.erase(yi_.begin(), yi_.begin() + (before - base_));
    base_ = before;
    while (seg_.size() > 1 && seg_[1].out <= base_) seg_.erase(seg_.begin());
    const int64_t in = (int64_t)(seg_[0].in + (double)(base_ - seg_[0].out) * seg_[0].step) - taps_;
    if (in - xBase_ > 65536) {
        const long n = (long)std::min<int64_t>(in - xBase_, (int64_t)xr_.size());
        xr_.erase(xr_.begin(), xr_.begin() + n);
        xi_.erase(xi_.begin(), xi_.begin() + n);
        xBase_ += n;
    }
}

void Front::mix(int64_t from, int64_t to) {
    const size_t n = (size_t)(to - from);
    if (mr_.size() < n + 64) { mr_.resize(n + 64); mi_.resize(n + 64); }
    const float* xr = xr_.data() + (from - xBase_);
    const float* xi = xi_.data() + (from - xBase_);
    for (size_t b = 0; b < n; b += 64) {
        double p = phase_ + turn_ * (double)(from + (int64_t)b - phaseAt_);
        p = 2 * M_PI * (p - std::floor(p));
        const float c0 = (float)std::cos(p), s0 = (float)std::sin(p);
        const size_t m = std::min<size_t>(64, n - b);
        float* __restrict or_ = mr_.data() + b;
        float* __restrict oi = mi_.data() + b;
        for (size_t i = 0; i < m; i++) {
            const float c = c0 * tc_[i] - s0 * ts_[i], s = c0 * ts_[i] + s0 * tc_[i];
            or_[i] = xr[b + i] * c - xi[b + i] * s;
            oi[i] = xr[b + i] * s + xi[b + i] * c;
        }
    }
}

template <int T> void Front::filter(double in, double step, size_t n, int64_t mixBase, float* r, float* i) const {
    const double at0 = in - (double)mixBase;
    for (size_t k = 0; k < n; k++) {
        const double at = at0 + step * (double)k;
        const int ip = (int)at;
        const float* h = h_.data() + (size_t)((int)((at - ip) * kPhases + 0.5) * T);
        const float* a = mr_.data() + ip - (T / 2 - 1);
        const float* b = mi_.data() + ip - (T / 2 - 1);
        v4 s0{}, s1{}, u0{}, u1{};
        for (int t = 0; t < T; t += 8) {
            const v4 h0 = load4(h + t), h1 = load4(h + t + 4);
            s0 += h0 * load4(a + t); s1 += h1 * load4(a + t + 4);
            u0 += h0 * load4(b + t); u1 += h1 * load4(b + t + 4);
        }
        s0 += s1; u0 += u1;
        r[k] = s0[0] + s0[1] + s0[2] + s0[3];
        i[k] = u0[0] + u0[1] + u0[2] + u0[3];
    }
}

bool Front::ensure(int64_t end) {
    while (made() < end) {
        const Seg& s = seg_.back();
        const double in = s.in + (double)(made() - s.out) * s.step;
        const double have = (double)(xBase_ + (int64_t)xr_.size()) - taps_ / 2 - 2;
        const int64_t can = (int64_t)std::floor((have - in) / s.step);
        const size_t n = (size_t)std::min<int64_t>({can, end - made(), 4096});
        if (can < std::min<int64_t>(end - made(), 512)) return false;
        const int64_t from = (int64_t)in - taps_ / 2, to = (int64_t)(in + s.step * (double)n) + taps_ / 2 + 2;
        mix(from, to);
        const size_t old = yr_.size();
        yr_.resize(old + n); yi_.resize(old + n);
        float *r = yr_.data() + old, *i = yi_.data() + old;
        switch (taps_) {
            case 24: filter<24>(in, s.step, n, from, r, i); break;
            case 32: filter<32>(in, s.step, n, from, r, i); break;
            case 48: filter<48>(in, s.step, n, from, r, i); break;
            case 64: filter<64>(in, s.step, n, from, r, i); break;
            case 96: filter<96>(in, s.step, n, from, r, i); break;
            default: filter<128>(in, s.step, n, from, r, i);
        }
    }
    return true;
}

// ---- Sync ----------------------------------------------------------------------------------------

void Sync::init(double fs, int bandwidth, int profile, double offsetHz) {
    fs_ = fs; wantBw_ = bandwidth; profile_ = profile; offset_ = offsetHz;
    order_.clear();
    if (bandwidth) order_.push_back(bandwidth);
    else for (int b : {DvbT2Rx::k8, DvbT2Rx::k7, DvbT2Rx::k6, DvbT2Rx::k5, DvbT2Rx::k1_7})
        if (fs > 1.05 * DvbT2Rx::elementaryRate(b)) order_.push_back(b);
    if (order_.empty()) order_.push_back(DvbT2Rx::k1_7);
    turn_ = 0;
    fftP1_.init(1024);
    number_ = 0;
    { std::lock_guard<std::mutex> lk(mx_); info_ = Info(); }
    startSearch(false);
}

void Sync::startSearch(bool next) {
    if (state_ == kFrame || state_ == kGap || state_ == kCheck) {
        auto s = blank();
        s->l = -1;
        if (onSymbol) onSymbol(s);
    }
    if (next) turn_ = (turn_ + 1) % order_.size();
    bw_ = order_[turn_];
    in_.init(fs_, DvbT2Rx::elementaryRate(bw_), offset_);
    state_ = kSearch;
    at_ = 0; searched_ = 0;
    known_ = false; map_.reset();
    held_.clear();
    std::lock_guard<std::mutex> lk(mx_);
    const auto bad = info_.preErrors;
    info_ = Info();
    info_.preErrors = bad;
    info_.bandwidth = bw_;
}

void Sync::feed(const float* re, const float* im, size_t n) {
    in_.push(re, im, n);
    while (step()) {}
}

bool Sync::ensure(int64_t end) {
    Timer t(seconds[0]);
    return in_.ensure(end);
}

bool Sync::wanted(int s1) const {
    const bool base = s1 == 0 || s1 == 1, lite = s1 == 3 || s1 == 4;
    return profile_ == DvbT2Rx::kBase ? base : profile_ == DvbT2Rx::kLite ? lite : base || lite;
}

// The two correlations of 9.8.2.4: C and B are parts of A, moved up by one carrier. The best start of
// a P1 in [from, from + count); needs samples up to from + count + 2048.
bool Sync::scan(int64_t from, int64_t count, double threshold, P1& best) {
    const size_t n = (size_t)count + kP1;
    if (sumC_.size() < 3 * (n + 1)) { sumC_.resize(3 * (n + 1)); sumB_.resize(2 * (n + 1)); }
    const float *r = in_.re(from), *q = in_.im(from);
    double cr = 0, ci = 0, br = 0, bi = 0, e = 0;
    double *C = sumC_.data(), *B = sumB_.data();
    static const auto tw = [] {
        struct T { float c[1024], s[1024]; } t;
        for (int i = 0; i < 1024; i++) { t.c[i] = (float)std::cos(2 * M_PI * i / 1024); t.s[i] = (float)-std::sin(2 * M_PI * i / 1024); }
        return t;
    }();
    // x(t) x*(t + 542) e^(-j...) for C, x(t) x*(t - 482) e^(-j...) for B
    for (size_t i = 0; i < n; i++) {
        C[3 * i] = cr; C[3 * i + 1] = ci; C[3 * i + 2] = e; B[2 * i] = br; B[2 * i + 1] = bi;
        const float c = tw.c[i & 1023], s = tw.s[i & 1023];
        const float xr = r[i] * c - q[i] * s, xi = r[i] * s + q[i] * c;
        if (i + kC < n) { cr += xr * r[i + kC] + xi * q[i + kC]; ci += xi * r[i + kC] - xr * q[i + kC]; }
        if (i >= kB) { br += xr * r[i - kB] + xi * q[i - kB]; bi += xi * r[i - kB] - xr * q[i - kB]; }
        e += r[i] * r[i] + q[i] * q[i];
    }
    C[3 * n] = cr; C[3 * n + 1] = ci; C[3 * n + 2] = e; B[2 * n] = br; B[2 * n + 1] = bi;
    best.metric = 0;
    for (size_t i = 0; i < (size_t)count; i++) {
        const double c0 = C[3 * (i + kC)] - C[3 * i], c1 = C[3 * (i + kC) + 1] - C[3 * i + 1];
        const double b0 = B[2 * (i + kP1)] - B[2 * (i + kC + kA)], b1 = B[2 * (i + kP1) + 1] - B[2 * (i + kC + kA) + 1];
        const double en = C[3 * (i + kP1) + 2] - C[3 * i + 2];
        const double m2 = c0 * c0 + c1 * c1, k2 = b0 * b0 + b1 * b1;
        if (4 * (m2 + k2) * 2 < best.metric * best.metric * en * en) continue;
        const double m = 2 * (std::sqrt(m2) + std::sqrt(k2)) / (en + 1e-20);
        if (m > best.metric) {
            best.metric = m; best.at = from + (int64_t)i;
            best.cr = (float)c0; best.ci = (float)c1; best.br = (float)b0; best.bi = (float)b1;
        }
    }
    return best.metric > threshold;
}

bool Sync::decode(P1& p) {
    using cd = std::complex<double>;
    // B conj(C): 1024 samples apart
    const double frac = std::arg(cd(p.br, p.bi) * std::conj(cd(p.cr, p.ci))) / (2 * M_PI);
    float r[1024], q[1024];
    const float *x = in_.re(p.at + kC), *y = in_.im(p.at + kC);
    cd w(1), d = std::polar(1.0, -2 * M_PI * frac / 1024);
    for (int i = 0; i < 1024; i++, w *= d) {
        const cd v = cd(x[i], y[i]) * w;
        r[i] = (float)v.real(); q[i] = (float)v.imag();
    }
    fftP1_.run(r, q);
    const float *fr = fftP1_.re(), *fi = fftP1_.im();
    float pw[1024];
    double total = 0;
    for (int i = 0; i < 1024; i++) { pw[i] = fr[i] * fr[i] + fi[i] * fi[i]; total += pw[i]; }
    // one strong line must not decide
    const float cap = (float)(total / 1024 * 12);
    for (float& v : pw) v = std::min(v, cap);
    constexpr int kMost = 100;
    std::vector<std::pair<double, int>> shifts;
    for (int s = -kMost; s <= kMost; s++) {
        double e = 0;
        for (uint16_t k : kP1Carriers) e += pw[(k - 426 + s + 1024) & 1023];
        shifts.push_back({-e, s});
    }
    std::partial_sort(shifts.begin(), shifts.begin() + 3, shifts.end());
    static const auto pat = [] {
        struct T { float s1[8][64], s2[16][256]; } t;
        for (int i = 0; i < 8; i++) pattern(kP1S1[i], t.s1[i]);
        for (int i = 0; i < 16; i++) pattern(kP1S2[i], t.s2[i]);
        return t;
    }();
    const float* scr = p1Scrambler();
    p.ok = false;
    double bestQ = 0;
    int bestS = 0;
    for (int c = 0; c < 3; c++) {
        const int s = shifts[(size_t)c].second;
        cd z[384];
        for (int i = 0; i < 384; i++) { const int k = (kP1Carriers[i] - 426 + s + 1024) & 1023; z[i] = cd(fr[k], fi[k]) * (double)scr[i]; }
        // a delay turns neighbours against each other: twice the bit's sign away
        double b[384] = {0}, norm = 0;
        cd turn(0);
        for (int i = 1; i < 384; i++) if (kP1Carriers[i] - kP1Carriers[i - 1] == 1) { const cd v = z[i] * std::conj(z[i - 1]); turn += v * v / (std::abs(v) + 1e-20); }
        const double slope = 0.5 * std::arg(turn);
        if (std::abs(slope) > 1.2) continue;
        for (int i = 1; i < 384; i++) {
            const cd v = z[i] * std::conj(z[i - 1]) * std::polar(1.0, -slope * (kP1Carriers[i] - kP1Carriers[i - 1]));
            const double a = std::sqrt(std::abs(v)) + 1e-20;
            b[i] = v.real() / a; norm += a;
        }
        double q1 = -1e30, q2 = -1e30;
        int s1 = 0, s2 = 0;
        for (int j = 0; j < 8; j++) {
            double e = 0;
            for (int i = 0; i < 64; i++) e += (b[i] + b[320 + i]) * pat.s1[j][i];
            if (e > q1) { q1 = e; s1 = j; }
        }
        for (int j = 0; j < 16; j++) {
            double e = 0;
            for (int i = 0; i < 256; i++) e += b[64 + i] * pat.s2[j][i];
            if (e > q2) { q2 = e; s2 = j; }
        }
        const double quality = (q1 + q2) / norm;
        if (quality <= bestQ) continue;
        bestQ = quality; bestS = s;
        p.s1 = s1; p.s2 = s2;
        // delay seen in the window -> where the strongest paths really start
        float m[384];
        std::copy(pat.s1[s1], pat.s1[s1] + 64, m); std::copy(pat.s2[s2], pat.s2[s2] + 256, m + 64); std::copy(pat.s1[s1], pat.s1[s1] + 64, m + 320);
        cd acc(0);
        double dd = 1;
        cd prev(0);
        for (int i = 0; i < 384; i++) {
            dd *= m[i];
            const cd v = z[i] * dd;
            if (i && kP1Carriers[i] - kP1Carriers[i - 1] == 1) acc += v * std::conj(prev);
            prev = v;
        }
        p.metric = quality;
        p.ok = quality > 0.33;
        p.late = -std::arg(acc) * 1024 / (2 * M_PI);
    }
    if (!p.ok) return false;
    p.at += std::lround(p.late);
    p.cfo = (bestS + frac) * in_.elementary() / 1024;
    return true;
}

// Looks for a P1 from at_ on.
int Sync::find(int64_t end, P1& p) {
    constexpr int64_t kStep = 8192;
    while (at_ < end) {
        if (!ensure(at_ + kStep + 2 * kP1 + 16)) return 0;
        Timer t(seconds[1]);
        if (scan(at_, kStep, 0.2, p)) {
            // near the end of the piece the top may still be ahead
            if (p.at > at_ + kStep - 600) { P1 b; if (scan(p.at, 1200, 0.2, b) && b.metric > p.metric) p = b; }
            const int64_t top = p.at;
            if (p.at - 40 > in_.base() && decode(p)) { at_ = p.at; return 1; }
            at_ = std::max(at_ + 1, top + 700);
        } else at_ += kStep;
        searched_ += kStep;
        if (state_ == kSearch) in_.drop(at_ - 64);
    }
    return -1;
}

void Sync::setMode(const Mode& m) {
    if (!map_ || !(map_->mode == m)) map_ = std::make_shared<FrameMap>(m);
    if (fft_.size() != map_->n) fft_.init(map_->n);
    const int most = 27841 + 32;
    if (refR_.size() < (size_t)most) for (auto* v : {&refR_, &refI_, &rampR_, &rampI_}) v->assign((size_t)most, 0.f);
    refOk_.assign((size_t)most, 0);
}

void Sync::beginFrame(int64_t at) {
    lastFrameAt_ = frameAt_;
    frameAt_ = at;
    l_ = 0;
    p1Off_ = 0;
    settled_ = false;
    held_.clear();
    state_ = kFrame;
}

bool Sync::step() {
    const int64_t second = (int64_t)in_.elementary();
    switch (state_) {
        case kSearch: {
            P1 p;
            const int r = find(at_ + second / 4, p);
            if (r == 0) return false;
            if (r < 0) {
                // two frames' time without one (a gap may be longer: every other round looks longer)
                if (order_.size() > 1 && searched_ > second * 6 / 10) startSearch(true);
                return true;
            }
            if (!wanted(p.s1)) { at_ += kP1; return true; }
            first_ = p;
            in_.setHz(in_.hz() + p.cfo);
            const int f = p.s2 >> 1;
            const bool lite = p.s1 >= 3;
            static const int kBase[8] = {11, 13, 12, 10, 14, 15, 13, 15}, kLiteN[8] = {11, 13, 12, 14, 14, 0, 13, 0};
            log2n_ = lite ? kLiteN[f] : kBase[f];
            {
                std::lock_guard<std::mutex> lk(mx_);
                info_.p1 = true; info_.s1 = p.s1; info_.s2 = p.s2; info_.fft = log2n_ ? 1 << log2n_ : 0;
                info_.miso = p.s1 == 1 || p.s1 == 4;
                info_.cfoHz = in_.hz();
            }
            if (!log2n_ || p.s1 == 1 || p.s1 == 4) { at_ += kP1; in_.setHz(0); return true; }  // MISO: named, not decoded
            state_ = kGuard;
            return true;
        }
        case kGuard: return guard();
        case kNext: {
            P1 p;
            const int r = find(first_.at + second * 27 / 100, p);
            if (r == 0) return false;
            if (r < 0) { startSearch(false); return true; }
            // whole symbols lie between the two: the rest is the clocks' difference
            const int n = 1 << log2n_, ts = n + guardLength(gi_, n);
            const double d = (double)(p.at - first_.at - kP1);
            const int lf = (int)std::lround(d / ts);
            const double eps = lf > 0 ? d / ((double)lf * ts) - 1 : 1;
            if (std::abs(eps) > 300e-6 || lf < p2Symbols(log2n_) + 3) {
                // one in between was missed, or a false one: go on from this one
                in_.setHz(in_.hz() + p.cfo);
                if (!wanted(p.s1)) { startSearch(false); return true; }
                const bool same = p.s1 == first_.s1 && p.s2 == first_.s2;
                first_ = p;
                if (!same) startSearch(false); else state_ = kGuard;
                return true;
            }
            in_.setHz(in_.hz() + p.cfo);
            in_.setClock(eps);
            missed_ = preBad_ = 0;
            sincePre_ = 1000;
            fine_ = false; fresh_ = true;
            Mode m;
            m.log2n = log2n_; m.gi = gi_; m.pp = 1; m.lf = lf;
            known_ = false;
            setMode(m);
            back_ = map_->g / 2;
            const int64_t at = p.at;
            if (p.s1 == first_.s1 && p.s2 == first_.s2) {
                in_.drop(at - 256);
                in_.rewind(at + kP1);
                beginFrame(at);
            } else {
                in_.rewind(at + kP1);
                at_ = at + kP1;
                state_ = kGap;
                gapAt_ = at;
            }
            publish();
            return true;
        }
        case kFrame: return symbol();
        case kCheck: return check();
        case kGap: {
            // something else is being sent: up to the next P1 of our kind
            P1 p;
            const int r = find(gapAt_ + second * 14 / 10, p);
            in_.drop(at_ - 256);
            if (r == 0) return false;
            if (r < 0) { startSearch(false); return true; }
            if (p.s1 == first_.s1 && p.s2 == first_.s2) { missed_ = 0; beginFrame(p.at); }
            else at_ += kP1;
            return true;
        }
    }
    return false;
}

// Guard interval: the one whose grid of symbols behind P1 repeats best
bool Sync::guard() {
    const int n = 1 << log2n_, np = p2Symbols(log2n_);
    const int count = np + (log2n_ == 15 ? 3 : 7);
    std::vector<int> cand;
    const int f = first_.s2 >> 1;
    const bool lite = first_.s1 >= 3;
    if (f == 6 || f == 7 || (lite && f == 3)) cand = {G1_128, G19_128, G19_256};
    else if (log2n_ >= 13 && (f == 1 || f == 5 || (lite && f == 4))) cand = {G1_32, G1_16, G1_8, G1_4};
    else cand = {G1_32, G1_16, G1_8, G1_4, G1_128, G19_128, G19_256};
    const int64_t from = first_.at + kP1;
    if (!ensure(from + (int64_t)count * (n + n / 4) + 64)) return false;
    Timer t(seconds[1]);
    double best = 0;
    for (int g : cand) {
        if (log2n_ < 13 && g != G1_32 && g != G1_16 && g != G1_8 && g != G1_4) continue;
        const int len = guardLength(g, n), ts = n + len;
        // the grid may be off by a few samples: leave out the interval's ends
        const int edge = std::min(len / 4, 24);
        // a sampling clock off by 100 ppm moves the copy by more than a sample in the long symbols
        const int reach = (int)std::ceil(n * 1.1e-4);
        for (int d = -reach; d <= reach; d++) {
            double re = 0, im = 0, e = 0;
            for (int l = 0; l < count; l++) {
                const float *r = in_.re(from + (int64_t)l * ts), *q = in_.im(from + (int64_t)l * ts);
                const float *r2 = r + n + d, *q2 = q + n + d;
                float a = 0, b = 0, c = 0;
                for (int i = edge; i < len - edge; i++) {
                    a += r[i] * r2[i] + q[i] * q2[i];
                    b += q[i] * r2[i] - r[i] * q2[i];
                    c += r[i] * r[i] + q[i] * q[i] + r2[i] * r2[i] + q2[i] * q2[i];
                }
                re += a; im += b; e += c;
            }
            const double m = 2 * std::hypot(re, im) / (e + 1e-20) * std::sqrt((double)count * (len - 2 * edge));
            if (m > best) { best = m; gi_ = g; }
        }
    }
    if (best < 5) { startSearch(false); return true; }
    { std::lock_guard<std::mutex> lk(mx_); info_.gi = gi_; }
    at_ = from + (int64_t)(np + 3) * (n + guardLength(gi_, n)) - 2000;
    in_.drop(at_ - 64);
    state_ = kNext;
    return true;
}

void Sync::transform(int64_t at) {
    fft_.run(in_.re(at), in_.im(at));
}

// Tuning error left after P1, on the first symbol: part of a carrier by the guard interval, whole
// carriers by the pilots of P2. true: samples made again, take the symbol again.
bool Sync::coarse() {
    const int n = map_->n, g = map_->g;
    const int64_t s = frameAt_ + kP1;
    float re = 0, im = 0;
    const float *r = in_.re(s), *q = in_.im(s);
    for (int i = g / 4; i < g; i++) {
        re += r[i] * r[i + n] + q[i] * q[i + n];
        im += r[i] * q[i + n] - q[i] * r[i + n];
    }
    const double frac = std::atan2(im, re) / (2 * M_PI);
    in_.setHz(in_.hz() + frac * in_.elementary() / n);
    in_.rewind(s);
    if (!ensure(s + g + n + 16)) return true;
    transform(s + g - back_);
    const float *fr = fft_.re(), *fi = fft_.im();
    const auto& pil = map_->map(0).pilots;
    const int half = (map_->kTot - 1) / 2;
    double best = 0;
    int shift = 0;
    for (int d = -10; d <= 10; d++) {
        double a = 0, b = 0;
        float pr = 0, pi = 0;
        for (const Pilot& p : pil) {
            const int k = (p.k - half + d) & (n - 1);
            const float x = fr[k] * p.a, y = fi[k] * p.a;
            a += x * pr + y * pi; b += y * pr - x * pi;
            pr = x; pi = y;
        }
        const double m = a * a + b * b;
        if (m > best) { best = m; shift = d; }
    }
    if (shift) {
        in_.setHz(in_.hz() + shift * in_.elementary() / n);
        in_.rewind(s);
    }
    return true;
}

// The echoes, from the pilots of the first symbol: puts the window where they all fit into the guard
// interval. true: it moved.
bool Sync::delays() {
    const int n = map_->n, step = map_->dxP2, half = (map_->kTot - 1) / 2;
    const auto& pil = map_->map(0).pilots;
    const float pn = FrameMap::pn(0);
    int m = 256;
    const int count = (map_->kTot - 1) / step + 1;
    while (m < count) m *= 2;
    if (fftCir_.size() != m) fftCir_.init(m);
    tr_.assign((size_t)m, 0.f); ti_.assign((size_t)m, 0.f);
    const float *fr = fft_.re(), *fi = fft_.im();
    for (const Pilot& p : pil) {
        if (p.k % step) continue;
        const int j = p.k / step, k = (p.k - half) & (n - 1);
        const float w = (0.5f - 0.5f * std::cos((float)(2 * M_PI) * ((float)j + 0.5f) / (float)count)) * (p.a > 0 ? pn : -pn);
        tr_[(size_t)j] = fi[k] * w; ti_[(size_t)j] = fr[k] * w;  // parts swapped: the inverse transform
    }
    fftCir_.run(tr_.data(), ti_.data());
    std::vector<float> e((size_t)m);
    float top = 0;
    for (int i = 0; i < m; i++) { e[(size_t)i] = fftCir_.re()[i] * fftCir_.re()[i] + fftCir_.im()[i] * fftCir_.im()[i]; top = std::max(top, e[(size_t)i]); }
    std::vector<float> sorted = e;
    std::nth_element(sorted.begin(), sorted.begin() + m / 2, sorted.end());
    const float floor = sorted[(size_t)m / 2] / 0.69f;
    const float thr = std::max(top * 2e-3f, std::min(floor * 14, top * 0.3f));
    // the longest silence around the circle lies between the last path and the first
    int lastHit = -1, firstHit = -1, gap = 0, begin = 0, end = 0;
    for (int i = 0; i < m; i++) if (e[(size_t)i] > thr) {
        if (firstHit < 0) firstHit = i;
        else if (i - lastHit > gap) { gap = i - lastHit; begin = i; end = lastHit; }
        lastHit = i;
    }
    if (firstHit + m - lastHit > gap) { begin = firstHit; end = lastHit; }
    const double res = (double)n / (step * m), range = (double)n / step;
    double lo = begin * res, hi = end * res;
    if (hi < lo) hi += range;
    // one path is a few bins wide
    const double blur = 1.5 * (double)n / (map_->kTot - 1);
    const double wide = std::max(0.0, hi - lo - 2 * blur);
    double mid = (lo + hi) / 2;
    const double from = map_->g / 2.0 - range / 2;
    while (mid < from) mid += range;
    while (mid >= from + range) mid -= range;
    centre_ = mid;
    spread_ = wide;
    const double shift = mid - map_->g / 2.0;
    const double room = map_->g - wide;
    if (std::abs(shift) > std::max(room / 8, 2.0) && std::abs(shift) < range / 2) {
        const int64_t mv = std::lround(shift);
        const int64_t to = frameAt_ + mv;
        if (to + kP1 + map_->g - back_ >= in_.base()) { frameAt_ = to; p1Off_ -= (int)mv; centre_ -= (double)mv; return true; }
    }
    return false;
}

void Sync::take(Symbol& s, int l) {
    const int n = map_->n, kt = map_->kTot, half = (kt - 1) / 2;
    s.l = l;
    if (s.re.size() < (size_t)kt + 32) { s.re.resize(27841 + 64); s.im.resize(27841 + 64); }
    const float *fr = fft_.re(), *fi = fft_.im();
    for (int part = 0; part < 2; part++) {
        const float* __restrict a = part ? fr - half : fr + n - half;
        const float* __restrict b = part ? fi - half : fi + n - half;
        const float *__restrict c = rampR_.data(), *__restrict d = rampI_.data();
        float *__restrict x = s.re.data(), *__restrict y = s.im.data();
        const int k0 = part ? half : 0, k1 = part ? kt : half;
        for (int k = k0; k < k1; k++) {
            x[k] = a[k] * c[k] - b[k] * d[k];
            y[k] = a[k] * d[k] + b[k] * c[k];
        }
    }
}

void Sync::track(Symbol& s, int l) {
    using cd = std::complex<double>;
    const auto& pil = map_->map(l).pilots;
    const float pn = FrameMap::pn(l);
    const int mid = map_->kTot / 2;
    double phi = 0;
    if (l > 0) {
        double sum[2][2] = {{0, 0}, {0, 0}};
        for (const Pilot& p : pil) if (refOk_[p.k]) {
            const float x = s.re[p.k] * p.a, y = s.im[p.k] * p.a, a = refR_[p.k], b = refI_[p.k];
            double* t = sum[p.k > mid];
            t[0] += x * a + y * b;
            t[1] += y * a - x * b;
        }
        const cd lo = cd(sum[0][0], sum[0][1]) * (double)pn, hi = cd(sum[1][0], sum[1][1]) * (double)pn;
        const double turn = std::arg(hi * std::conj(lo));
        phi = std::arg(lo * std::polar(1.0, turn / 2) + hi * std::polar(1.0, -turn / 2));
        // clock: the signal is `late` samples behind the frame's first symbol
        const double late = -turn * map_->n / (M_PI * map_->kTot);
        in_.setClock(in_.clock() + 0.06 * late / map_->ts);
        in_.slip(0.35 * late);
        double d = phi - lastPhi_;
        d -= 2 * M_PI * std::round(d / (2 * M_PI));
        in_.setHz(in_.hz() + 0.12 * d / (2 * M_PI * map_->ts) * in_.elementary());
    } else std::fill(refOk_.begin(), refOk_.end(), (uint8_t)0);
    lastPhi_ = phi;
    s.c = (float)std::cos(phi); s.s = (float)std::sin(phi);
    for (const Pilot& p : pil) {
        const float g = pn / p.a, x = s.re[p.k] * g, y = s.im[p.k] * g;
        const float a = x * s.c + y * s.s, b = y * s.c - x * s.s;
        if (refOk_[p.k]) { refR_[p.k] += 0.5f * (a - refR_[p.k]); refI_[p.k] += 0.5f * (b - refI_[p.k]); }
        else { refR_[p.k] = a; refI_[p.k] = b; refOk_[p.k] = 1; }
    }
}

int Sync::l1Pre() {
    // The cells of L1-pre sit on the same carriers in the normal and the extended mode.
    const int np = map_->np2, step = map_->dxP2, off = map_->kExt;
    static thread_local std::vector<int8_t> llr;
    llr.assign(kL1PreCells, 0);
    double noise = 0, power = 0;
    int cnt = 0;
    std::vector<float> soft(kL1PreCells);
    const int8_t* w = prbs().data() + (map_->mode.ext ? 0 : extCarriers(map_->mode.log2n));
    const float amp = std::sqrt(step == 6 ? 37.f : 31.f) / 5;
    const int per = kL1PreCells / np;
    for (int l = 0; l < np; l++) {
        const Symbol& s = *held_[(size_t)l];
        const float pn = FrameMap::pn(l) / amp;
        auto h = [&](int k, float& a, float& b) { const float g = pn * w[k]; a = s.re[(size_t)k] * g; b = s.im[(size_t)k] * g; };
        for (int k = off + step; k + step < map_->kTot - off; k += step) {
            float a0, b0, a1, b1, a2, b2;
            h(k - step, a0, b0); h(k, a1, b1); h(k + step, a2, b2);
            const float dr = a0 - 2 * a1 + a2, di = b0 - 2 * b1 + b2;
            noise += dr * dr + di * di; power += a1 * a1 + b1 * b1; cnt++;
        }
        const auto& cell = map_->map(l).cell;
        for (int p = 0; p < per; p++) {
            const int k = cell[(size_t)p], k0 = k - k % step;
            float a0, b0, a1, b1;
            h(k0, a0, b0); h(k0 + step, a1, b1);
            const float t = (float)(k - k0) / (float)step;
            const float a = a0 + t * (a1 - a0), b = b0 + t * (b1 - b0);
            soft[(size_t)(p * np + l)] = s.re[(size_t)k] * a + s.im[(size_t)k] * b;
        }
    }
    noise = noise / 6 / cnt * amp * amp;
    const float scale = (float)(4 * 4 / (noise * 1.3 + 1e-3 * power / cnt));
    for (int i = 0; i < kL1PreCells; i++) llr[(size_t)i] = (int8_t)std::lround(std::clamp(soft[(size_t)i] * scale, -120.f, 120.f));
    L1Pre x;
    if (!decodeL1Pre(llr.data(), x)) return 0;
    if (x.pp < 1 || x.pp > 8 || x.gi != map_->mode.gi) return 0;
    Mode m = map_->mode;
    m.pp = x.pp; m.ext = x.bwtExt && m.log2n >= 13; m.tr = x.papr == 2 || x.papr == 3; m.lf = x.dataSymbols + np;
    if (m.lf < np + 3) return 0;
    pre_ = x;
    const bool same = known_ && m == map_->mode;
    known_ = true;
    if (!same) setMode(m);
    return same ? 1 : 2;
}

bool Sync::symbol() {
    const int g = map_->g, n = map_->n;
    int64_t start = frameAt_ + kP1 + (int64_t)l_ * map_->ts;
    if (!ensure(start + g + n + 16)) return false;
    Timer t(seconds[2]);
    if (l_ == 0 && !settled_) {
        if (!fine_) { fine_ = true; coarse(); return true; }
        transform(start + g - back_);
        if (delays()) {
            start = frameAt_ + kP1;
            if (!ensure(start + g + n + 16)) return true;
            transform(start + g - back_);
        }
        settled_ = true;
        // turn every carrier so that the middle of the echoes has no delay
        const double w = 2 * M_PI * centre_ / n;
        std::complex<double> z = 1, d = std::polar(1.0, w);
        for (int k = 0; k < map_->kTot; k++) {
            if (k % 256 == 0) z = std::polar(1.0, std::fmod(w * k, 2 * M_PI));
            rampR_[(size_t)k] = (float)z.real(); rampI_[(size_t)k] = (float)z.imag();
            z *= d;
        }
    } else transform(start + g - back_);
    auto s = blank();
    take(*s, l_);
    track(*s, l_);
    if (l_ < map_->np2) {
        held_.push_back(s);
        if (l_ + 1 == map_->np2) {
            // often enough to see a change, always until it is known and when asked
            int r = 1;
            sincePre_++;
            const int every = std::max(1, (int)(0.25 * in_.elementary() / ((double)map_->mode.lf * map_->ts)));
            if (!known_ || sincePre_ >= every || readPre.exchange(false)) {
                r = l1Pre();
                if (r) { sincePre_ = 0; preBad_ = 0; }
                else {
                    preBad_++;
                    { std::lock_guard<std::mutex> lk(mx_); info_.preErrors++; }
                    if (!known_) fine_ = false;
                    if (preBad_ > (known_ ? 12 : 4)) { startSearch(false); return true; }
                }
            }
            if (r == 2) {  // again, now with all its carriers
                l_ = 0; settled_ = false;
                for (auto& h : held_) recycle(h);
                held_.clear();
                publish();
                return true;
            }
            if (known_) {
                frame_ = std::make_shared<FrameInfo>();
                frame_->map = map_; frame_->pre = pre_; frame_->number = ++number_; frame_->fresh = fresh_;
                frame_->seconds = fresh_ ? 0 : (double)(frameAt_ - lastFrameAt_) / in_.elementary();
                frame_->spread = spread_;
                const double res = 2.0 * n / map_->kTot;
                frame_->width = (float)std::min((spread_ * 1.15 + 6 * res) / n, 0.9 / map_->dxP2);
                fresh_ = false;
                for (auto& h : held_) { h->f = frame_; if (onSymbol) onSymbol(h); }
            }
            held_.clear();
        }
    } else if (known_) {
        s->f = frame_;
        if (onSymbol) onSymbol(s);
    } else recycle(s);
    in_.drop(l_ < map_->np2 ? frameAt_ : start + map_->ts - 128);
    if (++l_ < map_->mode.lf) return true;
    publish();
    expected_ = frameAt_ + kP1 + (int64_t)map_->mode.lf * map_->ts;
    state_ = kCheck;
    return true;
}

// The P1 where it is due. Missing: the frame is taken all the same, a few times over.
bool Sync::check() {
    const int64_t due = expected_ + p1Off_;
    if (!ensure(due + 64 + kP1 + 16)) return false;
    Timer t(seconds[1]);
    P1 p;
    const bool seen = due - 48 > in_.base() && scan(due - 48, 97, 0.2, p) && decode(p);
    if (seen && p.s1 == first_.s1 && p.s2 == first_.s2) {
        missed_ = 0;
        const int64_t off = p.at - expected_;
        beginFrame(expected_);
        p1Off_ = (int)off;
    } else if (seen || (first_.s2 & 1)) {
        gapAt_ = expected_;
        at_ = seen ? due + kP1 : due - 48;
        state_ = kGap;
    } else if (++missed_ > 4) startSearch(false);
    else beginFrame(expected_);
    return true;
}

void Sync::publish() {
    std::lock_guard<std::mutex> lk(mx_);
    info_.tracking = known_;
    info_.cfoHz = in_.hz();
    info_.ppm = in_.clock() * 1e6;
    info_.fft = map_ ? map_->n : 0;
}

std::shared_ptr<Symbol> Sync::blank() {
    std::lock_guard<std::mutex> lk(poolMx_);
    std::shared_ptr<Symbol> s;
    if (pool_.empty()) s = std::make_shared<Symbol>();
    else { s = pool_.back(); pool_.pop_back(); }
    s->f.reset(); s->c = 1; s->s = 0;
    return s;
}

void Sync::recycle(std::shared_ptr<Symbol> s) {
    std::lock_guard<std::mutex> lk(poolMx_);
    s->f.reset();
    if (pool_.size() < 64) pool_.push_back(std::move(s));
}

}  // namespace dvb::t2
