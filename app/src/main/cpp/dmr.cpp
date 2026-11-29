// SPDX-License-Identifier: GPL-2.0-or-later
// DMR decoder, see dmr.h.
#include "dmr.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr int kSps = 10;          // 48 kHz / 4800 Bd
constexpr long kHist = 16384;
// Longest look-back from a sync end: the first CACH symbol (12 + 77 symbols before it) and one
// more sample for the interpolation in dibitAt().
constexpr long kLookBack = (12 + 77) * kSps + 1;
constexpr int kSlotPeriod = 2880; // 288 symbols = 60 ms: next burst of the same slot
// parity patterns (4 bits, MSB = first parity bit) of each data bit, from the generator matrices
const uint8_t kP1511[11] = {0b1001, 0b1101, 0b1111, 0b1110, 0b0111, 0b1010, 0b0101, 0b1011, 0b1100, 0b0110, 0b0011};
const uint8_t kP74[4] = {0b101, 0b111, 0b110, 0b011};
const uint8_t kP139[9] = {0b1111, 0b1110, 0b0111, 0b1010, 0b0101, 0b1011, 0b1100, 0b0110, 0b0011};

// single error correction of an (n, n-4) Hamming word given the parity patterns
bool hammingFix(uint8_t* w, int k, const uint8_t* pat) {
    uint8_t calc = 0, rx = 0;
    for (int i = 0; i < k; i++) if (w[i]) calc ^= pat[i];
    for (int j = 0; j < 4; j++) rx |= (uint8_t)(w[k + j] << (3 - j));
    uint8_t syn = calc ^ rx;
    if (!syn) return true;
    for (int i = 0; i < k; i++) if (pat[i] == syn) { w[i] ^= 1; return true; }
    for (int j = 0; j < 4; j++) if (syn == (1 << (3 - j))) { w[k + j] ^= 1; return true; }
    return false;
}
}  // namespace

const char* const DmrDecoder::kSync[8] = {
    "313333111331131131331131",  // BS data
    "131111333113313313113313",  // BS voice
    "311131133313133331131113",  // MS data
    "133313311131311113313331",  // MS voice
    "331333313111313133311111",  // direct mode TS1 data
    "113111131333131311133333",  // direct mode TS1 voice
    "311311111333113333133311",  // direct mode TS2 data
    "133133333111331111311133",  // direct mode TS2 voice
};
const int DmrDecoder::rW[36] = {0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2};
const int DmrDecoder::rX[36] = {23, 10, 22, 9, 21, 8, 20, 7, 19, 6, 18, 5, 17, 4, 16, 3, 15, 2, 14, 1, 13, 0, 12, 10, 11, 9, 10, 8, 9, 7, 8, 6, 7, 5, 6, 4};
const int DmrDecoder::rY[36] = {0, 2, 0, 2, 0, 2, 0, 2, 0, 3, 0, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3};
const int DmrDecoder::rZ[36] = {5, 3, 4, 2, 3, 1, 2, 0, 1, 13, 0, 12, 22, 11, 21, 10, 20, 9, 19, 8, 18, 7, 17, 6, 16, 5, 15, 4, 14, 3, 13, 2, 12, 1, 11, 0};

const int DmrDecoder::kCachInterleave[24] = {0, 7, 8, 9, 1, 10, 11, 12, 2, 13, 14, 15, 3, 16, 4, 17, 18, 19, 5, 20, 21, 22, 6, 23};

void DmrDecoder::hamming74(const uint8_t* d, uint8_t* p) {
    uint8_t v = 0;
    for (int i = 0; i < 4; i++) if (d[i]) v ^= kP74[i];
    for (int j = 0; j < 3; j++) p[j] = (v >> (2 - j)) & 1;
}

// The 12 CACH symbols before a repeater burst carry the TACT word (AT, TC = time slot of this
// burst, LCSS) protected by Hamming(7,4).
int DmrDecoder::cachSlot(long se) const {
    uint8_t c[24];
    for (int i = 0; i < 12; i++) {
        int d = dibitAt(se + (i - 12 - 77) * kSps);
        c[kCachInterleave[2 * i]] = (uint8_t)((d >> 1) & 1);
        c[kCachInterleave[2 * i + 1]] = (uint8_t)(d & 1);
    }
    uint8_t p[3];
    hamming74(c, p);
    int syn = (p[0] ^ c[4]) << 2 | (p[1] ^ c[5]) << 1 | (p[2] ^ c[6]);
    if (syn) {  // single error: in data (flip) or parity (ignore)
        int bad = -1;
        for (int i = 0; i < 4; i++) if (kP74[i] == syn) bad = i;
        if (bad < 0 && syn != 4 && syn != 2 && syn != 1) return 0;
        if (bad >= 0) c[bad] ^= 1;
    }
    return c[1] + 1;
}

