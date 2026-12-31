// SPDX-License-Identifier: GPL-2.0-or-later
#include "lora.h"
#include "libs/kiss_fft/kiss_fft.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {

constexpr int kHunt = 5;            // windows added up while hunting (a preamble has at least 8)
constexpr float kHuntRatio = 3.0f;  // highest line over the mean of the added spectra
constexpr float kDownRatio = 5.2f, kDownPerSf = 0.35f;  // two added windows of the down chirps, more for more bins
// line of the header's symbols over the noise of one bin: noise alone gives 5 to 8, the weakest
// readable packets 22 and more
constexpr double kClear = 16;
constexpr int kMaxWait = 48;        // symbols from the preamble's detection to the down chirps
constexpr int kRef = 8;             // preamble symbols used for the refinement
constexpr int kTaps = 32, kPhases = 128;  // fractional low-pass, taps at 2 samples per chip

inline int mod(long long a, int n) { const long long m = a % n; return (int)(m < 0 ? m + n : m); }

// The low-pass of the bandwidth at any fraction of a sample: kPhases + 1 rows
struct FracTable {
    std::vector<float> h;
    FracTable() : h((kPhases + 1) * kTaps) {
        for (int p = 0; p <= kPhases; p++) {
            double sum = 0;
            float* r = &h[(size_t)p * kTaps];
            for (int i = 0; i < kTaps; i++) {
                const double t = i - (kTaps / 2 - 1) - (double)p / kPhases;  // samples from the wanted instant
                const double x = t / LoraRx::kOs;                           // chips
                const double s = std::fabs(x) < 1e-9 ? 1 : std::sin(M_PI * x) / (M_PI * x);
                const double w = std::fabs(t) >= kTaps / 2.0 ? 0 : 0.5 + 0.5 * std::cos(2 * M_PI * t / kTaps);
                r[i] = (float)(s * w);
                sum += r[i];
            }
            for (int i = 0; i < kTaps; i++) r[i] /= (float)sum;
        }
    }
};
const FracTable& frac() { static const FracTable t; return t; }

// x^8 + x^6 + x^5 + x^4 + 1, start 0xFF
struct Whitening {
    uint8_t w[255];
    Whitening() {
        uint8_t s = 0xFF;
        for (uint8_t& b : w) {
            b = s;
            s = (uint8_t)((s << 1) | (((s >> 7) ^ (s >> 5) ^ (s >> 4) ^ (s >> 3)) & 1));
        }
    }
};

// code word of a nibble, first bit sent = bit 0 of the result
struct Codes {
    uint8_t full[16], parity[16];
    Codes() {
        for (int d = 0; d < 16; d++) {
            const int a = d & 1, b = (d >> 1) & 1, c = (d >> 2) & 1, e = (d >> 3) & 1;
            full[d] = (uint8_t)(d | (a ^ b ^ c) << 4 | (b ^ c ^ e) << 5 | (a ^ b ^ e) << 6 | (a ^ c ^ e) << 7);
            parity[d] = (uint8_t)(d | (a ^ b ^ c ^ e) << 4);
        }
    }
};
const Codes& codes() { static const Codes c; return c; }

int bestNibble(const float* llr, int len) {
    const uint8_t* cw = len == 5 ? codes().parity : codes().full;
    int best = 0;
    float bestSum = -1e30f;
    for (int d = 0; d < 16; d++) {
        float s = 0;
        for (int i = 0; i < len; i++) s += (cw[d] >> i) & 1 ? llr[i] : -llr[i];
        if (s > bestSum) { bestSum = s; best = d; }
    }
    return best;
}

