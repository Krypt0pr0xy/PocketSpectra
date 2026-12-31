// SPDX-License-Identifier: GPL-2.0-or-later
// dPMR decoder, see dpmr.h.
#include "dpmr.h"
#include "dmr.h"  // AMBE interleave tables (identical in dPMR)
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {
constexpr int kSps = 20;  // 48 kHz / 2400 Bd
constexpr int64_t kHist = 32768;  // 680 ms: a frame and the two periods before it
constexpr int kFrameSyms = 372;  // symbols after the sync until the next sync
constexpr int64_t kPeriod = (int64_t)(12 + kFrameSyms) * kSps;  // one frame pair, 160 ms
constexpr int kHdrToFs2 = 144;   // symbols from the end of FS1 to the end of the first FS2
constexpr int kHdrCode = 61;     // first symbol of the header's channel code after the end of FS1
constexpr int kFrameCode = 181;  // first symbol of a frame pair's channel code after the end of FS2
// A sync anywhere: correlation (Pearson, so neither level nor DC matters) of at least 0.7. That
// alone matches noise and other signals several times a second; what counts is decided by the
// frame's own checks behind it. Where a sync is expected (the next frame of a call, one period on;
// the first frame after a header), 0.5 within two symbols of the expected time.
constexpr float kSearch = 0.7f, kTrack = 0.5f;
// Inside a call a sync under 0.9 (some of its symbols wrong) gives its frame the call's level, DC
// and timing instead of its own.
constexpr float kTrust = 0.9f;
constexpr int64_t kTrackWin = 2 * kSps;
// channel code symbols that may differ from the call's or the header's (one in 300 random codes
// is that close); a start on frame codes alone needs them all the same
constexpr int kCode = 1;
const uint8_t kP128[8] = {0b1110, 0b0111, 0b1010, 0b0101, 0b1011, 0b1100, 0b0110, 0b0011};
}  // namespace

// TS 102 490 V1.8.1 6.1.1-6.1.3: header, payload (frames 1 and 3 of the superframe, every
// 160 ms), end; '1' = +3 (dibit 01), '3' = -3 (dibit 11)
const char* const DpmrDecoder::kSyncFs1 = "111333331133131131111313";
const char* const DpmrDecoder::kSyncFs2 = "113333131331";
const char* const DpmrDecoder::kSyncFs3 = "133131333311";

void DpmrDecoder::hamming128(const uint8_t* d, uint8_t* p) {
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) if (d[i]) v ^= kP128[i];
    for (int j = 0; j < 4; j++) p[j] = (v >> (3 - j)) & 1;
}

// CRC x^7 + x^3 + 1, register starts at 0
uint8_t DpmrDecoder::crc7(const uint8_t* b, int n) {
    uint8_t r = 0;
    for (int i = 0; i < n; i++) r = (((r >> 6) & 1) ^ b[i]) ? (uint8_t)(((r << 1) ^ 0x09) & 0x7F) : (uint8_t)((r << 1) & 0x7F);
    return r;
}

void DpmrDecoder::scramble(uint8_t* b, int n) {
    uint8_t s[9];
    for (auto& v : s) v = 1;
    for (int i = 0; i < n; i++) {
        b[i] ^= s[0];
        uint8_t t = s[4] ^ s[0];
        memmove(s, s + 1, 8);
        s[8] = t;
    }
}

std::string DpmrDecoder::idString(uint32_t id) {
    static const uint32_t div[7] = {1464100, 146410, 14641, 1331, 121, 11, 1};
    std::string s;
    for (uint32_t d : div) {
        uint32_t digit = id / d;
        id %= d;
        s += digit == 10 ? '*' : (char)('0' + std::min<uint32_t>(digit, 9));
    }
    return s;
}

void DpmrDecoder::reset() {
    syncDc_.store(0, std::memory_order_relaxed);
    hist_.assign(kHist, 0.f);
    std::fill(std::begin(avg_), std::end(avg_), 0.f);
    avgSum_ = 0;
    head_ = 0;
    bestEnd_ = bestHdrEnd_ = -1;
    bestCorr_ = bestHdr_ = 0;
    pending_.clear();
    inCall_ = false;
    forgetIds();
    firstAt_ = -1;
    expect_ = -1;
    startCode_ = callCode_ = -1;
    stats_ = Stats();
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
}

