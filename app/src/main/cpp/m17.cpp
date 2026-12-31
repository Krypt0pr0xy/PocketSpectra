// SPDX-License-Identifier: GPL-2.0-or-later
// M17 decoder, see m17.h.
#include "m17.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>

namespace {
constexpr int kSps = M17Decoder::kSps;
constexpr int kFrame = 192 * kSps;     // samples from one sync to the next
constexpr int kPayload = 184;          // symbols after the sync
constexpr int kFirSpan = 4, kFirDelay = kFirSpan * kSps, kFirTaps = 2 * kFirDelay + 1;
constexpr float kAcquire = 0.75f;      // normalised sync correlation to look at a place
constexpr int kMaxMisses = 5;          // frames in a row lost: the transmission is over (200 ms)

// root raised cosine of roll-off a, t in symbols
double rrc(double t, double a) {
    const double pi = 3.14159265358979323846;
    if (std::fabs(t) < 1e-9) return 1 - a + 4 * a / pi;
    if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-9) return a / std::sqrt(2.0) * ((1 + 2 / pi) * std::sin(pi / (4 * a)) + (1 - 2 / pi) * std::cos(pi / (4 * a)));
    return (std::sin(pi * t * (1 - a)) + 4 * a * t * std::cos(pi * t * (1 + a))) / (pi * t * (1 - 16 * a * a * t * t));
}

// symbol of the dibit (MSB first): 01 +3, 00 +1, 10 -1, 11 -3 (specification table 1)
int syncSymbol(uint16_t w, int k) {
    static const int lv[4] = {1, 3, -1, -3};
    return lv[(w >> (14 - 2 * k)) & 3];
}

// puncturing: P1 = 1 followed by 15 times [1 0 1 1] (61 entries), P2 = eleven 1 and a 0
bool keepP1(int i) { int p = i % 61; return p == 0 || ((p - 1) % 4) != 1; }
bool keepP2(int i) { return i % 12 != 11; }

// convolutional code K=5: state = the last four input bits, newest in bit 3
inline int g1(int u, int st) { return u ^ ((st >> 1) & 1) ^ (st & 1); }                    // 1 + D^3 + D^4
inline int g2(int u, int st) { return u ^ ((st >> 3) & 1) ^ ((st >> 2) & 1) ^ (st & 1); }  // 1 + D + D^2 + D^4

// Soft Viterbi over n input bits (the last four are the flush zeros). soft: 2n values in [0, 1],
// 1 = surely a 1, 0.5 = punctured. out: n - 4 bits. Returns the path metric.
float viterbi(const float* soft, int n, uint8_t* out) {
    std::vector<uint8_t> dec((size_t)n * 16);
    float m[16], nm[16];
    for (int s = 0; s < 16; s++) m[s] = s ? 1e9f : 0.f;
    for (int t = 0; t < n; t++) {
        const float a = soft[2 * t], b = soft[2 * t + 1];
        for (int ns = 0; ns < 16; ns++) {
            int u = ns >> 3;
            float best = 1e30f;
            int bestX = 0;
            for (int x = 0; x < 2; x++) {
                int ps = ((ns & 7) << 1) | x;
                float c = m[ps] + std::fabs(a - (float)g1(u, ps)) + std::fabs(b - (float)g2(u, ps));
                if (c < best) { best = c; bestX = x; }
            }
            nm[ns] = best;
            dec[(size_t)t * 16 + (size_t)ns] = (uint8_t)bestX;
        }
        memcpy(m, nm, sizeof m);
    }
    int s = 0;  // flushed: ends in state 0
    for (int t = n - 1; t >= 0; t--) {
        if (t < n - 4) out[t] = (uint8_t)(s >> 3);
        s = ((s & 7) << 1) | dec[(size_t)t * 16 + (size_t)s];
    }
    return m[0];
}

