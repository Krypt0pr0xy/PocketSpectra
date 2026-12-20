// SPDX-License-Identifier: GPL-2.0-or-later
// Wireless M-Bus recogniser, see wmbus.h.
#include "wmbus.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {
constexpr float kCutoff = 120000.f;  // channel filter: +-50 kHz shift, 100 kchip/s, offset of the meter (best of 90-180 kHz on a recording and the test table)

// 3-of-6 code of mode T (EN 13757-4 table, as rtl_433 m_bus.c): 6 chips -> nibble, 0xFF invalid
struct Table3of6 {
    uint8_t v[64];
    Table3of6() {
        static const uint8_t code[16] = {22, 13, 14, 11, 28, 25, 26, 19, 44, 37, 38, 35, 52, 49, 50, 41};
        std::fill(v, v + 64, 0xFF);
        for (int i = 0; i < 16; i++) v[code[i]] = (uint8_t)i;
    }
};
const Table3of6 k3of6;

// CRC of EN 13757-4: polynomial 0x3D65, start 0, MSB first, inverted; sent high octet first
bool crcOk(const uint8_t* b, int n) {
    uint16_t crc = 0;
    for (int i = 0; i < n; i++) {
        crc ^= (uint16_t)(b[i] << 8);
        for (int k = 0; k < 8; k++) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x3D65) : (uint16_t)(crc << 1);
    }
    crc = (uint16_t)~crc;
    return b[n] == (crc >> 8) && b[n + 1] == (crc & 0xFF);
}

// the last 16 chips of the preamble and the sync word 0000111101
constexpr uint32_t kSyncMask = (1u << 26) - 1;
constexpr uint32_t kSync = (0x5555u << 10) | 0x03Du;
}  // namespace

WmbusRx::WmbusRx() {
    nco_.setFreq(-(double)kOffsetHz, kInputRate);
    dec_.init(kDecim, kTaps, kCutoff, (float)kInputRate);
    h_ = dsp::lowpass(kTaps, kCutoff, (float)kInputRate);
    snrCorr_ = 10 * std::log10(noiseBandwidth() / 200000.0);  // S/N in the filter -> S/N in 200 kHz
    blocks_.assign(kNoiseBlocks, 0.f);
    reset();
}

double WmbusRx::noiseBandwidth() const {
    double s = 0, s2 = 0;
    for (float h : h_) { s += h; s2 += (double)h * h; }
    return kInputRate * s2 / (s * s);
}

void WmbusRx::reset() {
    // the raw samples of the last block too
    std::fill(conv_.begin(), conv_.end(), cf(0, 0));
    std::fill(mix_.begin(), mix_.end(), cf(0, 0));
    std::fill(base_.begin(), base_.end(), cf(0, 0));
    dec_.reset();
    last_ = cf(0, 0);
    std::fill(d_, d_ + kSpc, 0.f);
    y_ = yPrev_ = 0;
    std::fill(dRing_, dRing_ + kDcLen, 0.f);
    std::fill(pRing_, pRing_ + kDcLen, 0.f);
    std::fill(gRing_, gRing_ + kGateLen, 0.f);
    sumDp_ = sumP_ = sumGate_ = 0;
    std::fill(hunt_, hunt_ + kSearchers, 0u);
    for (int i = 0; i < kSearchers; i++) hclk_[i] = Clock{(double)i * kSpc / kSearchers, (double)kSpc};
    for (auto& r : rd_) {
        std::memset(r.buf, 0, sizeof r.buf);
        r = Reader();
    }
    blockSum_ = 0;
    blockN_ = 0;
    std::fill(blocks_.begin(), blocks_.end(), 0.f);
    blockPos_ = blocksFilled_ = 0;
    noise_ = 0;
    n_ = 0;
    huntHits_ = 0;
    pend_ = Event();
    goods_.clear();
    st_ = Stats();
    publish();
}

void WmbusRx::onSamples(const uint8_t* cu8, size_t nBytes) {
    const size_t n = nBytes / 2;
    if (conv_.size() < n) conv_.resize(n);
    cu8ToComplex(cu8, conv_.data(), n);
    process(conv_.data(), n);
}

void WmbusRx::process(const cf* x, size_t n) {
    if (mix_.size() < n) {
        mix_.resize(n);
        base_.resize(n / kDecim + 16);
    }
    for (size_t i = 0; i < n; i++) {
        const cf v = x[i];
        mix_[i] = (std::isfinite(v.real()) && std::isfinite(v.imag())) ? v : cf(0, 0);
    }
    nco_.mix(mix_.data(), n);
    const size_t m = dec_.process(mix_.data(), n, base_.data());
    for (size_t i = 0; i < m; i++) inner(base_[i]);
    publish();
}