// The IDs belong to one call: the next one is announced without them until its own halves came
// twice, and never with a half of the call before.
void DpmrDecoder::forgetIds() {
    for (int i = 0; i < 4; i++) { idOk_[i] = false; idCand_[i] = -1; }
    called_.clear();
    calling_.clear();
}

void DpmrDecoder::endCall() {
    expect_ = -1;
    if (inCall_) {
        inCall_ = false;
        std::lock_guard<std::mutex> l(mtx_);
        pushOut({Event::VoiceEnd, called_, calling_});
    }
    forgetIds();
}

void DpmrDecoder::retuned(int64_t hz) {
    if (std::llabs(hz - tunedHz_) < kChannelHz / 2) return;  // fine tuning: still the same channel
    tunedHz_ = hz;
    endCall();
    firstAt_ = -1;
    startCode_ = -1;
    pending_.clear();
    bestEnd_ = bestHdrEnd_ = -1;
    bestCorr_ = bestHdr_ = 0;
    // the history of the old channel must not take part in a start on the new one (the three-frame
    // start looks two periods back)
    std::fill(hist_.begin(), hist_.end(), 0.f);
    std::fill(std::begin(avg_), std::end(avg_), 0.f);
    avgSum_ = 0;
}

float DpmrDecoder::sampleAt(double pos) const {
    int64_t i = (int64_t)std::floor(pos);
    float f = (float)(pos - i);
    return hist_[(size_t)(i & (kHist - 1))] * (1 - f) + hist_[(size_t)((i + 1) & (kHist - 1))] * f;
}

int DpmrDecoder::codeAt(int64_t sym) const {
    int v = 0;
    for (int k = 0; k < 12; k++) v = v << 1 | (sampleAt((double)syncEnd_ + mu_ + (double)((sym + k) * kSps)) > dc_ ? 1 : 0);
    return v;
}

// TS 102 490 V1.8.1 table 6.1: the channel codes (group A, group B, reserved), as 24-bit dibit
// sequences; every dibit is 01 (+3) or 11 (-3). "Channel Codes are attributed directly to the RF
// operating channel and are not freely selectable."
bool DpmrDecoder::knownCode(int code) {
    static const uint32_t kCodes[63] = {
        0x577577, 0x57DD75, 0x57F775, 0x55577D, 0x557D7D, 0x55D57F, 0x55FF7F, 0x5F555F, 0x5F7F5F, 0x5FD75D, 0x5FFD5D,
        0x5D5D55, 0x5D7755, 0x5DDF57, 0x5DF557, 0x775DD7, 0xF75757, 0xF77D57, 0xF7D555, 0xF7FF55, 0xF55F5D, 0xF5755D,
        0xF5DD5F, 0xF5F75F, 0xFF5D7F, 0xFF777F, 0xFFDF7D, 0xFFF57D, 0xFD5575, 0xFD7F75, 0xFDD777, 0xFDFD77, 0x7777D7,
        0x77DFD5, 0x77F5D5, 0x7555DD, 0x757FDD, 0x75D7DF, 0x75FDDF, 0x7F57FF, 0x7F7DFF, 0x7FD5FD, 0x7FFFFD, 0x7D5FF5,
        0x7D75F5, 0x7DDDF7, 0x7DF7F7, 0xD755F7, 0xD77FF7, 0xD7D7F5, 0xD7FDF5, 0xD55DFD, 0xD577FD, 0xD5DFFF, 0xD5F5FF,
        0xDF5FDF, 0xDF75DF, 0xDFDDDD, 0xDFF7DD, 0xDD57D5, 0xDD7DD5, 0xDDD5D7, 0xDDFFD7};
    for (uint32_t h : kCodes) {
        int v = 0;
        for (int k = 0; k < 12; k++) v = v << 1 | (((h >> (22 - 2 * k)) & 3) == 1 ? 1 : 0);
        if (v == code) return true;
    }
    return false;
}