// Decimating low-pass, 12 taps per step of the decimation (Kaiser 7): flat to 0.62 of the
// bandwidth, 70 dB down where the decimation folds onto that. Works on whole blocks: half the
// time of dsp::DecimatorC with the 24 taps per step its window needs, and this is most of the receiver's work.
class Decimator {
public:
    void init(int d, double cutoff) {  // cutoff: of the output rate
        d_ = d;
        const int n = 12 * d;
        h_.resize(n);
        auto i0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 30; k++) { t *= x / 2 / k; s += t * t; } return s; };
        double sum = 0;
        for (int i = 0; i < n; i++) {
            const double x = i - (n - 1) / 2.0, r = x / ((n - 1) / 2.0), a = 2 * M_PI * cutoff / d * x;
            const double v = (std::fabs(a) < 1e-9 ? 1 : std::sin(a) / a) * i0(7 * std::sqrt(std::max(0.0, 1 - r * r)));
            h_[i] = (float)v;
            sum += v;
        }
        for (float& v : h_) v /= (float)sum;
        buf_.assign(n - 1, cf(0, 0));
        at_ = 0;
    }
    size_t process(const cf* in, size_t n, cf* out) {
        const size_t taps = h_.size(), keep = taps - 1;
        buf_.resize(keep + n);
        std::copy(in, in + n, buf_.begin() + (long)keep);
        size_t o = 0, p = at_;
        for (; p + taps <= buf_.size(); p += (size_t)d_) {
            const float* x = reinterpret_cast<const float*>(&buf_[p]);
            const float* h = h_.data();
            float re = 0, im = 0;
            for (size_t k = 0; k < taps; k++) { re += x[2 * k] * h[k]; im += x[2 * k + 1] * h[k]; }
            out[o++] = cf(re, im);
        }
        at_ = p - n;
        std::copy(buf_.end() - (long)keep, buf_.end(), buf_.begin());
        return o;
    }
private:
    int d_ = 1;
    size_t at_ = 0;            // place of the next output's first sample
    std::vector<float> h_;
    std::vector<cf> buf_;
};

}  // namespace

struct LoraRx::Fft {
    kiss_fft_cfg cfg;
    std::vector<cf> in, out;
    explicit Fft(int n) : cfg(kiss_fft_alloc(n, 0, nullptr, nullptr)), in(n), out(n) {}
    ~Fft() { kiss_fft_free(cfg); }
    Fft(const Fft&) = delete;
    Fft& operator=(const Fft&) = delete;
    void run() { kiss_fft(cfg, reinterpret_cast<kiss_fft_cpx*>(in.data()), reinterpret_cast<kiss_fft_cpx*>(out.data())); }
};

LoraRx::Fft& LoraRx::fft(int n) {
    std::unique_ptr<Fft>& f = ffts_[n];
    if (!f) f.reset(new Fft(n));
    return *f;
}

// One frequency and bandwidth: 2 samples per chip in a ring
struct LoraRx::Stream {
    int64_t hz;
    int bw, decim;                   // decim: from the stick's rate
    Stream* from = nullptr;          // a wider stream this one lies in: taken out of its samples, which is cheaper
    dsp::Nco nco;
    Decimator dec;
    std::vector<cf> mix, base, ring;
    long long mask = 0, n = 0;       // n: samples written so far
    std::vector<std::unique_ptr<Demod>> demods;
    // sample [i], 0 outside what the ring holds
    cf at(long long i) const { return i < 0 || i >= n || i < n - (mask + 1) ? cf(0, 0) : ring[(size_t)(i & mask)]; }
};

struct LoraRx::Demod {
    LoraRx& rx;
    Stream& st;
    const Setting set;
    const int sf, N, L;              // chips and samples per symbol
    const bool ldro;                 // symbols of 16 ms and more: two bits less per symbol
    std::vector<cf> down2;           // conjugate up chirp at 2 samples per chip
    std::vector<cf> down1;           // at 1 sample per chip
    enum { Hunting, Waiting, Data } state = Hunting;
    long long pos = 0;               // next window (hunting, waiting)
    std::vector<std::vector<float>> last;
    int lastN = 0;
    // waiting for the down chirps
    int waited = 0, quiet = 0, after = 0;
    std::vector<float> prevDown;
    float bestPair = 0;
    int bestBin = 0;
    bool clear = false;              // the preamble was far above the noise
    char why[80] = "";               // why align() refused
    long long bestAt = 0;
    // the frame
    double start = 0;                // sample of the next symbol
    double cfo = 0;                  // bins of BW / N
    double step = 1;                 // samples per sample of the transmitter's clock
    int symbol = 0, symbols = 0;
    int sync = 0;
    int cr = 4, len = 0;
    bool crcOn = false;
    std::vector<float> llrs;         // sf per symbol, of the block being collected
    std::vector<uint8_t> nibbles;
    double sigSum = 0, noiseSum = 0;
    double drift = 0;
    long long frameAt = 0;
    std::vector<float> spec;         // scratch
    std::vector<cf> chips;

