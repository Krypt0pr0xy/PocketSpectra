// SPDX-License-Identifier: GPL-2.0-or-later
// System Fusion decoder, see ysf.h.
#include "ysf.h"
#include "dmr.h"  // the AMBE+2 frame layout of mbelib (rW/rX/rY/rZ), the same 72 bits in a V/D mode 1 VCH
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstddef>
#include <cstring>

namespace {
constexpr int kSps = 10;  // 48 kHz / 4800 Bd
constexpr int64_t kHist = 16384;
constexpr int kFirSpan = 4, kFirDelay = kFirSpan * kSps, kFirTaps = 2 * kFirDelay + 1;
constexpr int kFrameSyms = 460;  // symbols after the sync: FICH and payload
// root raised cosine of roll-off a, t in symbols
double rrc(double t, double a) {
    const double pi = 3.14159265358979323846;
    if (std::fabs(t) < 1e-9) return 1 - a + 4 * a / pi;
    if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-9) return a / std::sqrt(2.0) * ((1 + 2 / pi) * std::sin(pi / (4 * a)) + (1 - 2 / pi) * std::cos(pi / (4 * a)));
    return (std::sin(pi * t * (1 - a)) + 4 * a * t * std::cos(pi * t * (1 + a))) / (pi * t * (1 - 16 * a * a * t * t));
}

// Golay(23,12), generator x^11 + x^10 + x^6 + x^5 + x^4 + x^2 + 1
constexpr uint32_t kGolayPoly = 0xC75;
uint32_t golayRemainder(uint32_t v23) {
    for (int i = 22; i >= 11; i--) if (v23 & (1u << i)) v23 ^= kGolayPoly << (i - 11);
    return v23;
}

// Rate 1/2, constraint length 5: g1 = d + d3 + d4, g2 = d + d1 + d2 + d4; state d1 d2 d3 d4.
// c: 2 soft bits per step (> 0 = one); the last 4 steps are the tail (zeros). bits: steps - 4.
void viterbi(const float* c, int steps, uint8_t* bits) {
    static thread_local uint8_t from[180][16];
    float pm[16];
    for (int s = 0; s < 16; s++) pm[s] = s ? 1e9f : 0;
    for (int t = 0; t < steps; t++) {
        float nm[16];
        for (auto& v : nm) v = 1e9f;
        for (int s = 0; s < 16; s++) {
            if (pm[s] >= 1e9f) continue;
            int d1 = s >> 3, d2 = (s >> 2) & 1, d3 = (s >> 1) & 1, d4 = s & 1;
            for (int d = 0; d < 2; d++) {
                int g1 = d ^ d3 ^ d4, g2 = d ^ d1 ^ d2 ^ d4, ns = d << 3 | s >> 1;
                float m = pm[s] + (g1 ? -c[2 * t] : c[2 * t]) + (g2 ? -c[2 * t + 1] : c[2 * t + 1]);
                if (m < nm[ns]) { nm[ns] = m; from[t][ns] = (uint8_t)s; }
            }
        }
        memcpy(pm, nm, sizeof pm);
    }
    int s = 0;
    for (int t = steps - 1; t >= 0; t--) {
        if (t < steps - 4) bits[t] = (uint8_t)(s >> 3);
        s = from[t][s];
    }
}

std::string text(const uint8_t* p, int n) {
    std::string s;
    for (int i = 0; i < n; i++) s += p[i] >= 0x20 && p[i] < 0x7F ? (char)p[i] : '?';
    return s;
}
}  // namespace

// D4 71 C9 63 4D as dibits: 11 01 01 00  01 11 00 01  11 00 10 01  01 10 00 11  01 00 11 01
const int8_t YsfDecoder::kSync[20] = {-3, 3, 3, 1, 3, -3, 1, 3, -3, 1, -1, 3, 3, -1, 1, -3, 3, 1, -3, 3};