int DpmrDecoder::dibitAt(int64_t sym) const {
    // in double: a float sum loses the sub-sample timing once the count passes 2^24 (6 minutes)
    float v = (sampleAt((double)syncEnd_ + mu_ + (double)(sym * kSps)) - dc_) / level_;
    if (v > 2.f / 3) return 1;
    if (v > 0) return 0;
    if (v > -2.f / 3) return 2;
    return 3;
}

void DpmrDecoder::feed(const float* x, size_t n) {
    if (hist_.empty()) reset();
    for (size_t i = 0; i < n; i++) {
        // Moving average over kAvg = 16 samples (0.8 symbol) in front of everything: the
        // discriminator's noise rises with frequency, the symbols need little more than 1.2 kHz.
        // With the test transmitter through AnalogRx the bit error rate before FEC at 12 dB (in
        // 6 kHz) falls from 20 % to 2.5 %; sync and slicer see the same delay.
        avgSum_ += (double)x[i] - avg_[(size_t)(head_ % kAvg)];
        avg_[(size_t)(head_ % kAvg)] = x[i];
        hist_[(size_t)(head_ & (kHist - 1))] = (float)(avgSum_ / kAvg);
        int64_t end = head_++;
        if (expect_ >= 0 && end == expect_ + kTrackWin + 1) track(end);
        if (!inCall_ && end >= 24 * kSps + 2) search(end);
        for (size_t p = 0; p < pending_.size();) {
            const Cand& c = pending_[p];
            if (c.se + (int64_t)(c.header ? kHdrCode + 12 : kFrameSyms) * kSps + 2 <= end) {
                Cand cc = c;
                pending_.erase(pending_.begin() + (ptrdiff_t)p);
                processFrame(cc);
            } else {
                p++;
            }
        }
        if (inCall_ && end - lastFrame_ > 48000 / 2 + (int64_t)kFrameSyms * kSps) endCall();
        // A start that waits for a frame expires once that frame's time has passed and nothing is
        // expected any more: whatever came there has been checked by then (or nothing came), and a
        // start left waiting would keep every later start out.
        if (startCode_ >= 0 && expect_ < 0 && end > startAt_ + kTrackWin + (int64_t)kFrameSyms * kSps + 4) {
            firstAt_ = -1;
            startCode_ = -1;
        }
    }
}

// Pearson correlation of the n symbols that end at sample [end] with the pattern p; *cov gets the
// covariance, which peaks at the symbol centres (the correlation itself is nearly flat around them)
float DpmrDecoder::match(int64_t end, const char* p, int n, float* cov) const {
    float sy = 0, syy = 0, sxy = 0, sx = 0;
    for (int k = 0; k < n; k++) {
        float y = hist_[(size_t)((end - (int64_t)(n - 1 - k) * kSps) & (kHist - 1))];
        float x = p[k] == '1' ? 1.f : -1.f;
        sx += x; sy += y; syy += y * y; sxy += x * y;
    }
    float vx = (float)n - sx * sx / (float)n, vy = syy - sy * sy / (float)n, c = sxy - sx * sy / (float)n;
    if (cov) *cov = c;
    return vy > 1e-12f ? c / std::sqrt(vx * vy) : 0.f;
}

// Timing (parabola through the covariance around its peak), level and DC of the sync ending at
// se: a straight-line fit of all its symbols against their ideal +-1, not symbol by symbol.
DpmrDecoder::Cand DpmrDecoder::measure(int64_t se, const char* p, int n, bool header, bool tracked) const {
    float cm, c0, cp;
    match(se - 1, p, n, &cm);
    const float r = match(se, p, n, &c0);
    match(se + 1, p, n, &cp);
    float den = cm - 2 * c0 + cp;
    float mu = std::fabs(den) > 1e-9f ? std::clamp(0.5f * (cm - cp) / den, -0.5f, 0.5f) : 0.f;
    float sp = 0, ss = 0, spp = 0, sps = 0;
    for (int k = 0; k < n; k++) {
        float q = p[k] == '1' ? 1.f : -1.f;
        float v = hist_[(size_t)((se - (int64_t)(n - 1 - k) * kSps) & (kHist - 1))];
        sp += q; ss += v; spp += q * q; sps += q * v;
    }
    float L = (sps - sp * ss / (float)n) / (spp - sp * sp / (float)n);
    return {se, std::max(L, 1e-6f), (ss - L * sp) / (float)n, mu, r, header, tracked};
}

