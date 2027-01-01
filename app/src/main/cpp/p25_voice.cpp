// SPDX-License-Identifier: GPL-2.0-or-later
// P25 phase 1 voice, see p25_voice.h.
#include "p25_voice.h"
#include "p25.h"
#include "ysf.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {
constexpr int kSps = 10;
constexpr int64_t kHist = 16384;
constexpr int kSync = 24, kLdu = 864;               // dibits, status symbols included
constexpr int kVoiceAt[9] = {112, 256, 440, 624, 808, 992, 1176, 1360, 1536};  // bits without them
constexpr int kWordsEnd = 1360;                      // LDU: end of the 24 Hamming words
constexpr int onAir(int p) { return p / 2 + p / 70; }  // bit without status symbols -> dibit as sent

struct Gf {
    uint8_t exp[126], log[64];
    Gf() {
        int v = 1;
        for (int i = 0; i < 63; i++) {
            exp[i] = exp[i + 63] = (uint8_t)v;
            log[v] = (uint8_t)i;
            v <<= 1;
            if (v & 64) v ^= 0x43;  // x^6 + x + 1
        }
        log[0] = 0;
    }
    int mul(int a, int b) const { return a && b ? exp[log[a] + log[b]] : 0; }
    int inv(int a) const { return exp[(63 - log[a]) % 63]; }
};
const Gf& gf() { static const Gf g; return g; }
}  // namespace

int P25VoiceDecoder::rsDecode(uint8_t* c, int n, int r) {
    const Gf& g = gf();
    int s[17] = {};
    bool any = false;
    for (int i = 1; i <= r; i++) {
        for (int k = 0; k < n; k++) s[i] = g.mul(s[i], g.exp[i]) ^ c[k];
        any = any || s[i];
    }
    if (!any) return 0;
    // Berlekamp-Massey: the error locator
    int loc[18] = {1}, old[18] = {1}, len = 0, m = 1, b = 1;
    for (int i = 0; i < r; i++) {
        int d = s[i + 1];
        for (int k = 1; k <= len; k++) d ^= g.mul(loc[k], s[i + 1 - k]);
        if (!d) { m++; continue; }
        int t[18];
        memcpy(t, loc, sizeof t);
        const int q = g.mul(d, g.inv(b));
        for (int k = 0; k + m < 18; k++) loc[k + m] ^= g.mul(q, old[k]);
        if (2 * len <= i) { len = i + 1 - len; memcpy(old, t, sizeof old); b = d; m = 1; }
        else m++;
    }
    if (len > r / 2) return -1;
    int omega[17] = {};  // s(x) loc(x) mod x^r
    for (int i = 0; i < r; i++)
        for (int k = 0; k <= std::min(i, len); k++) omega[i] ^= g.mul(loc[k], s[i + 1 - k]);
    uint8_t fixed[36];
    memcpy(fixed, c, (size_t)n);
    int found = 0;
    for (int k = 0; k < n; k++) {
        const int e = n - 1 - k, xi = g.exp[(63 - e) % 63];  // inverse of the locator of place e
        int v = 0, dv = 0, o = 0, p = 1;
        for (int i = 0; i <= len; i++) {
            v ^= g.mul(loc[i], p);
            if (i + 1 <= len && (i & 1) == 0) dv ^= g.mul(loc[i + 1], p);
            if (i < r) o ^= g.mul(omega[i], p);
            p = g.mul(p, xi);
        }
        if (v) continue;
        if (!dv) return -1;
        fixed[k] ^= (uint8_t)g.mul(o, g.inv(dv));
        found++;
    }
    if (found != len) return -1;  // errors outside the shortened word
    memcpy(c, fixed, (size_t)n);
    return found;
}

int P25VoiceDecoder::hamming10(int w) {
    static const uint8_t row[6] = {14, 13, 11, 7, 3, 12};
    int s = w & 15;
    for (int i = 0; i < 6; i++) if (w >> (9 - i) & 1) s ^= row[i];
    if (!s || !(s & (s - 1))) return w >> 4;
    for (int i = 0; i < 6; i++) if (s == row[i]) return (w >> 4) ^ (32 >> i);
    return -1;
}

