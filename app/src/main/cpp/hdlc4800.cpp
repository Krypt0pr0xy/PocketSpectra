// SPDX-License-Identifier: GPL-2.0-or-later
// HDLC 4800 data recogniser, see hdlc4800.h.
#include "hdlc4800.h"
#include <algorithm>

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr int kDecim = Hdlc4800Decoder::kRate / Hdlc4800Decoder::kInnerRate;

// windowed-sinc low-pass (Hamming), unity gain at DC
std::vector<float> lowpass(int taps, float cutoff, float fs) {
    std::vector<float> h((size_t)taps);
    const float m = (taps - 1) / 2.f, fc = cutoff / fs;
    float sum = 0;
    for (int i = 0; i < taps; i++) {
        const float t = i - m;
        const float s = std::fabs(t) < 1e-6f ? 2 * fc : std::sin(2 * kPi * fc * t) / (kPi * t);
        h[(size_t)i] = s * (0.54f - 0.46f * std::cos(2 * kPi * i / (taps - 1)));
        sum += h[(size_t)i];
    }
    for (auto& v : h) v /= sum;
    return h;
}
}  // namespace

Hdlc4800Decoder::Hdlc4800Decoder() {
    // the signal: 99 % of its power within 5.7 kHz, plus the carrier offset of an untuned sender
    hDec_ = lowpass(kDecTaps, 4000.f, (float)kRate);
    snrCorr_ = 10 * std::log10(12500.0 / noiseBandwidth());
    reset();
}

double Hdlc4800Decoder::noiseBandwidth() const {
    double s = 0, s2 = 0;
    for (float h : hDec_) { s += h; s2 += (double)h * h; }
    return kRate * s2 / (s * s);
}

void Hdlc4800Decoder::reset() {
    histDec_.assign(2 * kDecTaps, cf(0, 0));
    posDec_ = phaseDec_ = 0;
    std::fill(y_, y_ + kRing, cf(0, 0));
    std::fill(s_, s_ + kRing, 0.f);
    std::fill(f_, f_ + kRing, 0.f);
    std::fill(fRaw_, fRaw_ + kRing, 0.f);
    sSum_ = 0;
    n_ = 0;
    for (int p = 0; p < kPaths; p++) {
        std::fill(blockMax_[p], blockMax_[p] + kAmpBits, 0.f);
        amp_[p] = 0;
        pathFrames_[p] = 0;
        for (auto& d : dec_[p]) d = Deframer();
    }
    pend_ = Pending();
    held_ = Pending();
    lastCounted_ = -1;
    ends_.clear();
    starts_.clear();
    st_ = Stats();
    publish();
}

void Hdlc4800Decoder::feed(const cf* x, size_t n) {
    for (size_t i = 0; i < n; i++) {
        cf v = x[i];
        if (!std::isfinite(v.real()) || !std::isfinite(v.imag())) v = cf(0, 0);
        histDec_[(size_t)posDec_] = histDec_[(size_t)(posDec_ + kDecTaps)] = v;
        posDec_ = (posDec_ + 1) % kDecTaps;
        if (++phaseDec_ < kDecim) continue;
        phaseDec_ = 0;
        cf acc(0, 0);
        const cf* h = &histDec_[(size_t)posDec_];
        for (int k = 0; k < kDecTaps; k++) acc += hDec_[(size_t)k] * h[k];
        inner(acc);
    }
    if (pend_.valid && n_ - pend_.end > 2 * kSpb) commit();
    publish();
}

namespace {
inline float angle(std::complex<float> z) {
    const float a = (z.real() == 0 && z.imag() == 0) ? 0.f : std::atan2(z.imag(), z.real());
    return std::isfinite(a) ? a : 0.f;
}
}  // namespace