// One sync is handed on once: the blind search and the expectation may both find it.
void DpmrDecoder::queue(const Cand& c) {
    for (auto& q : pending_)
        if (q.header == c.header && std::llabs(q.se - c.se) <= kTrackWin) {
            // the one found where it was expected wins: its place is the one that is checked
            if (c.tracked && !q.tracked) q = c;
            return;
        }
    pending_.push_back(c);
    if (!c.header) stats_.syncs++;
}

// Blind search (outside a call): FS2 and FS1 at their peaks where the correlation is over 0.7,
// at most one per symbol.
void DpmrDecoder::search(int64_t end) {
    if (bestEnd_ >= 0 && end - bestEnd_ > kSps) {
        queue(measure(bestEnd_, kSyncFs2, 12, false, false));
        bestEnd_ = -1;
        bestCorr_ = 0;
    }
    if (bestHdrEnd_ >= 0 && end - bestHdrEnd_ > kSps) {
        queue(measure(bestHdrEnd_, kSyncFs1, 24, true, false));
        bestHdrEnd_ = -1;
        bestHdr_ = 0;
    }
    float c, r = match(end, kSyncFs2, 12, &c);
    if (r > kSearch && c > bestCorr_) { bestCorr_ = c; bestEnd_ = end; }
    float ch, h = match(end, kSyncFs1, 24, &ch);
    if (h > kSearch && ch > bestHdr_) { bestHdr_ = ch; bestHdrEnd_ = end; }
}

// The expected sync, now that two symbols past it have come: the best FS2 within two symbols of
// the expected time. In a call, FS3 there instead ends the call at once.
void DpmrDecoder::track(int64_t end) {
    const int64_t at = expect_;
    expect_ = -1;
    float r2 = -1, r3 = -1, c2 = 0;
    int64_t e2 = at;
    for (int64_t e = at - kTrackWin; e <= at + kTrackWin && e < end; e++) {
        float c, a = match(e, kSyncFs2, 12, &c);
        if (a > kTrack && c > c2) { c2 = c; e2 = e; }
        r2 = std::max(r2, a);
        r3 = std::max(r3, match(e, kSyncFs3, 12));
    }
    if (inCall_ && r3 > kSearch && r3 > r2) {
        stats_.ends++;
        endCall();
        return;
    }
    if (r2 > kTrack) {
        Cand c = measure(e2, kSyncFs2, 12, false, true);
        // a weak sync inside a call: its timing is where the call's must be, not its own peak
        if (inCall_ && c.r < kTrust) { c.se = at; c.mu = callMu_; }
        queue(c);
    } else if (inCall_) {
        expect_ = at + kPeriod;  // a frame lost: the call goes on until the timeout
    } else {
        firstAt_ = -1;  // the start is not confirmed
        startCode_ = -1;
    }
}