// encoder for the re-encoding check: n bits (with flush) -> 2n
void convEncode(const uint8_t* in, int n, uint8_t* out) {
    int st = 0;
    for (int t = 0; t < n; t++) {
        int u = in[t];
        out[2 * t] = (uint8_t)g1(u, st);
        out[2 * t + 1] = (uint8_t)g2(u, st);
        st = (u << 3) | (st >> 1);
    }
}

// type 3 soft bits -> decoded bits; returns the bits the decision differs from the hard input
int decodeConv(const float* t3, int n3, int nIn, bool p1, uint8_t* out) {
    std::vector<float> soft((size_t)nIn * 2);
    for (int i = 0, k = 0; i < 2 * nIn; i++) soft[(size_t)i] = (p1 ? keepP1(i) : keepP2(i)) && k < n3 ? t3[k++] : 0.5f;
    std::vector<uint8_t> bits((size_t)nIn, 0), enc((size_t)nIn * 2);
    viterbi(soft.data(), nIn, bits.data());
    memcpy(out, bits.data(), (size_t)nIn - 4);
    convEncode(bits.data(), nIn, enc.data());
    int diff = 0;
    for (int i = 0, k = 0; i < 2 * nIn && k < n3; i++) {
        if (!(p1 ? keepP1(i) : keepP2(i))) continue;
        diff += (t3[k++] > 0.5f) != (enc[(size_t)i] != 0);
    }
    return diff;
}

std::array<uint32_t, 4096> makeGolay() {
    std::array<uint32_t, 4096> t{};
    for (uint32_t d = 0; d < 4096; d++) t[d] = M17Decoder::golayEncode((uint16_t)d);
    return t;
}
const std::array<uint32_t, 4096>& golayTable() {
    static const std::array<uint32_t, 4096> t = makeGolay();
    return t;
}

int popcount32(uint32_t x) {
    int c = 0;
    for (; x; x &= x - 1) c++;
    return c;
}
}  // namespace

// specification appendix "Randomizer Sequence"
const uint8_t M17Decoder::kRandomizer[46] = {
    0xD6, 0xB5, 0xE2, 0x30, 0x82, 0xFF, 0x84, 0x62, 0xBA, 0x4E, 0x96, 0x90, 0xD8, 0x98, 0xDD, 0x5D,
    0x0C, 0xC8, 0x52, 0x43, 0x91, 0x1D, 0xF8, 0x6E, 0x68, 0x2F, 0x35, 0xDA, 0x14, 0xEA, 0xCD, 0x76,
    0x19, 0x8D, 0xD5, 0x80, 0xD1, 0x33, 0x87, 0x13, 0x57, 0x18, 0x2D, 0x29, 0x78, 0xC3};

// x^16 + x^14 + x^12 + x^11 + x^8 + x^5 + x^4 + x^2 + 1, start 0xFFFF, MSB first, no reflection
uint16_t M17Decoder::crc16(const uint8_t* d, size_t n) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < n; i++)
        for (int b = 7; b >= 0; b--) {
            bool fb = ((c >> 15) & 1) != ((d[i] >> b) & 1);
            c = (uint16_t)(c << 1);
            if (fb) c ^= 0x5935;
        }
    return c;
}