void Hdlc4800Decoder::inner(cf y) {
    const long long n = n_++;
    y_[n & kMask] = y;
    // phase path: phase change over one bit
    const float s = angle(y * std::conj(y_[(n - kSpb) & kMask]));
    s_[n & kMask] = s;
    sSum_ += s - s_[(n - kMeanBits * kSpb) & kMask];
    // frequency path: phase change over 2 samples (up to +-5 kHz without wrapping), mean over one bit
    fRaw_[n & kMask] = angle(y * std::conj(y_[(n - 2) & kMask]));
    float f = 0;
    for (int k = 0; k < kSpb; k++) f += fRaw_[(n - k) & kMask];
    f_[n & kMask] = f;
    if (n < kMeanBits * kSpb + kSpb) return;  // the rings are not full yet
    // both paths look at the sample kDelay back, the middle of the mean's window
    const long long m = n - kDelay;
    const float q[kPaths] = {s_[m & kMask] - (float)(sSum_ / (kMeanBits * kSpb)), f_[m & kMask] - f_[(m - kSpb) & kMask]};
    const int phase = (int)(n % kSpb), block = (int)((n / kSpb) % kAmpBits);
    for (int p = 0; p < kPaths; p++) {
        // pulse amplitude: the highest |q| in the last kAmpBits bits (bit stuffing puts a change in
        // every six bits; on an idle carrier it sinks to the noise within them)
        float& bm = blockMax_[p][block];
        if (phase == 0) bm = 0;
        bm = std::max(bm, std::fabs(q[p]));
        if (phase == kSpb - 1) amp_[p] = *std::max_element(blockMax_[p], blockMax_[p] + kAmpBits);
        decide(p, phase, q[p]);
    }
    if (pend_.valid && n - pend_.end > 2 * kSpb) commit();
}

void Hdlc4800Decoder::decide(int path, int phase, float q) {
    Deframer& d = dec_[path][phase];
    const bool pulse = std::fabs(q) > kThreshold * amp_[path];
    // noise: a bit without a change between two without (away from the pulses' tails)
    if (!d.p2 && !d.p1 && !pulse) {
        d.noise += (double)d.q1 * d.q1;
        d.noiseN++;
    }
    d.p2 = d.p1;
    d.p1 = pulse;
    d.q1 = q;
    const HdlcDeframer::Event e = d.h.bit(pulse ? 0 : 1);  // NRZI: a change is a zero
    if (e == HdlcDeframer::None) return;
    if (e == HdlcDeframer::Frame) {
        const auto& f = d.h.frame();
        if (d.startAt >= 0 && (int)f.size() >= kMinOctets && HdlcDeframer::fcsOk(f.data(), f.size())) goodFrame(path, d, (int)f.size());
    }
    d.startAt = n_ - 1;
    d.noise = 0;
    d.noiseN = 0;
}

void Hdlc4800Decoder::goodFrame(int path, const Deframer& d, int octets) {
    const long long end = n_ - 1;
    // the noise in the bits without a change, from the phase noise of one sample, 1/(2 SNR) in the
    // low-pass's bandwidth: the phase path is a difference of two samples (1/SNR), the frequency
    // path weighs twelve (6/SNR); given in 12.5 kHz
    float snr = NAN;
    if (d.noiseN > 8 && d.noise > 0) {
        const double var = d.noise / (double)d.noiseN / (path == 0 ? 1.0 : 6.0);
        snr = (float)(10 * std::log10(1 / var) - snrCorr_);
    }
    if (pend_.valid && end - pend_.end <= 2 * kSpb) {  // the same frame from another phase or path
        if (std::isfinite(snr) && (!std::isfinite(pend_.snr) || snr > pend_.snr)) pend_.snr = snr;
        pend_.votes[path]++;
        return;
    }
    if (pend_.valid) commit();
    pend_ = Pending();
    pend_.valid = true;
    pend_.start = d.startAt;
    pend_.end = end;
    pend_.octets = octets;
    pend_.snr = snr;
    pend_.votes[path] = 1;
}

void Hdlc4800Decoder::commit() {
    const Pending f = pend_;
    pend_.valid = false;
    const long long confirm = (long long)kConfirmMs * kInnerRate / 1000;
    if (lastCounted_ >= 0 && f.end - lastCounted_ <= confirm) {
        count(f);
    } else if (held_.valid && f.end - held_.end <= confirm) {
        count(held_);
        count(f);
        held_.valid = false;
    } else {
        held_ = f;  // alone so far (an older one without a partner is dropped)
    }
}

