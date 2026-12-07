// SPDX-License-Identifier: GPL-2.0-or-later
// dPMR decoder, see dpmr.h.
#include "dpmr.h"
#include "dmr.h"  // AMBE interleave tables (identical in dPMR)
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr int kSps = 20;  // 48 kHz / 2400 Bd
constexpr int64_t kHist = 16384;
constexpr int kFrameSyms = 372;  // symbols after the sync until the next sync
const uint8_t kP128[8] = {0b1110, 0b0111, 0b1010, 0b0101, 0b1011, 0b1100, 0b0110, 0b0011};
}  // namespace

const char* const DpmrDecoder::kSyncFs2 = "113333131331";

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
    hist_.assign(kHist, 0.f);
    head_ = 0;
    bestEnd_ = -1;
    bestCorr_ = 0;
    pending_.clear();
    inCall_ = false;
    forgetIds();
    firstAt_ = -1;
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
    if (inCall_) {
        inCall_ = false;
        std::lock_guard<std::mutex> l(mtx_);
        pushOut({Event::VoiceEnd, called_, calling_});
    }
    forgetIds();
}

void DpmrDecoder::retuned() {
    endCall();
    firstAt_ = -1;
    pending_.clear();
    bestEnd_ = -1;
    bestCorr_ = 0;
}

float DpmrDecoder::sampleAt(double pos) const {
    int64_t i = (int64_t)std::floor(pos);
    float f = (float)(pos - i);
    return hist_[(size_t)(i & (kHist - 1))] * (1 - f) + hist_[(size_t)((i + 1) & (kHist - 1))] * f;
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
        hist_[(size_t)(head_ & (kHist - 1))] = x[i];
        int64_t end = head_++;
        if (end >= 12 * kSps + 2) checkSync(end);
        for (size_t p = 0; p < pending_.size();) {
            if (pending_[p] + (int64_t)kFrameSyms * kSps + 2 <= end) {
                int64_t se = pending_[p];
                pending_.erase(pending_.begin() + (ptrdiff_t)p);
                processFrame(se);
            } else {
                p++;
            }
        }
        if (inCall_ && end - lastFrame_ > 48000 / 2 + (int64_t)kFrameSyms * kSps) endCall();
    }
}

// FS2: 12 symbols of +-3; gate on the normalised correlation, time on the raw one, refine by a
// parabola, then each symbol must sit at +-3 (12 symbols alone would match payload too often).
void DpmrDecoder::checkSync(int64_t end) {
    auto corr = [&](int64_t e, float* norm) {
        float c = 0, a = 0, mean = 0;
        for (int k = 0; k < 12; k++) mean += hist_[(size_t)((e - (11 - k) * kSps) & (kHist - 1))];
        mean /= 12;
        for (int k = 0; k < 12; k++) {
            float s = hist_[(size_t)((e - (11 - k) * kSps) & (kHist - 1))];
            c += kSyncFs2[k] == '1' ? s : -s;
            a += std::fabs(s - mean);
        }
        if (norm) *norm = a > 1e-9f ? (c - 0) / a : 0;
        return c;
    };
    if (bestEnd_ >= 0 && end - bestEnd_ > 3) {
        int64_t se = bestEnd_;
        bestEnd_ = -1;
        bestCorr_ = 0;
        float cm = corr(se - 1, nullptr), c0 = corr(se, nullptr), cp = corr(se + 1, nullptr);
        float den = cm - 2 * c0 + cp;
        float mu = std::fabs(den) > 1e-9f ? std::clamp(0.5f * (cm - cp) / den, -0.5f, 0.5f) : 0.f;
        float sp = 0, ss = 0, spp = 0, sps = 0;
        for (int k = 0; k < 12; k++) {
            float p = kSyncFs2[k] == '1' ? 1.f : -1.f;
            float s = hist_[(size_t)((se - (11 - k) * kSps) & (kHist - 1))];
            sp += p; ss += s; spp += p * p; sps += p * s;
        }
        float L = (sps - sp * ss / 12) / (spp - sp * sp / 12);
        if (L < 1e-6f) return;
        float dc = (ss - L * sp) / 12;
        for (int k = 0; k < 12; k++) {
            float p = kSyncFs2[k] == '1' ? 1.f : -1.f;
            if (std::fabs(hist_[(size_t)((se - (11 - k) * kSps) & (kHist - 1))] - dc - L * p) > 0.45f * L) return;
        }
        // not inside a frame that is already being received
        for (int64_t q : pending_) if (se > q && se < q + (int64_t)kFrameSyms * kSps - 40) return;
        pending_.push_back(se);
        // levels and timing belong to this frame: store with it (frames do not overlap)
        level_ = L;
        dc_ = dc;
        mu_ = mu;
        return;
    }
    float norm;
    float c = corr(end, &norm);
    if (norm > 0.9f && c > bestCorr_) {
        bestCorr_ = c;
        bestEnd_ = end;
    }
}