int P25VoiceDecoder::golay18(uint32_t w) {
    for (uint32_t d = 0; d < 64; d++)
        if (__builtin_popcount((d << 12 | (YsfDecoder::golay(d) & 0xFFF)) ^ w) <= 3) return (int)d;
    return -1;
}

void P25VoiceDecoder::reset() {
    hist_.assign(kHist, 0.f);
    memset(raw_, 0, sizeof raw_);
    sum_ = 0;
    head_ = 0;
    bestCorr_ = 0;
    bestEnd_ = expect_ = -1;
    pending_.clear();
    on_ = inCall_ = spoke_ = false;
    coast_ = 0;
    call_ = told_ = Event();
    syncDc_.store(0, std::memory_order_relaxed);
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
}

float P25VoiceDecoder::value(const Frame& f, int d) const {
    const double pos = (double)f.se + f.mu + (double)(d - (kSync - 1)) * kSps;
    const int64_t i = (int64_t)std::floor(pos);
    const float r = (float)(pos - (double)i);
    return (hist_[(size_t)(i % kHist)] * (1 - r) + hist_[(size_t)((i + 1) % kHist)] * r - f.dc) / f.unit;
}

int P25VoiceDecoder::bits(const Frame& f, int p, int n) const {
    int w = 0;
    for (; n > 0; n--, p++) {
        const float v = value(f, onAir(p));
        w = w << 1 | (p & 1 ? std::fabs(v) > 2 : v < 0);
    }
    return w;
}

void P25VoiceDecoder::feed(const float* x, size_t n) {
    if (hist_.empty()) reset();
    for (size_t i = 0; i < n; i++) {
        const float v = std::isfinite(x[i]) ? x[i] : 0.f;
        raw_[head_ & 15] = v;
        float y = 0;
        for (int k = 0; k < kSps; k++) y += raw_[(head_ - k) & 15];
        hist_[(size_t)(head_ % kHist)] = y / kSps;
        const int64_t end = head_++;
        if (end >= kSync * kSps) checkSync(end);
        constexpr int kNidEnd = (onAir(48 + 63) - (kSync - 1)) * kSps + 2;
        while (!pending_.empty() && pending_.front().se + kNidEnd <= end) {
            const Frame f = pending_.front();
            pending_.erase(pending_.begin());
            nid(f);
        }
        while (on_ && cur_.se + (int64_t)(next_ - (kSync - 1)) * kSps + 2 <= end) step();
        // no NID where the next LDU must be: read it all the same if its sync is not just noise
        if (expect_ >= 0 && end > expect_ + kNidEnd + 4) {
            Frame f = last_;
            f.se = expect_;
            expect_ = -1;
            int wrong = 0;
            for (int d = 0; d < kSync; d++) wrong += (value(f, d) > 0) != (P25Decoder::kSync[d] > 0);
            if (coast_ < kCoast && wrong <= 7) {
                coast_++;
                begin(f, duid_ == 5 ? 10 : 5);
            }
        }
        if (inCall_ && !on_ && end - lastFrame_ > (int64_t)kLdu * kSps + 24000) endCall();  // no terminator
    }
}