std::string M17Decoder::callsign(const uint8_t a[6]) {
    uint64_t v = 0;
    for (int i = 0; i < 6; i++) v = v << 8 | a[i];
    static const char kAlpha[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";
    const uint64_t k40p8 = 6553600000000ULL, k40p9 = 262144000000000ULL;  // 40^8, 40^9
    auto base40 = [&](uint64_t x) {
        std::string s;
        for (; x; x /= 40) s += kAlpha[x % 40];
        return s;
    };
    if (v == 0xFFFFFFFFFFFFULL) return "@ALL";       // broadcast
    if (v == 0) return "";                             // reserved
    if (v < k40p9) return base40(v);
    if (v < k40p9 + k40p8) return "#" + base40(v - k40p9);  // extended range as libm17 uses it
    char hex[24];
    snprintf(hex, sizeof hex, "%012llX", (unsigned long long)v);
    return hex;
}

// extended Golay (24,12), generator 0xC75: P of the specification, row 1 = data bit 11
uint32_t M17Decoder::golayEncode(uint16_t d) {
    static const uint16_t kP[12] = {0xC75, 0x63B, 0xF68, 0x7B4, 0x3DA, 0xD99, 0x6CD, 0x367, 0xDC6, 0xA97, 0x93E, 0x8EB};
    uint16_t p = 0;
    for (int i = 0; i < 12; i++)
        if ((d >> (11 - i)) & 1) p ^= kP[i];
    return (uint32_t)(d & 0xFFF) << 12 | p;
}

int M17Decoder::golayDecode(uint32_t rx, uint16_t* d) {
    const auto& t = golayTable();
    for (uint32_t i = 0; i < 4096; i++) {
        int e = popcount32((rx ^ t[i]) & 0xFFFFFF);
        if (e <= 3) {  // minimum distance 8: within 3 the code word is the only one
            *d = (uint16_t)i;
            return e;
        }
    }
    return -1;
}

int M17Decoder::interleave(int i) { return (int)((45L * i + 92L * i * i) % 368); }

M17Decoder::M17Decoder() { reset(); }

void M17Decoder::reset() {
    syncDc_.store(0, std::memory_order_relaxed);
    fir_.resize(kFirTaps);
    double sum = 0;
    for (int n = 0; n < kFirTaps; n++) sum += rrc((double)(n - kFirDelay) / kSps, 0.5);
    for (int n = 0; n < kFirTaps; n++) fir_[(size_t)n] = (float)(rrc((double)(n - kFirDelay) / kSps, 0.5) / sum);
    raw_.assign(128, 0.f);
    hist_.assign(kHist, 0.f);
    head_ = 0;
    pending_.clear();
    bestEnd_ = -1;
    bestCorr_ = 0;
    locked_ = probation_ = inCall_ = false;
    misses_ = 0;
    golayTable();
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
}

void M17Decoder::retuned(int64_t hz) {
    if (std::llabs(hz - tunedHz_) < kChannelHz / 2) return;  // fine tuning: still the same channel
    tunedHz_ = hz;
    endCall();
    // the frames of the old channel still waiting and its best sync so far are not read on the new one
    pending_.clear();
    bestEnd_ = -1;
    bestCorr_ = 0;
}

std::vector<M17Decoder::Event> M17Decoder::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Event> r;
    r.swap(out_);
    return r;
}

void M17Decoder::emit(Event::Kind k) {
    call_.kind = k;
    std::lock_guard<std::mutex> l(mtx_);
    if (out_.size() >= 256) out_.erase(out_.begin());  // nobody polling must not grow it without end
    out_.push_back(call_);
}

float M17Decoder::at(double pos) const {
    double f = std::floor(pos);
    int64_t i = (int64_t)f;
    float w = (float)(pos - f);
    return h(i) * (1 - w) + h(i + 1) * w;
}

// Pearson correlation of the 8 symbols ending at `end` with the sync word (+1 = as sent, -1 =
// inverted): independent of DC offset and level.
float M17Decoder::corr(int64_t end, uint16_t sync) const {
    float s[8], ms = 0, mp = 0;
    for (int k = 0; k < 8; k++) { s[k] = h(end - (7 - k) * kSps); ms += s[k]; mp += (float)syncSymbol(sync, k); }
    ms /= 8;
    mp /= 8;
    float c = 0, vs = 0, vp = 0;
    for (int k = 0; k < 8; k++) {
        float p = (float)syncSymbol(sync, k) - mp, x = s[k] - ms;
        c += p * x;
        vs += x * x;
        vp += p * p;
    }
    return vs > 1e-12f ? c / std::sqrt(vs * vp) : 0.f;
}