    Demod(LoraRx& r, Stream& s, const Setting& v)
        : rx(r), st(s), set(v), sf(v.sf), N(1 << v.sf), L(N * kOs), ldro((double)N / v.bw >= 0.016), down2(L), down1(N), last(kHunt), spec(N), chips(N) {
        for (int i = 0; i < L; i++) {
            const double t = (double)i / kOs;
            down2[i] = std::polar(1.f, (float)(-2 * M_PI * std::fmod(t * t / (2.0 * N) - 0.5 * t, 1.0)));
        }
        for (int i = 0; i < N; i++) down1[i] = down2[(size_t)i * kOs];
        pos = s.n;
    }

    void hunt() { state = Hunting; lastN = 0; }

    // Line powers of the window at [p], folded onto N bins, over their mean. The chirp of a window
    // that begins inside a symbol wraps once: two lines N bins apart, added as powers.
    void window(long long p, bool up, std::vector<float>& o) {
        Fft& f = rx.fft(L);
        if (p >= 0 && p + L <= st.n && p >= st.n - (st.mask + 1)) {
            // the usual case, in one or two straight pieces of the ring
            const float s = up ? 1.f : -1.f;
            float* o2 = reinterpret_cast<float*>(f.in.data());
            const float* c = reinterpret_cast<const float*>(down2.data());
            for (int i = 0; i < L;) {
                const size_t from = (size_t)((p + i) & st.mask);
                const int m = (int)std::min<long long>(L - i, st.mask + 1 - (long long)from);
                const float* x = reinterpret_cast<const float*>(&st.ring[from]);
                for (int k = 0; k < m; k++) {
                    const float cr = c[2 * (i + k)], ci = s * c[2 * (i + k) + 1], xr = x[2 * k], xi = x[2 * k + 1];
                    o2[2 * (i + k)] = xr * cr - xi * ci;
                    o2[2 * (i + k) + 1] = xr * ci + xi * cr;
                }
                i += m;
            }
        } else for (int i = 0; i < L; i++) f.in[i] = st.at(p + i) * (up ? down2[i] : std::conj(down2[i]));
        f.run();
        o.resize(N);
        double sum = 0;
        for (int k = 0; k < N; k++) { o[k] = std::norm(f.out[k]) + std::norm(f.out[k + N]); sum += o[k]; }
        const float g = sum > 0 ? (float)(N / sum) : 0;
        for (float& v : o) v *= g;
    }

    // Adds the window at [pos] to the last ones: the place of the preamble's line or -1. [best]: its
    // height in the sum, [zero]: the height at 0.
    int preambleLine(float& best, float* zero) {
        window(pos, true, last[lastN % kHunt]);
        best = 0;
        if (++lastN < kHunt) return -1;
        std::fill(spec.begin(), spec.end(), 0.f);
        for (const std::vector<float>& v : last) for (int k = 0; k < N; k++) spec[k] += v[k];
        const int bin = (int)(std::max_element(spec.begin(), spec.end()) - spec.begin());
        best = spec[bin];
        if (zero) *zero = std::max(spec[0], std::max(spec[1], spec[N - 1]));
        return best < kHuntRatio * kHunt ? -1 : bin;
    }

    // The last window began [bin] chips into a symbol: the next one on a symbol, as early as possible
    void layOn(int bin) {
        const int go = (N - bin) % N;
        pos += (long long)go * kOs;
        if (go > N / 2) pos -= L;
        lastN = quiet = 0;
    }

    // N chips from sample [p] on, frequency error removed, one per chip
    void resample(double p) {
        const FracTable& t = frac();
        const double w = -2 * M_PI * cfo / N / kOs;   // per sample
        const long long i0 = (long long)std::floor(p) - (kTaps / 2 - 1);
        const int count = (int)std::ceil(L * step) + kTaps + 2;
        static thread_local std::vector<cf> b;
        b.resize(count);
        cf ph = std::polar(1.f, (float)std::fmod(w * (double)(i0 - (long long)start0), 2 * M_PI));
        const cf inc((float)std::cos(w), (float)std::sin(w));
        for (int i = 0; i < count; i++) {
            b[i] = st.at(i0 + i) * ph;
            ph *= inc;
            if ((i & 511) == 511) ph /= std::abs(ph);
        }
        const double f0 = p - std::floor(p);
        for (int k = 0; k < N; k++) {
            const double u = f0 + k * (double)kOs * step;
            const int ui = (int)u;
            const float* h = &t.h[(size_t)std::lround((u - ui) * kPhases) * kTaps];
            float re = 0, im = 0;
            const cf* x = &b[ui];
            for (int j = 0; j < kTaps; j++) { re += h[j] * x[j].real(); im += h[j] * x[j].imag(); }
            chips[k] = cf(re, im);
        }
    }
    double start0 = 0;               // reference of the mixer's phase