bool DpmrDecoder::decodeCch(const uint8_t raw[72], int& frameNo, uint32_t& id12) {
    uint8_t b[72], d[72], data[48];
    memcpy(b, raw, 72);
    scramble(b, 72);
    for (int k = 0, i = 0; i < 12; i++) for (int j = 0; j < 6; j++) d[j * 12 + i] = b[k++];  // 6x12 de-interleave
    // Hamming(12,8) corrects one bit per word. A syndrome no single bit gives (1001, 1101, 1111)
    // fails the block, and so do more than two corrected words: with every word "corrected",
    // noise passed CRC-7 and the frame number on one CCH in 256, about twice a second at the
    // rate the sync search hands out frames in noise; like this about one in a million frames.
    int fixed = 0;
    for (int w = 0; w < 6; w++) {
        uint8_t* cw = &d[w * 12];
        uint8_t p[4];
        hamming128(cw, p);
        int syn = (p[0] ^ cw[8]) << 3 | (p[1] ^ cw[9]) << 2 | (p[2] ^ cw[10]) << 1 | (p[3] ^ cw[11]);
        if (syn == 0b1001 || syn == 0b1101 || syn == 0b1111 || (syn && ++fixed > 2)) return false;
        if (syn) for (int i = 0; i < 8; i++) if (kP128[i] == syn) cw[i] ^= 1;
        memcpy(&data[w * 8], cw, 8);
    }
    uint8_t crc = 0;
    for (int i = 41; i < 48; i++) crc = (uint8_t)(crc << 1 | data[i]);
    if (crc7(data, 41) != crc) return false;
    frameNo = data[0] << 1 | data[1];
    id12 = 0;
    for (int i = 2; i < 14; i++) id12 = id12 << 1 | data[i];
    return true;
}