// line fit through the sync symbols: level of +3 and DC; each symbol must sit near its level
bool M17Decoder::fit(int64_t se, float mu, uint16_t sync, float* dc, float* level) const {
    float sp = 0, ss = 0, spp = 0, sps = 0, s[8], p[8];
    for (int k = 0; k < 8; k++) {
        p[k] = (float)syncSymbol(sync, k) / 3;
        s[k] = at((double)se + mu - (7 - k) * kSps);
        sp += p[k]; ss += s[k]; spp += p[k] * p[k]; sps += p[k] * s[k];
    }
    float L = (sps - sp * ss / 8) / (spp - sp * sp / 8);
    if (!(L > 1e-6f)) return false;
    float d = (ss - L * sp) / 8;
    for (int k = 0; k < 8; k++)
        if (std::fabs(s[k] - d - L * p[k]) > 0.6f * L) return false;
    *dc = d;
    *level = L;
    return true;
}

void M17Decoder::feed(const float* x, size_t n) {
    for (size_t i = 0; i < n; i++) {
        raw_[(size_t)(head_ & 127)] = x[i];
        float y = 0;
        for (int k = 0; k < kFirTaps; k++) y += fir_[(size_t)k] * raw_[(size_t)((head_ - k) & 127)];
        hist_[(size_t)(head_ & (kHist - 1))] = y;
        const int64_t end = head_++;
        if (end < 8 * kSps + 2) continue;
        // the expected sync of a followed transmission: best place within +-4 samples
        if (locked_ && end == nextSe_ + 4) {
            const uint16_t want = inv_ ? kSyncLsf : kSyncStream;  // stream sync as received
            int64_t best = nextSe_;
            float bc = -2;
            for (int64_t e = nextSe_ - 4; e <= nextSe_ + 4; e++) {
                float c = corr(e, want);
                if (c > bc) { bc = c; best = e; }
            }
            float eot = inv_ ? -corr(nextSe_, kEot) : corr(nextSe_, kEot);
            if (eot > 0.8f && eot > bc) {
                if (trace_) { Trace t{Trace::Eot, nextSe_}; t.inverted = inv_; trace_(t); }
                endCall();
            } else {
                Pending p{best, 0.f, dc_, level_, false, true};
                if (bc > 0.5f) {
                    float cm = corr(best - 1, want), cp = corr(best + 1, want), den = cm - 2 * bc + cp;
                    p.mu = std::fabs(den) > 1e-9f ? std::clamp(0.5f * (cm - cp) / den, -0.5f, 0.5f) : 0.f;
                    float d, L;
                    if (fit(best, p.mu, want, &d, &L) && L > 0.5f * level_ && L < 2 * level_) { p.dc = d; p.level = L; }
                } else {
                    p.se = nextSe_;
                    p.mu = nextMu_;
                }
                nextSe_ = p.se + kFrame;
                nextMu_ = p.mu;
                pending_.push_back(p);
            }
        }
        // search for sync words anywhere (start of a transmission, late entry)
        float c = corr(end, kSyncLsf);
        if (std::fabs(c) >= kAcquire && std::fabs(c) > bestCorr_) {
            bestCorr_ = std::fabs(c);
            bestEnd_ = end;
            bestPos_ = c > 0;
        }
        if (bestEnd_ >= 0 && end - bestEnd_ > 3) {
            candidate(bestEnd_);
            bestEnd_ = -1;
            bestCorr_ = 0;
        }
        for (size_t p = 0; p < pending_.size();) {
            if (pending_[p].se + (int64_t)kPayload * kSps + 2 <= end) {
                Pending q = pending_[p];
                pending_.erase(pending_.begin() + (std::ptrdiff_t)p);
                process(q);
            } else {
                p++;
            }
        }
    }
}