    // spectrum of the symbol at [p] with [zp]-fold zero padding, added to [acc]
    void lines(double p, bool up, int zp, std::vector<float>& acc) {
        resample(p);
        Fft& f = rx.fft(N * zp);
        std::fill(f.in.begin(), f.in.end(), cf(0, 0));
        for (int i = 0; i < N; i++) f.in[i] = chips[i] * (up ? down1[i] : std::conj(down1[i]));
        f.run();
        acc.resize((size_t)N * zp, 0.f);
        for (size_t i = 0; i < acc.size(); i++) acc[i] += std::norm(f.out[i]);
    }

    // place (bins) of the highest line within +-[range] bins of 0
    double peakNear0(const std::vector<float>& a, int zp, double range) const {
        const int n = (int)a.size(), r = std::max(1, (int)(range * zp));
        int b = 0;
        for (int k = -r; k <= r; k++) if (a[mod(k, n)] > a[mod(b, n)]) b = k;
        const double y0 = a[mod(b - 1, n)], y1 = a[mod(b, n)], y2 = a[mod(b + 1, n)], d = y0 - 2 * y1 + y2;
        return (b + (std::fabs(d) > 1e-30 ? 0.5 * (y0 - y2) / d : 0)) / zp;
    }

    // From the first down chirp near sample [d] and the frequency error: refine both, read the sync word
    bool align(long long d, int preamble) {
        double at = (double)d;
        const int refs = std::min(kRef, std::max(3, preamble));
        for (int round = 0; round < 3; round++) {
            start0 = at;
            step = 1 - cfo * set.bw / N / (double)set.hz;
            std::vector<float> u, w;
            const int zp = 4;
            for (int k = 0; k < refs; k++) lines(at - (3.0 + k) * L * step, true, zp, u);
            for (int k = 0; k < 2; k++) lines(at + (double)k * L * step, false, zp, w);
            const double range = round == 0 ? 4 : 1.5;
            const double fu = peakNear0(u, zp, range), fd = peakNear0(w, zp, range);
            cfo += (fu + fd) / 2;
            at -= (fu - fd) / 2 * kOs;
        }
        if (std::fabs(cfo) > N / 4.0) { snprintf(why, sizeof why, "frequency error %+.0f Hz", cfo * set.bw / N); return false; }
        start0 = at;
        step = 1 - cfo * set.bw / N / (double)set.hz;
        int word = 0;
        for (int k = 0; k < 2; k++) {
            std::vector<float> a;
            lines(at - (2.0 - k) * L * step, true, 1, a);
            const int b = (int)(std::max_element(a.begin(), a.end()) - a.begin());
            // 8 bins per step. The chips send a nibble as a signed number, so 8 to 15 lie below 0 (0x2B: 16
            // and N - 40); software transmitters count on upwards (88), with SF7 the two are the same.
            const int at8 = (b + 4) / 8, v = at8 > 15 ? at8 - N / 8 + 16 : at8;
            if (std::abs(b - 8 * at8) > 1 || v < (at8 > 15 ? 8 : 1) || v > 15) {  // 0: still the preamble
                snprintf(why, sizeof why, "sync symbol %d at %d, %+.0f Hz", k, b, cfo * set.bw / N);
                return false;
            }
            word = word << 4 | v;
        }
        sync = word;
        start = at + 2.25 * L * step;
        return true;
    }