// A frame is believed only by its own checks: its CCHs (Hamming, CRC-7, a frame number that fits
// its place: CCH1 0 or 2, CCH2 the next one) and its channel code. A sync alone says little
// (see kSearch), a channel code alone not much more (1 in 300 random codes is within one symbol).
// "Code matches" below means at most one of its 12 symbols differs (kCode). A call starts
//   - with a frame whose CCH passes, confirmed one period later by the next frame (its CCH passes
//     or its code matches the first one's); the voice of the first frame waits for the second;
//   - with a header (FS1) and the first frame 144 symbols after it, if that frame's CCH passes;
//     or, if the header's code is a table code, when that frame's code matches it and so does the
//     next frame's (or that one's CCH passes), the two frames not being the same twice (differ);
//   - with three frames one period apart whose codes are exactly the same table code and whose
//     voice differs (see below).
// Inside a call the next frame is looked for where it must be (see track) and counts when its CCH
// passes or its code matches the call's; FS3 there ends the call, else it ends 0.5 s after the
// last frame.
void DpmrDecoder::processFrame(const Cand& c) {
    syncEnd_ = c.se;
    level_ = c.level;
    dc_ = c.dc;
    mu_ = c.mu;
    if (inCall_ && c.tracked && !c.header) {
        // inside a call level and DC change slowly: a weak sync gets the call's, a good one is
        // averaged with them (twelve symbols alone give a noisy level)
        if (c.r < kTrust) { level_ = callLevel_; dc_ = callDc_; }
        else { level_ = 0.5f * (level_ + callLevel_); dc_ = 0.5f * (dc_ + callDc_); }
    }
    if (c.header) {
        // a header waits for its first frame; a stronger one replaces it, not a frame start
        if (inCall_ || (startCode_ >= 0 && !(startHdr_ && firstAt_ < 0 && c.r > startR_))) return;
        stats_.headers++;
        startR_ = c.r;
        firstAt_ = -1;
        startHdr_ = true;
        startCode_ = codeAt(kHdrCode);
        expect_ = startAt_ = c.se + (int64_t)kHdrToFs2 * kSps;
        return;
    }
    // symbol k after the sync end: k = 1 is the first symbol of CCH1
    auto bits = [&](int from, int count, uint8_t* out) {
        for (int i = 0; i < count; i++) {
            int dbt = dibitAt(from + i);
            out[2 * i] = (uint8_t)((dbt >> 1) & 1);
            out[2 * i + 1] = (uint8_t)(dbt & 1);
        }
    };
    uint8_t raw[2][72];
    bits(1, 36, raw[0]);
    bits(1 + 36 + 144 + 12, 36, raw[1]);
    int fn[2] = {-1, -1};
    uint32_t id[2] = {0, 0};
    bool ok[2];
    for (int h = 0; h < 2; h++) ok[h] = decodeCch(raw[h], fn[h], id[h]);
    ok[0] = ok[0] && (fn[0] == 0 || fn[0] == 2);
    ok[1] = ok[1] && (fn[1] == 1 || fn[1] == 3) && (!ok[0] || fn[1] == fn[0] + 1);
    const bool checked = ok[0] || ok[1];
    const int code = codeAt(kFrameCode);
    auto same = [&](int a, int limit) { return a >= 0 && __builtin_popcount((unsigned)(a ^ code)) <= limit; };
    if (checked) stats_.crc++;

    Voice v;
    readVoice(v);

    if (inCall_) {
        if (!c.tracked) return;
        expect_ = c.se + kPeriod;
        if (!checked && !same(callCode_, kCode)) return;  // a sync where the frame should be, but not its frame
        if (!checked) stats_.ccOnly++;
        syncs_++;
        syncDc_.store(dc_, std::memory_order_relaxed);
        callLevel_ = level_;
        callDc_ = dc_;
        callMu_ = mu_;
        if (takeIds(ok, fn, id) && !called_.empty()) {
            std::lock_guard<std::mutex> l(mtx_);
            pushOut({Event::Ids, called_, calling_});
        }
        lastFrame_ = c.se;
        play(v);
        return;
    }
    if (c.tracked && startCode_ >= 0 && std::llabs(c.se - startAt_) <= kTrackWin) {
        // the frame a start waits for (after a frame whose CCH passed, or after a header)
        const bool match = same(startCode_, kCode);
        if (startHdr_ && firstAt_ < 0 && !checked && match && knownCode(startCode_)) {
            // first frame after a header with its channel code: one more frame decides
            first_ = v;
            firstAt_ = c.se;
            expect_ = startAt_ = c.se + kPeriod;
            stats_.ccOnly++;
            return;
        }
        // a frame right after a header starts the call only by its CCH (a code alone: see above);
        // two frames that only share their code must not be the same frame twice (see differ)
        if (checked || (match && firstAt_ >= 0 && (!startHdr_ || differ(voiceBack(1), v)))) {
            if (!checked) stats_.ccOnly++;
            if (startHdr_ && firstAt_ < 0) forgetIds();
            takeIds(ok, fn, id);
            startCall(firstAt_ >= 0 ? &first_ : nullptr, v, firstAt_ >= 0 ? 2 : 1, same(startCode_, kCode) ? startCode_ : code, c.se);
            return;
        }
        firstAt_ = -1;
        startCode_ = -1;
    }
    if (!checked) {
        // Three frames one period apart with the same channel code, one of the codes of the
        // standard, and voice that differs from frame to frame: a call whose CCHs cannot be read.
        // The two frames before this one are looked up in the history (sync, code, voice).
        if ((startCode_ >= 0 && !startHdr_) || !knownCode(code)) return;
        for (int k = 1; k <= 2; k++) {
            const int64_t at = c.se - k * kPeriod;
            float best = 0;
            int64_t e = -1;
            // a call keeps its symbol clock: the earlier syncs lie a whole number of periods back
            for (int64_t t = at - kSps / 4; t <= at + kSps / 4; t++) {
                float cv, r = match(t, kSyncFs2, 12, &cv);
                if (r > kTrack && cv > best) { best = cv; e = t; }
            }
            if (e < 0) return;
            const Cand p = measure(e, kSyncFs2, 12, false, false);
            syncEnd_ = p.se; dc_ = p.dc; mu_ = p.mu;
            const int pc = codeAt(kFrameCode);
            // its voice read exactly k periods back with this frame's level, DC and timing: a
            // signal that repeats itself reads the same there, a call does not
            syncEnd_ = c.se; dc_ = c.dc; mu_ = c.mu;
            if (pc != code || !differ(voiceBack(k), v)) return;
        }
        stats_.ccOnly++;
        forgetIds();
        startCall(nullptr, v, 3, code, c.se);
        return;
    }
    // a start that waits already: a frame start goes on waiting, a header start yields to this frame
    if (startCode_ >= 0 && !startHdr_) return;
    // possibly the first frame of a call: keep it, the next one decides
    forgetIds();
    takeIds(ok, fn, id);
    firstAt_ = c.se;
    first_ = v;
    startCode_ = code;
    startHdr_ = false;
    expect_ = startAt_ = c.se + kPeriod;
}