void DmrDecoder::hamming1511(const uint8_t* d, uint8_t* p) {
    uint8_t v = 0;
    for (int i = 0; i < 11; i++) if (d[i]) v ^= kP1511[i];
    for (int j = 0; j < 4; j++) p[j] = (v >> (3 - j)) & 1;
}

void DmrDecoder::hamming139(const uint8_t* d, uint8_t* p) {
    uint8_t v = 0;
    for (int i = 0; i < 9; i++) if (d[i]) v ^= kP139[i];
    for (int j = 0; j < 4; j++) p[j] = (v >> (3 - j)) & 1;
}

// BPTC(196,96): de-interleave (bit i goes to 13*i mod 196), 13x15 matrix after the first
// reserved bit, rows Hamming(15,11), columns Hamming(13,9), two passes.
bool DmrDecoder::bptcDecode(const uint8_t in[196], uint8_t out[96]) {
    uint8_t d[196];
    for (int i = 0; i < 196; i++) d[(13 * i) % 196] = in[i] & 1;
    uint8_t m[13][15];
    for (int k = 1, r = 0; r < 13; r++) for (int c = 0; c < 15; c++) m[r][c] = d[k++];
    bool ok = true;
    for (int pass = 0; pass < 2; pass++) {
        ok = true;
        for (int r = 0; r < 13; r++) ok &= hammingFix(m[r], 11, kP1511);
        for (int c = 0; c < 15; c++) {
            uint8_t col[13];
            for (int r = 0; r < 13; r++) col[r] = m[r][c];
            ok &= hammingFix(col, 9, kP139);
            for (int r = 0; r < 13; r++) m[r][c] = col[r];
        }
        if (ok) break;
    }
    int k = 0;
    for (int c = 3; c < 11; c++) out[k++] = m[0][c];
    for (int r = 1; r < 9; r++) for (int c = 0; c < 11; c++) out[k++] = m[r][c];
    return ok;
}

// sync words as +1/-1 (built once from kSync)
const DmrDecoder::Signs DmrDecoder::kSign = [] {
    Signs s{};
    for (int t = 0; t < 8; t++) for (int k = 0; k < 24; k++) s[t][k] = kSync[t][k] == '1' ? 1.f : -1.f;
    return s;
}();

void DmrDecoder::reset() {
    hist_.assign(kHist, 0.f);
    head_ = 0;
    dc_ = 0;
    level_ = 1;
    bestEnd_ = -1;
    bestCorr_ = 0;
    pending_.clear();
    for (int s = 0; s < 3; s++) { voiceLeft_[s] = 0; inCall_[s] = false; }
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
}

float DmrDecoder::sampleAt(long pos) const { return hist_[(size_t)(pos % kHist)]; }

// raw correlation of the 24 symbols ending at `end` with sync word `type`
float DmrDecoder::corrAt(long end, int type) const {
    float c = 0;
    for (int k = 0; k < 24; k++) {
        float s = sampleAt(end - (23 - k) * kSps);
        c += kSync[type][k] == '1' ? s : -s;
    }
    return c;
}

int DmrDecoder::dibitAt(long pos) const {
    // linear interpolation at the refined symbol centre
    float a = sampleAt(pos), b = mu_ >= 0 ? sampleAt(pos + 1) : sampleAt(pos - 1);
    float x = a + (b - a) * std::fabs(mu_);
    float v = (x - dc_) / level_;
    if (invert_) v = -v;
    if (v > 2.f / 3) return 1;   // +3
    if (v > 0) return 0;         // +1
    if (v > -2.f / 3) return 2;  // -1
    return 3;                    // -3
}