    // One data symbol: its line powers, then sf log-likelihood ratios (highest bit first)
    void demodSymbol(bool reduced) {
        std::fill(spec.begin(), spec.end(), 0.f);
        lines(start + drift, true, 1, spec);
        const int b = (int)(std::max_element(spec.begin(), spec.end()) - spec.begin());
        double sum = 0;
        for (float v : spec) sum += v;
        double sig = 0;
        for (int k = -1; k <= 1; k++) sig += spec[mod(b + k, N)];
        const double noise = std::max(1e-30, (sum - sig) / (N - 3));
        sigSum += std::max(0.0, sig - 3 * noise);
        noiseSum += noise;
        // what is left of the timing: the line of a symbol lies on a whole bin
        if (spec[b] > 12 * noise) {
            const double y0 = std::sqrt(spec[mod(b - 1, N)]), y1 = std::sqrt(spec[b]), y2 = std::sqrt(spec[mod(b + 1, N)]);
            double e = y2 > y0 ? y2 / (y1 + y2) : -y0 / (y1 + y0);
            if (std::max(y0, y2) * std::max(y0, y2) < 4 * noise) e = 0;
            drift -= 0.05 * std::max(-0.5, std::min(0.5, e)) * kOs;
        }
        const float amp = (float)std::sqrt(1 / noise);
        const int bits = reduced ? sf - 2 : sf, count = 1 << bits;
        float one[12], zero[12];
        std::fill(one, one + 12, 0.f);
        std::fill(zero, zero + 12, 0.f);
        for (int v = 0; v < count; v++) {
            float e;
            if (reduced) {
                const int c = 4 * v + 1;     // sent as 4 v, shifted by one; a neighbour is this one displaced
                e = std::max(spec[c % N], std::max(spec[(c + 1) % N], spec[c - 1]));
            } else e = spec[(v + 1) % N];
            e = std::sqrt(e) * amp;
            const int g = v ^ (v >> 1);
            for (int i = 0; i < bits; i++) {
                float& t = (g >> (bits - 1 - i)) & 1 ? one[i] : zero[i];
                if (e > t) t = e;
            }
        }
        for (int i = 0; i < bits; i++) llrs.push_back(one[i] - zero[i]);
    }

    // A collected block of [cw] symbols with [rows] bits each -> [rows] nibbles
    void block(int rows, int cw) {
        float w[8];
        for (int r = 0; r < rows; r++) {
            for (int i = 0; i < cw; i++) w[i] = llrs[(size_t)i * rows + mod(i - r - 1, rows)];
            nibbles.push_back((uint8_t)bestNibble(w, cw));
        }
        llrs.clear();
    }

    bool header() {
        const int c = headerCheck(nibbles[0], nibbles[1], nibbles[2]);
        if (c != ((nibbles[3] & 1) << 4 | nibbles[4]) || nibbles[3] > 1) return false;
        len = nibbles[0] << 4 | nibbles[1];
        cr = nibbles[2] >> 1;
        crcOn = nibbles[2] & 1;
        if (len == 0 || cr < 1 || cr > 4) return false;
        nibbles.erase(nibbles.begin(), nibbles.begin() + 5);
        const int rows = ldro ? sf - 2 : sf;
        const int left = 2 * len + (crcOn ? 4 : 0) - (int)nibbles.size();
        symbols = 8 + (left > 0 ? (left + rows - 1) / rows * (cr + 4) : 0);
        return true;
    }

    void finish() {
        const std::lock_guard<std::mutex> l(rx.mtx_);
        Packet p;
        p.set = set;
        p.cr = cr;
        p.sync = sync;
        p.data.resize(len);
        for (int i = 0; i < len; i++) p.data[i] = (uint8_t)((nibbles[2 * i] | nibbles[2 * i + 1] << 4) ^ whitening()[i]);
        p.crc = -1;
        if (crcOn) {
            const uint8_t* n = &nibbles[2 * (size_t)len];
            p.crc = (n[0] | n[1] << 4 | n[2] << 8 | n[3] << 12) == crc16(p.data.data(), len);
        }
        p.snrDb = (float)(10 * std::log10(std::max(1e-6, sigSum / noiseSum / N)));
        p.offsetHz = (float)(cfo * set.bw / N);
        p.at = frameAt * st.decim;
        if (p.crc == 0) rx.st_.bad++;
        else rx.st_.good++;
        rx.queue_.push_back(std::move(p));
        if (rx.queue_.size() > kMaxQueue) rx.queue_.pop_front();
    }