void WmbusRx::inner(cf z) {
    const long long n = n_++;
    const float p = std::norm(z);
    // noise floor: the lowest 2 ms mean of the last 256 ms (a telegram lasts a few ms)
    blockSum_ += p;
    if (++blockN_ == kNoiseBlock) {
        blocks_[(size_t)blockPos_] = (float)(blockSum_ / kNoiseBlock);
        blockPos_ = (blockPos_ + 1) % kNoiseBlocks;
        blocksFilled_ = std::min(blocksFilled_ + 1, kNoiseBlocks);
        noise_ = *std::min_element(blocks_.begin(), blocks_.begin() + blocksFilled_);
        blockSum_ = 0;
        blockN_ = 0;
    }
    // FM discriminator, summed over one chip
    const cf c = z * std::conj(last_);
    last_ = z;
    const float d = dsp::fastAtan2(c.imag(), c.real());
    const int k = (int)(n % kSpc);
    yPrev_ = y_;
    y_ += d - d_[k];
    d_[k] = d;
    // threshold: the carrier offset, as the power-weighted mean of the discriminator over 32 chips
    const int r = (int)(n % kDcLen);
    sumDp_ += (double)d * p - (double)dRing_[r] * pRing_[r];
    sumP_ += (double)p - pRing_[r];
    dRing_[r] = d;
    pRing_[r] = p;
    const int g = (int)(n % kGateLen);
    sumGate_ += (double)p - gRing_[g];
    gRing_[g] = p;
    if ((n & 0xFFFF) == 0) {  // running sums: rounding drift
        sumDp_ = sumP_ = sumGate_ = 0;
        for (int i = 0; i < kDcLen; i++) { sumDp_ += (double)dRing_[i] * pRing_[i]; sumP_ += pRing_[i]; }
        for (int i = 0; i < kGateLen; i++) sumGate_ += gRing_[i];
    }
    // the frame readers on their own clocks
    for (auto& rd : rd_)
        if (rd.active) readerSample(rd, n, yPrev_, y_);
    // sync search: each searcher samples the chip sum on its own clock
    const float dc = sumP_ > 0 ? (float)(kSpc * sumDp_ / sumP_) : 0.f;
    for (int i = 0; i < kSearchers; i++) {
        Clock& ck = hclk_[i];
        while (ck.ts <= (double)n) {
            const float y = (float)(yPrev_ + (ck.ts - (double)(n - 1)) * (y_ - yPrev_));
            ck.ts += ck.period;
            uint32_t& h = hunt_[i];
            h = ((h << 1) | (y > dc ? 1u : 0u)) & kSyncMask;
            const bool hit = h == kSync || h == (~kSync & kSyncMask);
            if (hit) huntHits_++;
            if (hit && !rd_[i].active && n >= kGateLen && noise_ > 0 && sumGate_ / kGateLen > 2.0 * noise_) {
                Reader& rr = rd_[i];
                rr.active = true;
                rr.inv = h != kSync;
                rr.dc = dc;
                rr.clk = ck;
                rr.syncAt = n;
                rr.chips = 0;
                rr.word = 0;
                rr.mode = -1;
                rr.format = 0;
                rr.need = 0;
                rr.octets = 0;
                rr.lengthOk = rr.bad3of6 = false;
                rr.pwr = 0;
                rr.pwrN = 0;
                h = 0;
            }
        }
        ck.track(n, yPrev_ - dc, y_ - dc);
    }
    if (pend_.valid && n - pend_.syncAt > 6000) commit();  // the longest first block: 128 octets of C1
}

void WmbusRx::Clock::track(long long n, float a, float b) {
    // the chip sum crosses the threshold half a chip before a sampling instant
    if ((a > 0) == (b > 0) || a == b) return;
    const double tc = (double)(n - 1) + a / (a - b);
    double e = tc - (ts - 0.5 * period);
    while (e > 0.5 * period) e -= period;
    while (e < -0.5 * period) e += period;
    ts += 0.2 * e;
    // the period follows a chip rate off by up to 12 %, and drifts back to 100 kchip/s
    period = std::clamp(period + 0.01 * e - 0.002 * (period - kSpc), kSpc * 0.88, kSpc * 1.12);
}

void WmbusRx::readerSample(Reader& r, long long n, float y0, float y1) {
    r.pwr += std::norm(last_);
    r.pwrN++;
    // chips due in (n-1, n]: y between its two samples
    while (r.active && r.clk.ts <= (double)n) {
        const double f = r.clk.ts - (double)(n - 1);
        const float y = (float)(y0 + f * (y1 - y0));
        r.clk.ts += r.clk.period;
        chip(r, ((y > r.dc) != r.inv) ? 1 : 0);
    }
    if (r.active) r.clk.track(n, y0 - r.dc, y1 - r.dc);
}