// A place where the sync word (or its inverse) correlates: timing by a parabola, levels by the fit.
void M17Decoder::candidate(int64_t se) {
    // the frame of a followed transmission (taken by the locked search)
    if (locked_ && (std::llabs(se - nextSe_) < 3 * kSps || std::llabs(se - (nextSe_ - kFrame)) < 3 * kSps)) return;
    const uint16_t sync = bestPos_ ? kSyncLsf : kSyncStream;
    float c0 = corr(se, sync), cm = corr(se - 1, sync), cp = corr(se + 1, sync), den = cm - 2 * c0 + cp;
    float mu = std::fabs(den) > 1e-9f ? std::clamp(0.5f * (cm - cp) / den, -0.5f, 0.5f) : 0.f;
    float dc, L;
    if (!fit(se, mu, sync, &dc, &L)) return;
    if (pending_.size() >= 16) return;  // noise storm: no more work queued
    pending_.push_back({se, mu, dc, L, bestPos_, false});
}

// 184 payload symbols in symbol units (+-1, +-3) as received (not yet inverted). The sync gives
// a first DC and level; a fit over the sync and the sliced payload symbols refines them.
void M17Decoder::symbols(const Pending& p, float v[184]) const {
    float x[192], q[192];
    for (int k = 0; k < 192; k++) x[k] = at((double)p.se + p.mu + (double)(k - 7) * kSps);
    float dc = p.dc, L = p.level;
    for (int it = 0; it < 2; it++) {
        double sq = 0, sx = 0, sqq = 0, sqx = 0;
        for (int k = 0; k < 192; k++) {
            float u = 3 * (x[k] - dc) / L;
            q[k] = u > 2 ? 3.f : u > 0 ? 1.f : u > -2 ? -1.f : -3.f;
            sq += q[k]; sx += x[k]; sqq += q[k] * q[k]; sqx += q[k] * x[k];
        }
        double den = 192 * sqq - sq * sq;
        if (den < 1e-9) break;
        double a = (192 * sqx - sq * sx) / den;  // level of one symbol step
        double b = (sx - a * sq) / 192;
        if (!(a * 3 > 0.5 * L && a * 3 < 2 * L)) break;
        L = (float)(3 * a);
        dc = (float)b;
    }
    for (int k = 0; k < 184; k++) v[k] = 3 * (x[k + 8] - dc) / L;
}

namespace {
// symbols -> soft bits, randomizer removed, de-interleaved (type 3 bits, 1 = surely a one)
void softBits(const float v[184], bool inv, float t3[368]) {
    float t4[368];
    for (int k = 0; k < 184; k++) {
        float s = inv ? -v[k] : v[k];
        t4[2 * k] = std::clamp(0.5f - s / 2, 0.f, 1.f);                  // MSB: 1 for -1, -3
        t4[2 * k + 1] = std::clamp(std::fabs(s) / 2 - 0.5f, 0.f, 1.f);   // LSB: 1 for +3, -3
    }
    for (int i = 0; i < 368; i++)
        if ((M17Decoder::kRandomizer[i / 8] >> (7 - i % 8)) & 1) t4[i] = 1 - t4[i];
    for (int i = 0; i < 368; i++) t3[i] = t4[M17Decoder::interleave(i)];
}

void packBits(const uint8_t* bits, int n, uint8_t* bytes) {
    memset(bytes, 0, (size_t)(n + 7) / 8);
    for (int i = 0; i < n; i++) bytes[i / 8] |= (uint8_t)(bits[i] << (7 - i % 8));
}
}  // namespace

// The LSF follows the preamble (40 ms of +3, -3, the last one opposite to the first sync
// symbol). Its last 16 symbols must be there: a CRC alone would let one in 65536 places of noise
// or payload that correlate like a sync through as an LSF.
bool M17Decoder::preamble(const Pending& p) const {
    const float first = p.lsfLike ? 1.f : -1.f;  // first sync symbol as received
    float s[16], q[16], ms = 0, mq = 0;
    for (int j = 1; j <= 16; j++) {
        s[j - 1] = at((double)p.se + p.mu - (double)(7 + j) * kSps);
        q[j - 1] = (j & 1) ? -first : first;
        ms += s[j - 1];
        mq += q[j - 1];
    }
    ms /= 16;
    mq /= 16;
    float c = 0, vs = 0, vq = 0;
    for (int k = 0; k < 16; k++) {
        c += (s[k] - ms) * (q[k] - mq);
        vs += (s[k] - ms) * (s[k] - ms);
        vq += (q[k] - mq) * (q[k] - mq);
    }
    return vs > 1e-12f && c / std::sqrt(vs * vq) > 0.6f;
}