    // works off what the ring holds; false: more samples needed
    bool advance() {
        const long long margin = kTaps + 8;
        switch (state) {
            case Hunting: {
                if (st.n < pos + L) return false;
                float best;
                const int bin = preambleLine(best, nullptr);
                pos += L;
                if (bin < 0) return true;
                layOn(bin);
                clear = best > kHunt * N / 8.f;
                state = Waiting;
                waited = after = 0;
                bestPair = 0;
                prevDown.clear();
                return true;
            }
            case Waiting: {
                if (st.n < pos + L) return false;
                std::vector<float> d;
                window(pos, false, d);
                if (!prevDown.empty()) {
                    float best = 0;
                    int bin = 0;
                    for (int k = 0; k < N; k++) if (prevDown[k] + d[k] > best) { best = prevDown[k] + d[k]; bin = k; }
                    if (best > bestPair && best > 2 * (kDownRatio + kDownPerSf * (float)(sf - kMinSf))) {
                        after = 3;   // a later pair may be better: the first one can lie half on the sync word
                        bestPair = best;
                        bestBin = bin;
                        bestAt = pos - L;
                    }
                }
                prevDown.swap(d);
                // the preamble's line stays at 0; a line elsewhere means that the first one was noise
                if (after == 0) {
                    float best, zero;
                    const int bin = preambleLine(best, &zero);
                    if (bin >= 0 && std::min(bin, N - bin) > 2 && best > 1.3f * zero) {
                        pos += L;
                        layOn(bin);
                        waited = 0;
                        bestPair = 0;
                        prevDown.clear();
                        return true;
                    }
                    if (bin >= 0) quiet = 0;
                    else if (++quiet > kHunt + 5) {
                        if (clear) rx.note(set, st.n * st.decim, "preamble ended, no down chirps");
                        hunt();
                        pos += L;
                        return true;
                    }
                }
                pos += L;
                waited++;
                if (after > 0 && --after == 0) {
                    // the line of the down chirps lies at twice the frequency error; the window is
                    // early by as many chips as the error has bins
                    int two = bestBin;
                    if (two >= N / 2) two -= N;
                    cfo = two / 2.0;
                    if (st.n < pos + margin) { after = 1; waited--; pos -= L; prevDown.clear(); return false; }
                    if (!align(bestAt + (long long)std::lround(cfo * kOs), waited - 5 + kHunt)) {
                        bestPair = 0;    // not the down chirps: go on from here
                        if (clear) rx.note(set, st.n * st.decim, why);
                        return true;
                    }
                    state = Data;
                    symbol = 0;
                    symbols = 8;
                    sigSum = noiseSum = drift = 0;
                    frameAt = (long long)start;
                    llrs.clear();
                    nibbles.clear();
                    return true;
                }
                if (after == 0 && waited > kMaxWait) {
                    if (clear) rx.note(set, st.n * st.decim, "no down chirps in time");
                    hunt();
                }
                return true;
            }
            case Data: {
                if ((double)st.n < start + drift + L * step + margin) return false;
                const bool reduced = symbol < 8 || ldro;
                demodSymbol(reduced);
                symbol++;
                start += L * step;
                if (symbol == 8) {
                    block(sf - 2, 8);
                    const bool right = header();
                    if (!right && sigSum < kClear * noiseSum) { hunt(); pos = (long long)start; return true; }
                    {
                        const std::lock_guard<std::mutex> l(rx.mtx_);
                        rx.st_.preambles++;
                        if (right) rx.st_.headers++;
                    }
                    if (!right) {
                        char b[96];
                        snprintf(b, sizeof b, "sync %02X, header wrong, SNR %.1f dB, %+.0f Hz", sync, 10 * std::log10(sigSum / noiseSum / N), cfo * set.bw / N);
                        rx.note(set, st.n * st.decim, b);
                        hunt();
                        pos = (long long)start;
                        return true;
                    }
                } else if (symbol > 8 && (symbol - 8) % (cr + 4) == 0) {
                    block(reduced ? sf - 2 : sf, cr + 4);
                }
                if (symbol >= symbols) {
                    finish();
                    hunt();
                    pos = (long long)start;
                }
                return true;
            }
        }
        return false;
    }
};

LoraRx::LoraRx() = default;
LoraRx::~LoraRx() = default;

const uint8_t* LoraRx::whitening() { static const Whitening w; return w.w; }