void P25VoiceDecoder::checkSync(int64_t end) {
    const int8_t* s = P25Decoder::kSync;
    static const float mean = [s] { float m = 0; for (int k = 0; k < kSync; k++) m += s[k]; return m / kSync; }();
    static const float var = kSync * (9 - mean * mean);
    auto corr = [&](int64_t e) {
        float c = 0;
        for (int k = 0; k < kSync; k++) c += ((float)s[k] - mean) * hist_[(size_t)((e - (kSync - 1 - k) * kSps) % kHist)];
        return c;
    };
    if (bestEnd_ >= 0 && end - bestEnd_ > 3) {
        const int64_t se = bestEnd_;
        bestEnd_ = -1;
        bestCorr_ = 0;
        const float cm = corr(se - 1), c0 = corr(se), cp = corr(se + 1), den = cm - 2 * c0 + cp, unit = c0 / var;
        if (unit < 1e-7f) return;
        float m = 0;
        for (int k = 0; k < kSync; k++) m += hist_[(size_t)((se - k * kSps) % kHist)];
        const float mu = std::fabs(den) > 1e-9f ? std::clamp(0.5f * (cm - cp) / den, -0.5f, 0.5f) : 0.f;
        if (pending_.size() < 8) pending_.push_back({se, m / kSync - unit * mean, unit, mu});
        return;
    }
    float v[kSync], m = 0, e2 = 0, c = 0;
    for (int k = 0; k < kSync; k++) m += (v[k] = hist_[(size_t)((end - (kSync - 1 - k) * kSps) % kHist)]);
    m /= kSync;
    for (int k = 0; k < kSync; k++) {
        c += ((float)s[k] - mean) * v[k];
        e2 += (v[k] - m) * (v[k] - m);
    }
    if (c > 0 && c * c > 0.8f * 0.8f * var * e2 && c > bestCorr_) {
        bestCorr_ = c;
        bestEnd_ = end;
    }
}

void P25VoiceDecoder::nid(const Frame& f) {
    const uint64_t w = (uint64_t)(uint32_t)bits(f, 48, 32) << 32 | (uint32_t)bits(f, 80, 32);
    int nac = 0, duid = 0, errors = 0;
    // the 64th bit is outside the BCH code: the other 63 decide
    if (!P25Decoder::nidDecode(w, nac, duid, errors) && !P25Decoder::nidDecode(w ^ 1, nac, duid, errors)) return;
    coast_ = 0;
    if (inCall_ && nac != call_.nac) endCall();  // another station
    if (duid == 0 || duid == 5 || duid == 10) {
        syncs_++;
        syncDc_.store(f.dc, std::memory_order_relaxed);
        if (duid == 0) endCall();  // a header: the next call
        if (!inCall_) { call_ = Event(); call_.nac = nac; }
    }
    begin(f, duid);
}

void P25VoiceDecoder::begin(const Frame& f, int duid) {
    cur_ = last_ = f;
    duid_ = duid;
    part_ = 0;
    expect_ = -1;
    on_ = true;
    if (duid == 0) next_ = onAir(112 + 647);
    else if (duid == 5 || duid == 10) next_ = onAir(kVoiceAt[0] + 143);
    else if (duid == 15 && inCall_) next_ = onAir(112 + 287);
    else {
        on_ = false;
        endCall();  // TDU, or a control channel's or data unit
        return;
    }
    lastFrame_ = f.se;
    if (!inCall_ && duid != 15) {
        inCall_ = true;
        spoke_ = false;
        emit(Event::Start);
    }
}