void YsfDecoder::whitening(uint8_t* out, int n) {
    // PN9: each bit is the XOR of the bits 9 and 5 places before, from 1 0 0 1 0 0 1 1 1
    uint8_t b[9] = {1, 0, 0, 1, 0, 0, 1, 1, 1};
    for (int i = 0; i < n; i++) {
        uint8_t v = 0;
        for (int k = 0; k < 8; k++) {
            v = (uint8_t)(v << 1 | b[0]);
            uint8_t next = b[0] ^ b[4];
            memmove(b, b + 1, 8);
            b[8] = next;
        }
        out[i] = v;
    }
}

uint32_t YsfDecoder::golay(uint32_t data12) {
    uint32_t c = (data12 & 0xFFF) << 11;
    c |= golayRemainder(c);
    return c << 1 | (uint32_t)(__builtin_popcount(c) & 1);
}

bool YsfDecoder::golayDecode(uint32_t code, uint32_t* data12) {
    // the (23,12) code is perfect: every syndrome belongs to one error pattern of up to 3 bits
    static uint32_t pattern[2048];
    static bool made = false;
    if (!made) {
        pattern[0] = 0;
        for (int a = 0; a < 23; a++) {
            pattern[golayRemainder(1u << a)] = 1u << a;
            for (int b = a + 1; b < 23; b++) {
                pattern[golayRemainder(1u << a | 1u << b)] = 1u << a | 1u << b;
                for (int c = b + 1; c < 23; c++) pattern[golayRemainder(1u << a | 1u << b | 1u << c)] = 1u << a | 1u << b | 1u << c;
            }
        }
        made = true;
    }
    uint32_t e = pattern[golayRemainder((code >> 1) & 0x7FFFFF)];
    uint32_t fixed = (code & 0xFFFFFF) ^ (e << 1);
    // the parity bit tells a fourth error from three
    if (__builtin_popcount(e) + (__builtin_popcount(fixed) & 1) > 3) return false;
    *data12 = fixed >> 12;
    return true;
}

uint16_t YsfDecoder::crc(const uint8_t* d, size_t n) {
    uint16_t c = 0;
    for (size_t i = 0; i < n; i++) {
        c ^= (uint16_t)(d[i] << 8);
        for (int b = 0; b < 8; b++) c = c & 0x8000 ? (uint16_t)(c << 1 ^ 0x1021) : (uint16_t)(c << 1);
    }
    return (uint16_t)~c;
}

bool YsfDecoder::decodeFich(const float* soft, uint8_t fich[4]) {
    float c[200];
    for (int i = 0; i < 100; i++) {
        int j = (i % 5) * 20 + i / 5;
        c[2 * i] = soft[2 * j];
        c[2 * i + 1] = soft[2 * j + 1];
    }
    uint8_t bits[96];
    viterbi(c, 100, bits);
    uint8_t o[6];
    uint32_t w[4];
    for (int k = 0; k < 4; k++) {
        uint32_t code = 0;
        for (int i = 0; i < 24; i++) code = code << 1 | bits[24 * k + i];
        if (!golayDecode(code, &w[k])) return false;
    }
    o[0] = (uint8_t)(w[0] >> 4); o[1] = (uint8_t)(w[0] << 4 | w[1] >> 8); o[2] = (uint8_t)w[1];
    o[3] = (uint8_t)(w[2] >> 4); o[4] = (uint8_t)(w[2] << 4 | w[3] >> 8); o[5] = (uint8_t)w[3];
    uint16_t want = crc(o, 4);
    if (o[4] != (want >> 8) || o[5] != (want & 0xFF)) return false;
    memcpy(fich, o, 4);
    return true;
}

bool YsfDecoder::decodeDch(const float* soft, int dibits, uint8_t* out) {
    const int rows = dibits / 20, octets = (dibits - 4) / 8;  // 9 -> 22 octets, 5 -> 12
    float c[360];
    for (int i = 0; i < dibits; i++) {
        int j = (i % rows) * 20 + i / rows;
        c[2 * i] = soft[2 * j];
        c[2 * i + 1] = soft[2 * j + 1];
    }
    uint8_t bits[176], o[22], w[20];
    viterbi(c, dibits, bits);
    memset(o, 0, sizeof o);
    for (int i = 0; i < 8 * octets; i++) o[i >> 3] = (uint8_t)(o[i >> 3] << 1 | bits[i]);
    uint16_t want = crc(o, (size_t)octets - 2);
    if (o[octets - 2] != (want >> 8) || o[octets - 1] != (want & 0xFF)) return false;
    whitening(w, octets - 2);
    for (int i = 0; i < octets - 2; i++) out[i] = o[i] ^ w[i];
    return true;
}