bool DpmrDecoder::decodeCch(const uint8_t raw[72], int& frameNo, uint32_t& id12) {
    uint8_t b[72], d[72], data[48];
    memcpy(b, raw, 72);
    scramble(b, 72);
    for (int k = 0, i = 0; i < 12; i++) for (int j = 0; j < 6; j++) d[j * 12 + i] = b[k++];  // 6x12 de-interleave
    for (int w = 0; w < 6; w++) {
        uint8_t* cw = &d[w * 12];
        uint8_t p[4];
        hamming128(cw, p);
        int syn = (p[0] ^ cw[8]) << 3 | (p[1] ^ cw[9]) << 2 | (p[2] ^ cw[10]) << 1 | (p[3] ^ cw[11]);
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

// A frame is believed only by its own checks. Twelve symbols of sync match other 4800 bit/s signals
// by chance about once a second (D-STAR), so a call starts only with two frames in a row, one frame
// period apart, each with a CCH that passes Hamming and CRC-7 and carries a frame number that fits
// its place (CCH1: 0 or 2, CCH2: the next one). The voice of the first frame waits for the second.
// Inside a call a frame counts when its CCH passes or when it comes exactly one period after the
// last one (a weak frame of the same transmission).
void DpmrDecoder::processFrame(int64_t se) {
    syncEnd_ = se;
    // symbol k after the sync end: k = 1 is the first symbol of CCH1
    auto bits = [&](int from, int count, uint8_t* out) {
        for (int i = 0; i < count; i++) {
            int dbt = dibitAt(from + i);
            out[2 * i] = (uint8_t)((dbt >> 1) & 1);
            out[2 * i + 1] = (uint8_t)(dbt & 1);
        }
    };
    auto tch = [&](int from, char f[4][24]) {
        memset(f, 0, 4 * 24);
        for (int t = 0; t < 36; t++) {
            int dbt = dibitAt(from + t);
            f[DmrDecoder::rW[t]][DmrDecoder::rX[t]] = (char)((dbt >> 1) & 1);
            f[DmrDecoder::rY[t]][DmrDecoder::rZ[t]] = (char)(dbt & 1);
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
    const int64_t period = (int64_t)(12 + kFrameSyms) * kSps;
    auto follows = [&](int64_t last) { return std::llabs(se - last - period) <= 2 * kSps; };

    Voice v;
    for (int k = 0; k < 4; k++) tch(1 + 36 + 36 * k, v.f[k]);
    for (int k = 0; k < 4; k++) tch(1 + 36 + 144 + 12 + 36 + 36 * k, v.f[4 + k]);

    if (!inCall_) {
        if (!checked) return;
        syncs_++;  // the channel scan counts frames that passed their checks, not bare syncs
        if (!(firstAt_ >= 0 && follows(firstAt_))) {
            // possibly the first frame of a call: keep it, the next one decides
            forgetIds();
            takeIds(ok, fn, id);
            firstAt_ = se;
            first_ = v;
            return;
        }
        firstAt_ = -1;
        takeIds(ok, fn, id);
        inCall_ = true;
        {
            std::lock_guard<std::mutex> l(mtx_);
            pushOut({Event::VoiceStart, called_, calling_});
        }
        lastFrame_ = se;
        play(first_);
        play(v);
        return;
    }
    if (!checked && !follows(lastFrame_)) return;  // a chance sync inside the call, not a frame of it
    syncs_++;
    if (takeIds(ok, fn, id) && !called_.empty()) {
        std::lock_guard<std::mutex> l(mtx_);
        pushOut({Event::Ids, called_, calling_});
    }
    lastFrame_ = se;
    play(v);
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