// The next part of the data unit cur_ is received.
void P25VoiceDecoder::step() {
    uint8_t h[36];
    if (duid_ == 0) {
        on_ = false;
        for (int i = 0; i < 36; i++) h[i] = (uint8_t)std::max(0, golay18((uint32_t)bits(cur_, 112 + 18 * i, 18)));
        if (rsDecode(h, 36, 16) < 0) return;
        crypt((h[13] & 15) << 4 | h[14] >> 2, (h[14] & 3) << 14 | h[15] << 8 | h[16] << 2 | h[17] >> 4);
        const uint32_t tg = (uint32_t)((h[17] & 15) << 12 | h[18] << 6 | h[19]);
        if (tg) { call_.group = true; call_.dst = tg; }
        if (!same(call_, told_)) emit(Event::Update);
        return;
    }
    if (duid_ == 15) {
        on_ = false;
        for (int i = 0; i < 12; i++) {
            uint32_t d = 0;
            YsfDecoder::golayDecode((uint32_t)bits(cur_, 112 + 24 * i, 24), &d);
            h[2 * i] = (uint8_t)(d >> 6 & 63);
            h[2 * i + 1] = (uint8_t)(d & 63);
        }
        if (rsDecode(h, 24, 12) >= 0) linkControl(h);
        endCall();
        return;
    }
    if (part_ == 7) {  // before the eighth voice frame: all 24 words are there
        for (int i = 0; i < 24; i++) {
            const int w = bits(cur_, 400 + 184 * (i / 4) + 10 * (i % 4), 10), d = hamming10(w);
            h[i] = (uint8_t)(d < 0 ? w >> 4 : d);
        }
        if (duid_ == 5) {
            if (rsDecode(h, 24, 12) >= 0) linkControl(h);
        } else if (rsDecode(h, 24, 8) >= 0) {
            crypt(h[12] << 2 | h[13] >> 4, (h[13] & 15) << 12 | h[14] << 6 | h[15]);
        }
        if (!same(call_, told_)) emit(Event::Update);
    }
    voice(part_);
    if (++part_ < 9) {
        next_ = onAir(kVoiceAt[part_] + 143);
        return;
    }
    on_ = false;
    lastFrame_ = cur_.se;
    expect_ = cur_.se + (int64_t)kLdu * kSps;
}

void P25VoiceDecoder::voice(int i) {
    if (!sink_ || call_.algorithm < 0 || call_.encrypted) return;
    float soft[144];
    for (int k = 0; k < 144; k += 2) {
        const float v = value(cur_, onAir(kVoiceAt[i] + k));
        soft[k] = -v;
        soft[k + 1] = std::fabs(v) - 2;
    }
    char imbe[8][23];
    YsfDecoder::frVoice(soft, imbe);
    sink_(imbe, !spoke_);
    spoke_ = true;
}

void P25VoiceDecoder::linkControl(const uint8_t* h) {
    uint8_t o[9];
    for (int i = 0; i < 9; i++) {
        const int b = 8 * i, k = b / 6, sh = b % 6;
        o[i] = (uint8_t)((h[k] << 6 | h[k + 1]) >> (4 - sh));
    }
    if ((o[0] != 0 && o[0] != 3) || o[1] > 1) return;
    call_.group = o[0] == 0;
    call_.emergency = (o[2] & 0x80) != 0;
    call_.dst = call_.group ? (uint32_t)(o[4] << 8 | o[5]) : (uint32_t)(o[3] << 16 | o[4] << 8 | o[5]);
    call_.src = (uint32_t)(o[6] << 16 | o[7] << 8 | o[8]);
}

void P25VoiceDecoder::crypt(int alg, int key) {
    call_.algorithm = alg;
    call_.key = key;
    call_.encrypted = alg != 0x80;
}

bool P25VoiceDecoder::same(const Event& a, const Event& b) const {
    return a.nac == b.nac && a.group == b.group && a.dst == b.dst && a.src == b.src && a.emergency == b.emergency && a.encrypted == b.encrypted &&
           a.algorithm == b.algorithm && a.key == b.key;
}

void P25VoiceDecoder::emit(Event::Kind k) {
    call_.kind = k;
    told_ = call_;
    std::lock_guard<std::mutex> l(mtx_);
    if (out_.size() >= 256) out_.erase(out_.begin());
    out_.push_back(call_);
}

void P25VoiceDecoder::endCall() {
    if (!inCall_) return;
    inCall_ = false;
    expect_ = -1;
    emit(Event::End);
}

void P25VoiceDecoder::retuned(int64_t hz) {
    if (std::llabs(hz - tunedHz_) < kChannelHz / 2) return;
    tunedHz_ = hz;
    endCall();
    on_ = false;
    expect_ = bestEnd_ = -1;
    bestCorr_ = 0;
    pending_.clear();
}

std::vector<P25VoiceDecoder::Event> P25VoiceDecoder::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Event> r;
    r.swap(out_);
    return r;
}