void YsfDecoder::vd1Voice(const float* soft, char ambe[4][24]) {
    memset(ambe, 0, sizeof(char[4][24]));
    for (int k = 0; k < 36; k++) {
        ambe[DmrDecoder::rW[k]][DmrDecoder::rX[k]] = soft[2 * k] > 0;
        ambe[DmrDecoder::rY[k]][DmrDecoder::rZ[k]] = soft[2 * k + 1] > 0;
    }
}

int YsfDecoder::vd2Voice(const float* soft, char data[49]) {
    uint8_t w[13];
    whitening(w, 13);
    uint8_t v[104];
    for (int i = 0; i < 104; i++) {
        const int at = 4 * (i % 26) + i / 26;  // interleaved 26 x 4
        v[i] = (uint8_t)((soft[at] > 0) ^ ((w[i >> 3] >> (7 - (i & 7))) & 1));
    }
    int repaired = 0;
    for (int t = 0; t < 27; t++) {
        const int n = v[3 * t] + v[3 * t + 1] + v[3 * t + 2];
        data[t] = n >= 2;
        repaired += n == 1 || n == 2;
    }
    for (int j = 0; j < 22; j++) data[27 + j] = (char)v[81 + j];
    return repaired;
}

void YsfDecoder::frVoice(const float* soft, char imbe[8][23]) {
    memset(imbe, 0, sizeof(char[8][23]));
    for (int i = 0; i < 144; i++) {
        // place of bit i: rows of 24 (r), in each pairs (k) at 12 k + r and 12 k + 6 + (r ^ 1)
        const int r = i / 24, k = i % 24 / 2;
        const int at = 12 * k + (i % 2 ? 6 + (r ^ 1) : r);
        const char b = soft[at] > 0;
        // in mbelib's frame: 4 x 23 (Golay), 3 x 15 (Hamming), 7, each from its highest column
        if (i < 92) imbe[i / 23][22 - i % 23] = b;
        else if (i < 137) imbe[4 + (i - 92) / 15][14 - (i - 92) % 15] = b;
        else imbe[7][6 - (i - 137)] = b;
    }
}

void YsfDecoder::reset() {
    syncDc_.store(0, std::memory_order_relaxed);
    fir_.resize(kFirTaps);
    double sum = 0;
    for (int n = 0; n < kFirTaps; n++) sum += rrc((double)(n - kFirDelay) / kSps, 0.2);
    for (int n = 0; n < kFirTaps; n++) fir_[(size_t)n] = (float)(rrc((double)(n - kFirDelay) / kSps, 0.2) / sum);
    memset(raw_, 0, sizeof raw_);
    hist_.assign(kHist, 0.f);
    head_ = 0;
    bestEnd_ = -1;
    bestCorr_ = 0;
    pending_.clear();
    inCall_ = false;
    lastCodec_ = -1;
    call_ = Event();
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
}

float YsfDecoder::sampleAt(double pos) const {
    int64_t i = (int64_t)std::floor(pos);
    float f = (float)(pos - i);
    return hist_[(size_t)(i % kHist)] * (1 - f) + hist_[(size_t)((i + 1) % kHist)] * f;
}