// VoiceStart with the voice of the frames that started it; [frames] of them passed their checks.
void DpmrDecoder::startCall(const Voice* first, const Voice& v, int frames, int code, int64_t se) {
    callCode_ = code;
    callLevel_ = level_;
    callDc_ = dc_;
    callMu_ = mu_;
    inCall_ = true;
    syncs_ += frames;  // the channel scan counts frames that passed their checks
    syncDc_.store(dc_, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> l(mtx_);
        pushOut({Event::VoiceStart, called_, calling_});
    }
    if (first) play(*first);
    play(v);
    firstAt_ = -1;
    startCode_ = -1;
    lastFrame_ = se;
    expect_ = se + kPeriod;
    bestEnd_ = bestHdrEnd_ = -1;  // the blind search rests during the call; nothing of it is left
    bestCorr_ = bestHdr_ = 0;
}

// The eight AMBE frames of the frame pair behind syncEnd_ (with its level, DC and timing).
void DpmrDecoder::readVoice(Voice& v) const {
    auto tch = [&](int from, char f[4][24]) {
        memset(f, 0, 4 * 24);
        for (int t = 0; t < 36; t++) {
            int dbt = dibitAt(from + t);
            f[DmrDecoder::rW[t]][DmrDecoder::rX[t]] = (char)((dbt >> 1) & 1);
            f[DmrDecoder::rY[t]][DmrDecoder::rZ[t]] = (char)(dbt & 1);
        }
    };
    for (int k = 0; k < 4; k++) tch(1 + 36 + 36 * k, v.f[k]);
    for (int k = 0; k < 4; k++) tch(1 + 36 + 144 + 12 + 36 + 36 * k, v.f[4 + k]);
}

// The voice exactly k periods before the frame behind syncEnd_, read with its level, DC and timing:
// a signal that repeats itself reads the same there, a call does not.
DpmrDecoder::Voice DpmrDecoder::voiceBack(int k) {
    const int64_t se = syncEnd_;
    syncEnd_ = se - k * kPeriod;
    Voice v;
    readVoice(v);
    syncEnd_ = se;
    return v;
}

// Voice changes from frame to frame: two frames of a call agree in about half of their 576 voice
// bits. A signal that repeats every 80 or 160 ms (data, an idle NXDN carrier) agrees in nearly all
// of them and can show a sync and a channel code at the same place every time.
bool DpmrDecoder::differ(const Voice& a, const Voice& b) {
    int same = 0;
    for (int k = 0; k < 8; k++)
        for (int t = 0; t < 36; t++) {
            same += a.f[k][DmrDecoder::rW[t]][DmrDecoder::rX[t]] == b.f[k][DmrDecoder::rW[t]][DmrDecoder::rX[t]];
            same += a.f[k][DmrDecoder::rY[t]][DmrDecoder::rZ[t]] == b.f[k][DmrDecoder::rY[t]][DmrDecoder::rZ[t]];
        }
    return same < 576 * 2 / 3;
}

void DpmrDecoder::play(const Voice& v) {
    if (sink_) for (int k = 0; k < 8; k++) sink_(1, v.f[k]);
}

// Confirms ID halves of the CCHs that passed; true when an ID changed.
bool DpmrDecoder::takeIds(const bool ok[2], const int fn[2], const uint32_t id[2]) {
    bool changed = false;
    for (int h = 0; h < 2; h++) {
        if (!ok[h]) continue;
        const int f = fn[h];
        if (idCand_[f] != (int64_t)id[h]) {  // first time: remember, confirm next time
            idCand_[f] = id[h];
            continue;
        }
        if (!idOk_[f] || idPart_[f] != id[h]) changed = true;
        idPart_[f] = id[h];
        idOk_[f] = true;
    }
    if (idOk_[0] && idOk_[1]) called_ = idString(idPart_[0] << 12 | idPart_[1]);
    if (idOk_[2] && idOk_[3]) calling_ = idString(idPart_[2] << 12 | idPart_[3]);
    return changed;
}

std::vector<DpmrDecoder::Event> DpmrDecoder::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Event> r;
    r.swap(out_);
    return r;
}