bool M17Decoder::tryLsf(const float v[184], const Pending& p, bool inv) {
    float t3[368];
    softBits(v, inv, t3);
    uint8_t bits[240], lsf[30];
    int fixed = decodeConv(t3, 368, 244, true, bits);
    packBits(bits, 240, lsf);
    bool ok = crc16(lsf, 30) == 0 && fixed <= 50;
    if (trace_) {
        Trace t{Trace::Lsf, p.se};
        t.inverted = inv;
        t.crcOk = ok;
        t.convFixed = fixed;
        memcpy(t.data, lsf, 30);
        trace_(t);
    }
    if (!ok) return false;
    syncs_++;
    syncDc_.store(p.dc, std::memory_order_relaxed);
    const bool stream = lsf[13] & 1;
    // a new transmission: the one followed so far is over, its frames still queued are not read
    if (inCall_) endCall();
    pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [](const Pending& q) { return q.locked; }), pending_.end());
    inv_ = inv;
    lichMask_ = 0;
    startCall(false);
    haveLsf(lsf);
    inCall_ = true;
    emit(Event::Start);
    if (!stream) {  // packet: who sends to whom; the packet frames are not read
        call_.packet = true;
        endCall();
        return true;
    }
    locked_ = true;
    probation_ = false;
    misses_ = 0;
    expFn_ = 0;
    nextSe_ = p.se + kFrame;
    nextMu_ = p.mu;
    dc_ = p.dc;
    level_ = p.level;
    return true;
}