void DmrDecoder::feed(const float* x, size_t n) {
    if (hist_.empty()) reset();
    for (size_t i = 0; i < n; i++) {
        hist_[(size_t)(head_ % kHist)] = x[i];
        long end = head_;
        head_++;
        // no sync before a whole burst and its CACH are in the history: after reset() the reads
        // before the sync would otherwise go below sample 0 (outside hist_)
        if (end >= kLookBack) checkSync(end);
        for (size_t p = 0; p < pending_.size();) {
            if (pending_[p].due <= end) {
                Pending q = pending_[p];
                pending_.erase(pending_.begin() + (long)p);
                processBurst(q.syncEnd, q.type, q.voice, q.slot);
            } else {
                p++;
            }
        }
        // a call without terminator ends after 0.5 s without voice
        if ((end & 1023) == 0) {
            for (int s = 0; s < 3; s++) {
                if (inCall_[s] && end - lastVoice_[s] > 24000) {
                    inCall_[s] = false;
                    std::lock_guard<std::mutex> l(mtx_);
                    out_.push_back({Event::VoiceEnd, s});
                }
            }
        }
    }
}

// Correlation of the last 24 symbols with each sync word; the best match over a few samples
// gives the symbol timing, a line fit through the sync symbols the DC offset and the level.
void DmrDecoder::checkSync(long end) {
    if (bestEnd_ >= 0 && end - bestEnd_ > 3) {
        long se = bestEnd_;
        int type = bestType_;
        bestEnd_ = -1;
        bestCorr_ = 0;
        // fractional peak of the correlation (parabola through the three best samples)
        float cm = corrAt(se - 1, type), c0 = corrAt(se, type), cp = corrAt(se + 1, type);
        float den = cm - 2 * c0 + cp;
        float mu = std::fabs(den) > 1e-9f ? std::clamp(0.5f * (cm - cp) / den, -0.5f, 0.5f) : 0.f;
        // levels from the sync symbols
        float sp = 0, ss = 0, spp = 0, sps = 0;
        for (int k = 0; k < 24; k++) {
            float p = kSync[type][k] == '1' ? 1.f : -1.f;
            float s = sampleAt(se - (23 - k) * kSps);
            sp += p; ss += s; spp += p * p; sps += p * s;
        }
        float L = (sps - sp * ss / 24) / (spp - sp * sp / 24);
        if (L < 1e-6f) return;
        float dc = (ss - L * sp) / 24;
        // every sync symbol must really sit at +3 or -3 (rejects payload that only correlates)
        for (int k = 0; k < 24; k++) {
            float p = kSync[type][k] == '1' ? 1.f : -1.f;
            if (std::fabs(sampleAt(se - (23 - k) * kSps) - dc - L * p) > 0.6f * L) return;
        }
        invert_ = false;
        level_ = L;
        dc_ = dc;
        mu_ = mu;
        syncs_++;
        // a real sync replaces a scheduled voice burst at the same place
        pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const Pending& q) { return std::labs(q.syncEnd - se) < 100; }),
                       pending_.end());
        pending_.push_back({se + 54 * kSps + 5, se, type, (type & 1) != 0, 0});
        return;
    }
    if (bestEnd_ < 0 && !pending_.empty()) {
        // inside an already found burst no new search (saves time, avoids double hits)
        for (auto& q : pending_) if (q.type >= 0 && end - q.syncEnd < 77 * kSps && end > q.syncEnd) return;
    }
    // the 24 symbol samples, without their mean, and their absolute sum: once for all 8 words
    float v[24], mean = 0, a = 0;
    for (int k = 0; k < 24; k++) mean += (v[k] = sampleAt(end - (23 - k) * kSps));
    mean /= 24;
    for (int k = 0; k < 24; k++) a += std::fabs(v[k] -= mean);
    if (a <= 1e-9f) return;
    for (int t = 0; t < 8; t++) {
        float c = 0;
        for (int k = 0; k < 24; k++) c += kSign[t][k] * v[k];
        // only the normal polarity: the data sync words are the inverted voice sync words
        float sum = c / a;
        // gate on the shape (normalised), pick the timing by the energy (raw correlation)
        if (sum > 0.88f && c > bestCorr_) {
            bestCorr_ = c;
            bestEnd_ = end;
            bestType_ = t;
        }
    }
}