void YsfDecoder::feed(const float* x, size_t n) {
    if (hist_.empty()) reset();
    for (size_t i = 0; i < n; i++) {
        raw_[head_ & 127] = x[i];
        float y = 0;
        for (int k = 0; k < kFirTaps; k++) y += fir_[(size_t)k] * raw_[(head_ - k) & 127];
        hist_[(size_t)(head_ % kHist)] = y;
        int64_t end = head_++;
        if (end >= 20 * kSps) checkSync(end);
        for (size_t p = 0; p < pending_.size();) {
            if (pending_[p].se + (int64_t)kFrameSyms * kSps + 2 <= end) {
                Pending q = pending_[p];
                pending_.erase(pending_.begin() + (std::ptrdiff_t)p);
                processFrame(q.se, q.dc, q.level, q.mu);
            } else {
                p++;
            }
        }
        // a call without terminator ends after 0.5 s without a frame
        if (inCall_ && end - lastFrame_ > 24000 + (int64_t)(kFrameSyms + 20) * kSps) {
            inCall_ = false;
            emit(Event::End);
        }
    }
}

// The sync: 20 symbols at four levels. Gate on the correlation coefficient, time on the raw
// correlation, refine by a parabola, then every symbol must sit near its level.
void YsfDecoder::checkSync(int64_t end) {
    static const float pMean = 12 / 20.f, pVar = 124 - 20 * pMean * pMean;  // of the sync symbols: sum 12, sum of squares 124
    auto corr = [&](int64_t e) {
        float c = 0;
        for (int k = 0; k < 20; k++) c += ((float)kSync[k] - pMean) * hist_[(size_t)((e - (19 - k) * kSps) % kHist)];
        return c;
    };
    if (bestEnd_ >= 0 && end - bestEnd_ > 3) {
        int64_t se = bestEnd_;
        bestEnd_ = -1;
        bestCorr_ = 0;
        float cm = corr(se - 1), c0 = corr(se), cp = corr(se + 1);
        float den = cm - 2 * c0 + cp;
        float mu = std::fabs(den) > 1e-9f ? std::clamp(0.5f * (cm - cp) / den, -0.5f, 0.5f) : 0.f;
        float mean = 0;
        for (int k = 0; k < 20; k++) mean += hist_[(size_t)((se - (19 - k) * kSps) % kHist)];
        mean /= 20;
        float unit = c0 / pVar;  // one level step of 1 (the outer symbols are at +-3)
        if (unit < 1e-7f) return;
        float dc = mean - unit * pMean;
        for (int k = 0; k < 20; k++)
            if (std::fabs(hist_[(size_t)((se - (19 - k) * kSps) % kHist)] - dc - unit * (float)kSync[k]) > 0.9f * unit) return;
        // not inside a frame that is already being received
        for (auto& q : pending_) if (se > q.se && se < q.se + (int64_t)kFrameSyms * kSps - 40) return;
        pending_.push_back({se, dc, unit, mu});
        return;
    }
    float v[20], mean = 0, e2 = 0;
    for (int k = 0; k < 20; k++) mean += (v[k] = hist_[(size_t)((end - (19 - k) * kSps) % kHist)]);
    mean /= 20;
    float c = 0;
    for (int k = 0; k < 20; k++) {
        c += ((float)kSync[k] - pMean) * v[k];
        e2 += (v[k] - mean) * (v[k] - mean);
    }
    if (c > 0 && c * c > 0.85f * 0.85f * pVar * e2 && c > bestCorr_) {
        bestCorr_ = c;
        bestEnd_ = end;
    }
}