void WmbusRx::chip(Reader& r, int c) {
    r.word = (r.word << 1) | (uint32_t)c;
    r.chips++;
    if (r.mode < 0) {
        if (r.chips < 16) return;
        const uint32_t w = r.word & 0xFFFF;
        if (w == 0x54CD || w == 0x543D) {  // mode C, frame format A or B
            r.mode = ModeC;
            r.format = w == 0x54CD ? 0 : 1;
            r.chips = 0;
            return;
        }
        r.mode = ModeT;  // the 16 chips are the start of the 3-of-6 coded telegram
        r.chips = 16;
    }
    if (r.mode == ModeT) {
        if (r.chips % 12 == 4 && r.chips >= 16) {
            // an octet is complete 12 chips after its start; with the 16 chips above the first
            // ends at chip 12, so the octets end at chips 12, 24 ... (checked at 16, 28 ...: the
            // word holds the last 16 chips, the octet in its top 12)
            const uint32_t o = (r.word >> 4) & 0xFFF;
            const uint8_t hi = k3of6.v[(o >> 6) & 63], lo = k3of6.v[o & 63];
            if (hi == 0xFF || lo == 0xFF) r.bad3of6 = true;
            if (r.octets == 0) {
                if (r.bad3of6) { finish(r, false, false); return; }
                const int L = (hi << 4) | lo;
                if (L < 9) { finish(r, false, false); return; }
                r.lengthOk = true;
                r.need = 12;
            }
            r.buf[r.octets++] = (uint8_t)(((hi & 15) << 4) | (lo & 15));
            if (r.octets == r.need) finish(r, true, !r.bad3of6 && crcOk(r.buf, 10));
        }
        return;
    }
    // mode C: NRZ octets
    if (r.chips % 8) return;
    const uint8_t o = (uint8_t)(r.word & 0xFF);
    if (r.octets == 0) {
        const int L = o;
        if (r.format == 0) {
            if (L < 9) { finish(r, false, false); return; }
            r.need = 12;
        } else {
            if (L < 12) { finish(r, false, false); return; }
            r.need = std::min(L + 1, 128);
        }
        r.lengthOk = true;
    }
    r.buf[r.octets++] = o;
    if (r.octets == r.need) {
        const int L = r.buf[0];
        finish(r, true, r.format == 0 ? crcOk(r.buf, 10) : crcOk(r.buf, std::min(L - 1, 126)));
    }
}

void WmbusRx::finish(Reader& r, bool synced, bool good) {
    std::memset(r.buf, 0, sizeof r.buf);  // the telegram's octets are not kept
    r.word = 0;
    r.octets = 0;
    r.active = false;
    if (!synced) return;
    Event e;
    e.valid = true;
    e.syncAt = r.syncAt;
    e.good = good;
    e.mode = r.mode;
    if (r.pwrN > 0 && noise_ > 0) {
        const double s = r.pwr / (double)r.pwrN / noise_ - 1.0;
        e.snr = (float)(10 * std::log10(std::max(s, 1e-3)) + snrCorr_);
    }
    // copies of one telegram from the neighbouring phases: one telegram
    if (pend_.valid && std::llabs(e.syncAt - pend_.syncAt) <= 6) {
        if (e.good && !pend_.good) pend_ = e;
        return;
    }
    if (pend_.valid) commit();
    pend_ = e;
}

void WmbusRx::commit() {
    const Event e = pend_;
    pend_ = Event();
    if (!e.valid) return;
    st_.synced++;
    if (!e.good) return;
    st_.good++;
    (e.mode == ModeC ? st_.modeC : st_.modeT)++;
    goods_.push_back(e.syncAt);
    if (std::isfinite(e.snr)) {
        st_.snrDb = e.snr;
        st_.minSnrDb = std::isfinite(st_.minSnrDb) ? std::min(st_.minSnrDb, e.snr) : e.snr;
        st_.maxSnrDb = std::isfinite(st_.maxSnrDb) ? std::max(st_.maxSnrDb, e.snr) : e.snr;
    }
}

void WmbusRx::publish() {
    const long long window = (long long)kRecentMs * kInnerRate / 1000;
    while (!goods_.empty() && n_ - goods_.front() > window) goods_.pop_front();
    const int recent = (int)goods_.size();
    st_.recognised = recent >= 1;
    const long long span = std::min(window, std::max<long long>(n_, kInnerRate));
    st_.perSecond = (float)recent * kInnerRate / (float)span;
    std::lock_guard<std::mutex> l(mtx_);
    pub_ = st_;
    lastFeed_ = std::chrono::steady_clock::now();
}

WmbusRx::Stats WmbusRx::stats() const {
    std::lock_guard<std::mutex> l(mtx_);
    Stats s = pub_;
    if (std::chrono::steady_clock::now() - lastFeed_ > std::chrono::milliseconds(kStallMs)) s.recognised = false;
    return s;
}

bool WmbusRx::readersClear() const {
    for (const auto& r : rd_) {
        if (r.active || r.word != 0 || r.octets != 0) return false;
        for (uint8_t b : r.buf)
            if (b) return false;
    }
    return true;
}

std::string WmbusRx::record(const Stats& s) {
    char snr[3][16];
    const float v[3] = {s.snrDb, s.minSnrDb, s.maxSnrDb};
    for (int i = 0; i < 3; i++) {
        if (std::isfinite(v[i])) snprintf(snr[i], sizeof snr[i], "%.1f", v[i]);
        else snprintf(snr[i], sizeof snr[i], "-");
    }
    char b[256];
    snprintf(b, sizeof b, "%d\x1f%lld\x1f%lld\x1f%lld\x1f%lld\x1f%.3f\x1f%s\x1f%s\x1f%s", s.recognised ? 1 : 0, s.synced, s.good, s.modeT, s.modeC,
             s.perSecond, snr[0], snr[1], snr[2]);
    return b;
}