void DmrDecoder::processBurst(long se, int type, bool scheduledVoice, int slotHint) {
    // time slot: given in direct mode, otherwise from the 60 ms rhythm of the bursts
    int slot = 1;
    int cs = (type < 2) ? cachSlot(se) : 0;  // repeater bursts (and scheduled voice) have a CACH
    if (type < 0) slot = cs ? cs : slotHint;
    else if (type == 6 || type == 7) slot = 2;
    else if (cs) slot = cs;
    else if (type < 4) {
        long d = slotRef_ < 0 ? 0 : ((se - slotRef_) % kSlotPeriod + kSlotPeriod) % kSlotPeriod;
        slot = (d > kSlotPeriod / 4 && d < 3 * kSlotPeriod / 4) ? 2 : 1;
        slotRef_ = slot == 1 ? se : se - kSlotPeriod / 2;  // follows a slow clock drift
    }
    if (scheduledVoice || (type & 1)) {
        if (type >= 0) {          // superframe start (burst A)
            voiceSync_[slot] = se;
            voiceLeft_[slot] = 5;
        }
        voiceBurst(se, slot);
        if (voiceLeft_[slot] > 0) {
            voiceLeft_[slot]--;
            long next = se + kSlotPeriod;
            pending_.push_back({next + 54 * kSps + 5, next, -1, true, slot});
        }
        return;
    }
    // data burst: slot type + BPTC info
    auto bits = [&](int dibitFrom, int dibitTo, std::vector<uint8_t>& v) {
        for (int j = dibitFrom; j < dibitTo; j++) {
            int d = dibitAt(se + (j - 77) * kSps);
            v.push_back((d >> 1) & 1);
            v.push_back(d & 1);
        }
    };
    std::vector<uint8_t> st, info;
    bits(49, 54, st);
    bits(78, 83, st);
    bits(0, 49, info);
    bits(83, 132, info);
    int cc = st[0] << 3 | st[1] << 2 | st[2] << 1 | st[3];
    int dt = st[4] << 3 | st[5] << 2 | st[6] << 1 | st[7];
    if (dt != 1 && dt != 2) return;  // only Voice LC header / terminator with LC
    uint8_t lc[96];
    if (!bptcDecode(info.data(), lc)) return;
    auto byte = [&](int b) { int v = 0; for (int i = 0; i < 8; i++) v = v << 1 | lc[8 * b + i]; return v; };
    Event e;
    e.slot = slot;
    e.colorCode = cc;
    int flco = byte(0) & 0x3F;
    e.group = flco == 0;
    e.dst = (uint32_t)(byte(3) << 16 | byte(4) << 8 | byte(5));
    e.src = (uint32_t)(byte(6) << 16 | byte(7) << 8 | byte(8));
    std::lock_guard<std::mutex> l(mtx_);
    if (dt == 1) {
        e.kind = Event::Header;
        out_.push_back(e);
    } else {
        voiceLeft_[slot] = 0;
        pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const Pending& q) { return q.slot == slot && q.type < 0; }), pending_.end());
        if (inCall_[slot]) {
            inCall_[slot] = false;
            e.kind = Event::VoiceEnd;
            out_.push_back(e);
        }
    }
}

void DmrDecoder::voiceBurst(long se, int slot) {
    char f1[4][24], f2[4][24], f3[4][24];
    auto take = [&](char (*f)[24], int from, int tab0, int count) {
        for (int i = 0; i < count; i++) {
            int d = dibitAt(se + (from + i - 77) * kSps);
            int t = tab0 + i;
            f[rW[t]][rX[t]] = (char)((d >> 1) & 1);
            f[rY[t]][rZ[t]] = (char)(d & 1);
        }
    };
    memset(f1, 0, sizeof f1);
    memset(f2, 0, sizeof f2);
    memset(f3, 0, sizeof f3);
    take(f1, 0, 0, 36);
    take(f2, 36, 0, 18);
    take(f2, 78, 18, 18);
    take(f3, 96, 0, 36);
    lastVoice_[slot] = se;
    if (!inCall_[slot]) {
        inCall_[slot] = true;
        std::lock_guard<std::mutex> l(mtx_);
        out_.push_back({Event::VoiceStart, slot});
    }
    if (sink_) {
        sink_(slot, f1);
        sink_(slot, f2);
        sink_(slot, f3);
    }
}

std::vector<DmrDecoder::Event> DmrDecoder::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Event> r;
    r.swap(out_);
    return r;
}