void Hdlc4800Decoder::count(const Pending& f) {
    lastCounted_ = f.end;
    st_.frames++;
    pathFrames_[f.votes[1] > f.votes[0] ? 1 : 0]++;
    st_.modulation = pathFrames_[1] > pathFrames_[0] ? ModFrequency : ModPhase;
    st_.lengths[std::min(f.octets, kLenBins - 1)]++;
    st_.minOctets = st_.minOctets ? std::min(st_.minOctets, f.octets) : f.octets;
    st_.maxOctets = std::max(st_.maxOctets, f.octets);
    if (std::isfinite(f.snr)) {
        st_.snrDb = f.snr;
        st_.minSnrDb = std::isfinite(st_.minSnrDb) ? std::min(st_.minSnrDb, f.snr) : f.snr;
        st_.maxSnrDb = std::isfinite(st_.maxSnrDb) ? std::max(st_.maxSnrDb, f.snr) : f.snr;
    }
    ends_.push_back(f.end);
    starts_.push_back(f.start);
    if (starts_.size() > (size_t)kGridIntervals + 1) starts_.erase(starts_.begin());
    grid();
}

float Hdlc4800Decoder::gridPeriod(const std::vector<double>& iv) {
    if ((int)iv.size() < kMinIntervals) return 0;
    const double tol = 1.5;
    // candidates: the shortest intervals divided by 1, 2, 3 ... down to 10 ms
    std::vector<double> sorted(iv);
    std::sort(sorted.begin(), sorted.end());
    double best = 0, bestRefined = 0;
    for (size_t c = 0; c < std::min<size_t>(4, sorted.size()); c++) {
        for (int k = 1; sorted[c] / k >= 10; k++) {
            double p = sorted[c] / k;
            if (p <= best) break;
            // refine on the short multiples first (an error of the candidate grows with the multiple)
            int fit = 0;
            for (int pass = 0; pass < 3; pass++) {
                double num = 0, den = 0;
                fit = 0;
                for (double v : iv) {
                    const double m = std::round(v / p);
                    if (m >= 1 && (pass > 0 || m <= 4) && std::fabs(v - m * p) <= tol) { fit++; num += v * m; den += m * m; }
                }
                if (den > 0) p = num / den;
            }
            if (fit * 10 >= (int)iv.size() * 9) { best = sorted[c] / k; bestRefined = p; break; }
        }
    }
    return (float)bestRefined;
}

void Hdlc4800Decoder::grid() {
    std::vector<double> iv;
    for (size_t i = 1; i < starts_.size(); i++) {
        const double ms = (double)(starts_[i] - starts_[i - 1]) * 1000.0 / kInnerRate;
        if (ms >= 5 && ms <= 2000) iv.push_back(ms);
    }
    st_.gridMs = gridPeriod(iv);
}

void Hdlc4800Decoder::publish() {
    // frames per second and the recognition from the frames ending in the last kRecentMs, a sparse
    // link from those in the last kSparseMs
    const long long window = (long long)kRecentMs * kInnerRate / 1000, longWindow = (long long)kSparseMs * kInnerRate / 1000;
    while (!ends_.empty() && n_ - ends_.front() > longWindow) ends_.pop_front();
    int recent = 0;
    for (auto it = ends_.rbegin(); it != ends_.rend() && n_ - *it <= window; ++it) recent++;
    st_.recognised = recent >= kMinRecent;
    st_.sparse = !st_.recognised && (int)ends_.size() >= kMinRecent;
    const long long span = std::min(window, std::max<long long>(n_, kInnerRate));
    st_.perSecond = (float)recent * kInnerRate / (float)span;
    std::lock_guard<std::mutex> l(mtx_);
    pub_ = st_;
    lastFeed_ = std::chrono::steady_clock::now();
}

Hdlc4800Decoder::Stats Hdlc4800Decoder::stats() const {
    std::lock_guard<std::mutex> l(mtx_);
    Stats s = pub_;
    if (std::chrono::steady_clock::now() - lastFeed_ > std::chrono::milliseconds(kStallMs)) s.recognised = s.sparse = false;
    return s;
}