// CCITT over all but the last two bytes, which are added as they are
uint16_t LoraRx::crc16(const uint8_t* d, size_t n) {
    uint16_t c = 0;
    for (size_t i = 0; i + 2 < n; i++) {
        c ^= (uint16_t)(d[i] << 8);
        for (int k = 0; k < 8; k++) c = (uint16_t)(c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1);
    }
    if (n > 0) c ^= d[n - 1];
    if (n > 1) c ^= (uint16_t)(d[n - 2] << 8);
    return c;
}

int LoraRx::headerCheck(int n0, int n1, int n2) {
    auto b = [](int v, int i) { return (v >> i) & 1; };
    const int c4 = b(n0, 3) ^ b(n0, 2) ^ b(n0, 1) ^ b(n0, 0);
    const int c3 = b(n0, 3) ^ b(n1, 3) ^ b(n1, 2) ^ b(n1, 1) ^ b(n2, 0);
    const int c2 = b(n0, 2) ^ b(n1, 3) ^ b(n1, 0) ^ b(n2, 3) ^ b(n2, 1);
    const int c1 = b(n0, 1) ^ b(n1, 2) ^ b(n1, 0) ^ b(n2, 2) ^ b(n2, 1) ^ b(n2, 0);
    const int c0 = b(n0, 0) ^ b(n1, 1) ^ b(n2, 3) ^ b(n2, 2) ^ b(n2, 1) ^ b(n2, 0);
    return c4 << 4 | c3 << 3 | c2 << 2 | c1 << 1 | c0;
}

bool LoraRx::possible(const Setting& s) {
    return s.hz > 0 && s.sf >= kMinSf && s.sf <= kMaxSf && (s.bw == 62500 || s.bw == 125000 || s.bw == 250000 || s.bw == 500000);
}

std::vector<LoraRx::Setting> LoraRx::parse(const std::string& s) {
    std::vector<Setting> o;
    size_t p = 0;
    while (p < s.size() && o.size() < 64) {
        size_t e = s.find(';', p);
        if (e == std::string::npos) e = s.size();
        long long hz = 0;
        int bw = 0, sf = 0;
        Setting v;
        if (sscanf(s.substr(p, e - p).c_str(), "%lld,%d,%d", &hz, &bw, &sf) == 3) {
            v.hz = hz;
            v.bw = bw;
            v.sf = sf;
            if (possible(v) && std::find(o.begin(), o.end(), v) == o.end()) o.push_back(v);
        }
        p = e + 1;
    }
    return o;
}

void LoraRx::configure(const std::vector<Setting>& s) {
    const std::lock_guard<std::mutex> l(mtx_);
    want_.clear();
    for (const Setting& v : s) if (possible(v) && std::find(want_.begin(), want_.end(), v) == want_.end()) want_.push_back(v);
    dirty_ = true;
}

std::vector<int64_t> LoraRx::channels() const {
    const std::lock_guard<std::mutex> l(mtx_);
    std::vector<int64_t> o;
    for (const Setting& v : want_) if (std::find(o.begin(), o.end(), v.hz) == o.end()) o.push_back(v.hz);
    return o;
}

int LoraRx::widest() const {
    const std::lock_guard<std::mutex> l(mtx_);
    int w = 62500;
    for (const Setting& v : want_) w = std::max(w, v.bw);
    return w;
}

void LoraRx::rebuild() {
    std::vector<Setting> want;
    {
        const std::lock_guard<std::mutex> l(mtx_);
        want = want_;
        dirty_ = false;
    }
    built_ = center_.load();
    streams_.clear();
    std::stable_sort(want.begin(), want.end(), [](const Setting& a, const Setting& b) { return a.bw > b.bw; });
    for (const Setting& v : want) {
        const double off = (double)(v.hz - built_);
        if (std::fabs(off) + v.bw / 2.0 > kUsedHalfHz + 50000) continue;
        Stream* s = nullptr;
        for (std::unique_ptr<Stream>& t : streams_) if (t->hz == v.hz && t->bw == v.bw) s = t.get();
        if (!s) {
            streams_.emplace_back(new Stream);
            s = streams_.back().get();
            s->hz = v.hz;
            s->bw = v.bw;
            s->decim = kInputRate / (v.bw * kOs);
            for (size_t i = 0; i + 1 < streams_.size() && !s->from; i++) {
                Stream* t = streams_[i].get();
                if (!t->from && t->bw > v.bw && std::fabs((double)(v.hz - t->hz)) + 0.62 * v.bw <= 0.62 * t->bw) s->from = t;
            }
            const int rate = s->from ? s->from->bw * kOs : kInputRate, d = rate / (v.bw * kOs);
            s->nco.setFreq(s->from ? (double)(s->from->hz - v.hz) : -off, rate);
            s->dec.init(d, 0.95 / kOs);
        }
        const long long need = 32LL * (kOs << v.sf);
        if ((long long)s->ring.size() < need) {
            s->ring.assign((size_t)need, cf(0, 0));  // a power of two
            s->mask = need - 1;
        }
        s->demods.emplace_back(new Demod(*this, *s, v));
    }
}