void YsfDecoder::processFrame(int64_t se, float dc, float unit, float mu) {
    // two soft bits per symbol: the first is one for the negative levels, the second for the outer ones
    static thread_local float soft[2 * kFrameSyms];
    for (int k = 0; k < kFrameSyms; k++) {
        float v = (sampleAt((double)se + mu + (double)(k + 1) * kSps) - dc) / unit;
        soft[2 * k] = -v;
        soft[2 * k + 1] = std::fabs(v) - 2;
    }
    uint8_t f[4];
    if (!decodeFich(soft, f)) return;
    syncs_++;
    syncDc_.store(dc, std::memory_order_relaxed);
    lastFrame_ = se;
    const int fi = f[0] >> 6, cm = (f[0] >> 2) & 3, fn = (f[1] >> 3) & 7, ft = f[1] & 7, dt = f[2] & 3;
    if (inCall_ && fi == 0) {  // a header while a call runs: the next transmission
        inCall_ = false;
        emit(Event::End);
    }
    Event was = call_;
    if (!inCall_) { call_ = Event(); lastCodec_ = -1; }
    call_.dataType = dt;
    call_.callMode = cm;
    call_.narrow = (f[2] & 0x40) != 0;
    call_.squelch = f[3] & 0x7F;
    // the data channel parts of the five payload blocks (72 dibits each, from dibit `from`)
    const float* payload = soft + 200;
    auto dch = [&](int from, int perBlock, uint8_t* out) {
        float s[360];
        for (int b = 0; b < 5; b++) memcpy(s + 2 * perBlock * b, payload + 2 * (72 * b + from), sizeof(float) * 2 * (size_t)perBlock);
        return decodeDch(s, 5 * perBlock, out);
    };
    uint8_t d[20];
    if (fi == 0 || fi == 2) {
        if (dch(0, 36, d)) { call_.dst = text(d, 10); call_.src = text(d + 10, 10); }
        if (dch(36, 36, d)) { call_.down = text(d, 10); call_.up = text(d + 10, 10); }
    } else if (fi == 1 && dt == 0 && fn <= 2) {
        if (dch(0, 36, d)) {
            std::string a = text(d, 10), b = text(d + 10, 10);
            if (fn == 0) { call_.dst = a; call_.src = b; }
            if (fn == 1) { call_.down = a; call_.up = b; }
            if (fn == 2) { call_.rem12 = a; call_.rem34 = b; }
        }
    } else if (fi == 1 && dt == 2 && fn <= 5) {
        if (dch(0, 20, d)) {
            std::string* to[6] = {&call_.dst, &call_.src, &call_.down, &call_.up, &call_.rem12, &call_.rem34};
            *to[fn] = text(d, 10);
        }
    }
    if (!inCall_) {
        inCall_ = true;
        emit(Event::Start);
    } else if (call_.dst != was.dst || call_.src != was.src || call_.down != was.down || call_.up != was.up || call_.rem12 != was.rem12 ||
               call_.rem34 != was.rem34 || call_.dataType != was.dataType || call_.callMode != was.callMode || call_.squelch != was.squelch) {
        emit(Event::Update);
    }
    // the voice of a communication frame: V/D mode 1 or 2, Voice FR (Data FR carries none)
    if (sink_ && fi == 1 && dt != 1) {
        Voice v;
        v.codec = dt == 0 ? kAmbe : dt == 2 ? kAmbeData : kImbe;
        const int from = dt == 0 ? 36 : dt == 2 ? 20 : 0;  // after the DCH of each block
        for (int b = dt == 3 && fn == 0 && ft == 1 ? 3 : 0; b < 5; b++) {
            const float* s = payload + 2 * (72 * b + from);
            if (dt == 0) vd1Voice(s, v.ambe);
            else if (dt == 2) v.repaired = vd2Voice(s, v.data);
            else frVoice(s, v.imbe);
            v.first = lastCodec_ != (int)v.codec;
            lastCodec_ = (int)v.codec;
            sink_(v);
        }
    }
    if (fi == 2) {
        inCall_ = false;
        emit(Event::End);
    }
}

void YsfDecoder::emit(Event::Kind k) {
    call_.kind = k;
    std::lock_guard<std::mutex> l(mtx_);
    pushOut(call_);
}

void YsfDecoder::retuned(int64_t hz) {
    if (std::llabs(hz - tunedHz_) < kChannelHz / 2) return;  // fine tuning: still the same channel
    tunedHz_ = hz;
    if (inCall_) {
        inCall_ = false;
        emit(Event::End);
    }
    // the frames of the old channel still waiting and its best sync so far are not read on the new one
    pending_.clear();
    bestEnd_ = -1;
    bestCorr_ = 0;
}

std::vector<YsfDecoder::Event> YsfDecoder::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Event> r;
    r.swap(out_);
    return r;
}