// LSF contents (CRC checked): addresses, TYPE, META
void M17Decoder::haveLsf(const uint8_t lsf[30]) {
    Event before = call_;
    call_.lsf = true;
    call_.dst = callsign(lsf);
    call_.src = callsign(lsf + 6);
    type_ = (uint16_t)(lsf[12] << 8 | lsf[13]);
    haveType_ = true;
    call_.packet = !(type_ & 1);
    call_.dataType = call_.packet ? -1 : (type_ >> 1) & 3;
    const int enc = (type_ >> 3) & 3, sub = (type_ >> 5) & 3;
    call_.encrypted = !call_.packet && enc != 0;
    call_.can = (type_ >> 7) & 0xF;
    call_.isSigned = !call_.packet && ((type_ >> 11) & 1);
    const uint8_t* meta = lsf + 14;
    if (enc == 0 && sub == 0 && meta[0] != 0) {
        // text: control byte = blocks of the message (high nibble) | this block (low nibble)
        int blk = meta[0] & 0xF;
        int idx = blk == 1 ? 0 : blk == 2 ? 1 : blk == 4 ? 2 : blk == 8 ? 3 : -1;
        if (idx >= 0) {
            memcpy(text_[idx], meta + 1, 13);
            textHave_ |= (unsigned)blk;
            textNeed_ = meta[0] >> 4;
        }
        if (textNeed_ && (textHave_ & textNeed_) == textNeed_) {
            std::string s;
            for (int b = 0; b < 4; b++)
                if (textNeed_ & (1u << b)) s.append((const char*)text_[b], 13);
            s = s.substr(0, s.find('\0'));
            while (!s.empty() && s.back() == ' ') s.pop_back();
            call_.text = s;
        }
    } else if (enc == 0 && sub == 1) {
        // GNSS: validity bit 8 = latitude/longitude, 24-bit two's complement fractions of 90/180 degrees
        if (meta[1] & 0x80) {
            auto s24 = [](const uint8_t* b) { int32_t v = (int32_t)((uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8) >> 8; return v; };
            call_.position = true;
            call_.latitude = s24(meta + 3) * 90.0 / 8388607.0;
            call_.longitude = s24(meta + 6) * 180.0 / 8388607.0;
        }
    } else if (enc == 0 && sub == 2) {
        // extended callsign data: originator, reflector (zeros = unused)
        call_.originator = callsign(meta);
        call_.reflector = callsign(meta + 6);
    }
    memcpy(lastLsf_, lsf, 30);
    bool changed = before.src != call_.src || before.dst != call_.dst || before.text != call_.text || before.position != call_.position ||
                   before.latitude != call_.latitude || before.longitude != call_.longitude || before.originator != call_.originator ||
                   before.reflector != call_.reflector || before.dataType != call_.dataType || before.encrypted != call_.encrypted ||
                   before.can != call_.can || before.lsf != call_.lsf;
    if (inCall_ && changed) emit(Event::Update);
}

int M17Decoder::tryStream(const float v[184], const Pending& p, bool inv, Trace& t) {
    float t3[368];
    softBits(v, inv, t3);
    // LICH: the first 96 type 2 bits, four Golay words
    uint8_t lich[6] = {};
    int gFix = 0, gMax = 0;
    bool gOk = true;
    for (int w = 0; w < 4; w++) {
        uint32_t r = 0;
        for (int b = 0; b < 24; b++) r = r << 1 | (t3[w * 24 + b] > 0.5f ? 1u : 0u);
        uint16_t d;
        int e = golayDecode(r, &d);
        if (e < 0) { gOk = false; continue; }
        gFix += e;
        gMax = std::max(gMax, e);
        for (int b = 0; b < 12; b++) {
            int bit = w * 12 + b;
            lich[bit / 8] |= (uint8_t)(((d >> (11 - b)) & 1) << (7 - bit % 8));
        }
    }
    uint8_t bits[144];
    int fixed = decodeConv(t3 + 96, 272, 148, false, bits);
    uint8_t data[18];
    packBits(bits, 144, data);
    t.kind = Trace::Stream;
    t.syncEnd = p.se;
    t.inverted = inv;
    t.fn = data[0] << 8 | data[1];
    t.lichCnt = gOk ? lich[5] >> 5 : -1;
    t.golayFixed = gOk ? gFix : -1;
    t.convFixed = fixed;
    memcpy(t.data, data + 2, 16);
    // chunk for the LSF (bytes 16..21) only from words with at most two corrections: a word
    // with three may be another code word with five errors
    if (gOk && t.lichCnt <= 5 && gMax <= 2) memcpy(t.data + 16, lich, 6);
    else t.data[21] = 0xFF;
    if (gOk && t.lichCnt <= 5 && gFix <= 3 && fixed <= 12) return 2;
    if (gOk && t.lichCnt <= 5 && fixed <= 40) return 1;
    return 0;
}

void M17Decoder::process(const Pending& p) {
    float v[184];
    symbols(p, v);
    if (!p.locked) {
        // A sync found by the search. As received LSF-like: an LSF, or an inverted stream frame;
        // stream-like: a stream frame, or an inverted LSF.
        if (preamble(p) && (p.lsfLike ? tryLsf(v, p, false) : (autoPolarity_ && tryLsf(v, p, true)))) return;
        if (locked_) return;  // within a followed transmission only a new LSF counts
        const bool inv = p.lsfLike;
        if (inv && !autoPolarity_) return;
        Trace t{Trace::Stream, p.se};
        int q = tryStream(v, p, inv, t);
        if (q == 0) {
            if (trace_) trace_(t);
            return;
        }
        locked_ = true;
        probation_ = q == 1;  // a weak frame: the next one must continue it
        inv_ = inv;
        misses_ = 0;
        expFn_ = ((t.fn & 0x7FFF) + 1) & 0x7FFF;
        lastCnt_ = t.lichCnt;
        nextSe_ = p.se + kFrame;
        nextMu_ = p.mu;
        dc_ = p.dc;
        level_ = p.level;
        lichMask_ = 0;
        if (t.data[21] != 0xFF) {
            memcpy(lich_[t.lichCnt], t.data + 16, 5);
            lichMask_ = 1u << t.lichCnt;
        }
        if (!probation_) {
            t.accepted = true;
            syncs_++;
            syncDc_.store(p.dc, std::memory_order_relaxed);
            startCall();
        }
        if (trace_) trace_(t);
        if (!probation_ && (t.fn & 0x8000)) endCall();
        return;
    }
    // the expected frame of a followed transmission
    Trace t{Trace::Stream, p.se};
    int q = tryStream(v, p, inv_, t);
    const int fn15 = t.fn & 0x7FFF;
    const bool inOrder = fn15 == expFn_;
    bool ok = (inOrder && t.convFixed <= 60) || q == 2;
    if (probation_) {
        // a stream found without LSF: this frame must continue it
        ok = q > 0 && inOrder && t.lichCnt == (lastCnt_ + 1) % 6;
        if (!ok) {
            locked_ = probation_ = false;
            if (trace_) trace_(t);
            return;
        }
        probation_ = false;
        syncs_++;  // the first frame, confirmed now
        syncDc_.store(p.dc, std::memory_order_relaxed);
        startCall();
    }
    if (!ok) {
        if (trace_) { t.kind = Trace::StreamLost; trace_(t); }
        lost(p.se);
        return;
    }
    t.accepted = true;
    if (trace_) trace_(t);
    syncs_++;
    syncDc_.store(p.dc, std::memory_order_relaxed);
    misses_ = 0;
    dc_ = p.dc;
    level_ = p.level;
    expFn_ = (fn15 + 1) & 0x7FFF;
    lastCnt_ = t.lichCnt;
    // late entry: the LSF from six LICH chunks (only whole words; the CRC decides)
    // a chunk that differs from the one kept, or completes the six, is checked with the others
    if (t.lichCnt >= 0 && t.lichCnt <= 5 && t.data[21] != 0xFF &&
        (memcmp(lich_[t.lichCnt], t.data + 16, 5) != 0 || !(lichMask_ & (1u << t.lichCnt)))) {
        memcpy(lich_[t.lichCnt], t.data + 16, 5);
        lichMask_ |= 1u << t.lichCnt;
        if (lichMask_ == 0x3F) {
            uint8_t lsf[30];
            for (int c = 0; c < 6; c++) memcpy(lsf + 5 * c, lich_[c], 5);
            if (crc16(lsf, 30) == 0 && (memcmp(lsf, lastLsf_, 30) != 0 || !call_.lsf)) haveLsf(lsf);
        }
    }
    // voice: Codec 2 frames of an unencrypted voice stream whose LSF is known
    if (haveType_ && (type_ & 1) && !call_.encrypted && (call_.dataType == 2 || call_.dataType == 3) && sink_) {
        bool signature = call_.isSigned && fn15 >= 0x7FFB;  // authentication and signature frames
        if (!signature) {
            sink_(call_.dataType == 2 ? 3200 : 1600, t.data, !voiceStarted_);
            voiceStarted_ = true;
        }
    }
    if (t.fn & 0x8000) endCall();  // last frame
}

// a new transmission: nothing known of it yet
void M17Decoder::startCall(bool tell) {
    call_ = Event();
    call_.inverted = inv_;
    haveType_ = false;
    textHave_ = textNeed_ = 0;
    voiceStarted_ = false;
    inCall_ = tell;  // else the caller fills in the LSF first
    if (tell) emit(Event::Start);
}

void M17Decoder::lost(int64_t) {
    if (++misses_ >= kMaxMisses) {
        endCall();
        return;
    }
    expFn_ = (expFn_ + 1) & 0x7FFF;
    if (voiceStarted_ && sink_) sink_(0, nullptr, false);
}

void M17Decoder::endCall() {
    locked_ = probation_ = false;
    misses_ = 0;
    if (inCall_) {
        inCall_ = false;
        emit(Event::End);
    }
}