void LoraRx::reset() {
    resetReq_ = true;
    const std::lock_guard<std::mutex> l(mtx_);
    queue_.clear();
    st_ = Stats();
}

void LoraRx::onSamples(const uint8_t* d, size_t nBytes) {
    const size_t n = nBytes / 2;
    conv_.resize(n);
    for (size_t i = 0; i < n; i++) conv_[i] = cf(((float)d[2 * i] - 127.5f) / 127.5f, ((float)d[2 * i + 1] - 127.5f) / 127.5f);
    process(conv_.data(), n);
}

void LoraRx::process(const cf* x, size_t total) {
    bool dirty;
    {
        const std::lock_guard<std::mutex> l(mtx_);
        dirty = dirty_;
    }
    if (resetReq_.exchange(false) || dirty || built_ != center_.load()) rebuild();
    for (size_t p = 0; p < total; p += 16384) {
        const size_t n = std::min<size_t>(16384, total - p);
        for (std::unique_ptr<Stream>& s : streams_) {
            if (s->from) s->mix = s->from->base;
            else s->mix.assign(x + p, x + p + n);
            const size_t k = s->mix.size();
            s->nco.mix(s->mix.data(), k);
            s->base.resize(k + 2);
            const size_t m = s->dec.process(s->mix.data(), k, s->base.data());
            s->base.resize(m);
            for (size_t i = 0; i < m; i++) s->ring[(size_t)((s->n + (long long)i) & s->mask)] = s->base[i];
            s->n += (long long)m;
            for (std::unique_ptr<Demod>& d : s->demods) while (d->advance()) {}
        }
        n_ += (long long)n;
    }
}

std::vector<LoraRx::Packet> LoraRx::take() {
    const std::lock_guard<std::mutex> l(mtx_);
    std::vector<Packet> o(std::make_move_iterator(queue_.begin()), std::make_move_iterator(queue_.end()));
    queue_.clear();
    return o;
}

LoraRx::Stats LoraRx::stats() const {
    const std::lock_guard<std::mutex> l(mtx_);
    return st_;
}

void LoraRx::note(const Setting& s, long long at, const char* what) {
    const std::lock_guard<std::mutex> l(mtx_);
    char set[64], b[200];
    snprintf(set, sizeof set, "%.4f MHz BW%d SF%d: ", s.hz / 1e6, s.bw / 1000, s.sf);
    // a strong chirp upsets the fast settings again and again: one line each, so that the slow ones get a word in
    if (!strstr(what, "header wrong") && notes_.find(set) != std::string::npos) return;
    snprintf(b, sizeof b, "%s%.2f s %s%s", notes_.empty() ? "" : "; ", at / (double)kInputRate, set, what);
    if (notes_.size() + strlen(b) < kMaxNotes) notes_ += b;
}

std::string LoraRx::poll() {
    const Stats s = stats();
    char b[256];
    snprintf(b, sizeof b, "%lld\x1f%lld\x1f%lld\x1f%lld\x1f", s.preambles, s.headers, s.good, s.bad);
    std::string o = b;
    {
        const std::lock_guard<std::mutex> l(mtx_);
        o += notes_;
        notes_.clear();
    }
    for (const Packet& p : take()) {
        snprintf(b, sizeof b, "\x1e%lld\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f%.1f\x1f%.0f\x1f", (long long)p.set.hz, p.set.bw, p.set.sf, p.cr, p.sync, p.crc, p.snrDb, p.offsetHz);
        o += b;
        for (uint8_t v : p.data) { snprintf(b, sizeof b, "%02x", v); o += b; }
    }
    return o;
}
