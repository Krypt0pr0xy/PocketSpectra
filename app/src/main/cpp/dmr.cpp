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
constexpr long kSlotRefAge = 48000;  // the 60 ms rhythm of a transmission is trusted for 1 s
// A Voice LC header belongs to the voice that starts within 3 s of it (DigitalVoice.kt keeps
// it as long); an older one is of a call that was not heard.
constexpr long kHeaderAge = 3 * 48000;
// Privacy bit of the service options, octet 2 of a call LC (TS 102 361-2 table 7.11: Emergency,
// Privacy, 2 reserved, Broadcast, OVCM, 2 bits priority)
constexpr uint8_t kPrivacy = 0x40;
// parity patterns (4 bits, MSB = first parity bit) of each data bit, from the generator matrices
// (ETSI TS 102 361-1 tables B.15, B.17, B.14)
const uint8_t kP1511[11] = {0b1001, 0b1101, 0b1111, 0b1110, 0b0111, 0b1010, 0b0101, 0b1011, 0b1100, 0b0110, 0b0011};
const uint8_t kP74[4] = {0b101, 0b111, 0b110, 0b011};
const uint8_t kP139[9] = {0b1111, 0b1110, 0b0111, 0b1010, 0b0101, 0b1011, 0b1100, 0b0110, 0b0011};

// Single error correction of an (n, n-4) Hamming word given the parity patterns. True if the
// word was a code word as received; a corrected word only says that it is one bit away from
// some code word (with Hamming(15,11) that holds for every word).
bool hammingFix(uint8_t* w, int k, const uint8_t* pat) {
    uint8_t calc = 0, rx = 0;
    for (int i = 0; i < k; i++) if (w[i]) calc ^= pat[i];
    for (int j = 0; j < 4; j++) rx |= (uint8_t)(w[k + j] << (3 - j));
    uint8_t syn = calc ^ rx;
    if (!syn) return true;
    for (int i = 0; i < k; i++) if (pat[i] == syn) { w[i] ^= 1; return false; }
    for (int j = 0; j < 4; j++) if (syn == (1 << (3 - j))) { w[k + j] ^= 1; return false; }
    return false;
}

// Golay(20,8): the 12 parity bits (first one = MSB) of each of the 8 slot type bits, generator
// matrix of ETSI TS 102 361-1 table B.11
const uint16_t kGolay[8] = {0b001111011010, 0b110110011001, 0b011011001101, 0b001101100111,
                            0b110111000110, 0b101010010111, 0b100100111110, 0b100011101011};

// The 8 data bits of the code word next to the 20 received bits (first bit = bit 19), -1 if none
// is within three bit errors. The matrix is cut from the extended Golay(24,12,8) code, so its
// code words differ in at least 8 bits: up to three errors are corrected, four always noticed.
int golayDecode(uint32_t rx) {
    for (uint32_t d = 0; d < 256; d++) {
        uint32_t cw = d << 12;
        for (int i = 0; i < 8; i++) if (d & (0x80u >> i)) cw ^= kGolay[i];
        if (__builtin_popcount(cw ^ rx) <= 3) return (int)d;
    }
    return -1;
}

// GF(2^8) with x^8 + x^4 + x^3 + x^2 + 1 (TS 102 361-1 formula B.14)
uint8_t gfMul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1) r ^= a;
        b >>= 1;
        a = (uint8_t)((a << 1) ^ ((a & 0x80) ? 0x1D : 0));
    }
    return r;
}

// Reed-Solomon (12,9) of the Full LC: generator (x + a)(x + a^2)(x + a^3) with a = 02 (formula
// B.9), so a code word (first octet = highest power) is zero at a, a^2 and a^3. Detection only:
// the BPTC below has already corrected what it can, and a checksum that also "corrects" would
// let one in 5000 random blocks through instead of one in 16 million.
bool rs129Ok(const uint8_t c[12]) {
    for (uint8_t a = 2, j = 0; j < 3; j++, a = gfMul(a, 2)) {
        uint8_t syn = 0;
        for (int i = 0; i < 12; i++) syn = gfMul(syn, a) ^ c[i];
        if (syn) return false;
    }
    return true;
}

// CRC-CCITT of the PI header (TS 102 361-1 clause B.3.8): remainder of x^16 M(x) by
// x^16 + x^12 + x^5 + 1 from 0000, inverted (formulas B.18 to B.20); the data type's mask
// 6969 (table B.21) lies over it. True if the last two of the 12 octets are that of the first 10.
bool piCrcOk(const uint8_t b[12]) {
    uint16_t crc = 0;
    for (int i = 0; i < 10; i++) {
        crc ^= (uint16_t)(b[i] << 8);
        for (int k = 0; k < 8; k++) crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return (uint16_t)(~crc ^ 0x6969) == (uint16_t)(b[10] << 8 | b[11]);
}

// Quadratic residue (16,7,6): the 9 parity bits (first one = MSB) of each of the 7 EMB data
// bits, generator matrix of ETSI TS 102 361-1 table B.12
const uint16_t kQr[7] = {0b001001111, 0b100011110, 0b110110111, 0b111100010, 0b111001001, 0b011100101, 0b001110011};

// Hamming(16,11,4): the 5 parity bits (first one = MSB) of each data bit, table B.16. All are
// of odd weight: a single bit error gives a syndrome of odd weight (corrected), two bit
// errors one of even weight (noticed).
const uint8_t kP1611[11] = {0b10011, 0b11010, 0b11111, 0b11100, 0b01110, 0b10101, 0b01011, 0b10110, 0b11001, 0b01101, 0b00111};

// One row of the embedded LC block. 0 = code word as received, 1 = one bit corrected,
// 2 = two bit errors (left as it is).
int hamming1611Fix(uint8_t* w) {
    uint8_t syn = 0;
    for (int i = 0; i < 11; i++) if (w[i]) syn ^= kP1611[i];
    for (int j = 0; j < 5; j++) syn ^= (uint8_t)(w[11 + j] << (4 - j));
    if (!syn) return 0;
    for (int i = 0; i < 11; i++) if (kP1611[i] == syn) { w[i] ^= 1; return 1; }
    for (int j = 0; j < 5; j++) if (syn == (1 << (4 - j))) { w[11 + j] ^= 1; return 1; }
    return 2;
}
}  // namespace

// The code has minimum distance 6: up to two bit errors are corrected, three always noticed.
// Of all 16-bit words 27 % are within two bits of a code word, so a "corrected" EMB alone
// proves little; see embedded().
int DmrDecoder::embDecode(uint16_t rx, int* errors) {
    for (int d = 0; d < 128; d++) {
        uint16_t cw = (uint16_t)(d << 9);
        for (int i = 0; i < 7; i++) if (d & (0x40 >> i)) cw ^= kQr[i];
        int e = __builtin_popcount((unsigned)(cw ^ rx));
        if (e <= 2) { *errors = e; return d; }
    }
    return -1;
}

// Embedded LC, ETSI TS 102 361-1 clause B.2.1 and figure B.3: the 128 bits of bursts B-E fill
// a matrix of 8 rows x 16 columns column by column (top to bottom, left to right). Rows 1-7:
// 11 information bits and Hamming(16,11,4) parity; row 8: even parity of each column.
// Information: LC(71)-LC(50) in rows 1-2, then 10 LC bits and one bit of the 5-bit checksum
// per row. Rows are corrected by one bit each; one row with two bit errors is repaired where
// the column parity names exactly its two columns; one odd column with every row a code word
// is a bit error in the parity row. Anything else is not a code word. (The code has minimum
// distance 8; this takes back at most three bit errors, so a wrong block needs five or more.)
// Checksum: sum of the 9 LC octets mod 31 (formula B.26).
int DmrDecoder::embLcDecode(const uint8_t in[128], uint8_t lc[9]) {
    uint8_t m[8][16];
    for (int c = 0; c < 16; c++) for (int r = 0; r < 8; r++) m[r][c] = in[8 * c + r] & 1;
    int two = -1, nTwo = 0;
    for (int r = 0; r < 7; r++) if (hamming1611Fix(m[r]) == 2) { two = r; nTwo++; }
    int odd[16], nOdd = 0;
    for (int c = 0; c < 16; c++) {
        int par = 0;
        for (int r = 0; r < 8; r++) par ^= m[r][c];
        if (par) odd[nOdd++] = c;
    }
    if (nTwo == 1 && nOdd == 2) {
        m[two][odd[0]] ^= 1;
        m[two][odd[1]] ^= 1;
        if (hamming1611Fix(m[two]) != 0) return 1;
    } else if (nTwo || nOdd > 1) {
        return 1;
    }
    uint8_t bits[72];
    int k = 0, cs = 0, sum = 0;
    for (int r = 0; r < 7; r++) {
        for (int c = 0; c < (r < 2 ? 11 : 10); c++) bits[k++] = m[r][c];
        if (r >= 2) cs = cs << 1 | m[r][10];
    }
    for (int i = 0; i < 9; i++) {
        lc[i] = 0;
        for (int j = 0; j < 8; j++) lc[i] = (uint8_t)(lc[i] << 1 | bits[8 * i + j]);
        sum += lc[i];
    }
    return sum % 31 == cs ? 0 : 2;
}

// ETSI TS 102 361-1 table 9.2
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
// burst, LCSS; TS 102 361-1 tables 9.5, 9.24) protected by Hamming(7,4). That code is perfect:
// every 7-bit word is a code word or one bit away from one, so two bit errors come back as a
// "corrected" wrong slot. `clean` tells whether the word arrived as a code word.
int DmrDecoder::cachSlot(long se, bool* clean) const {
    uint8_t c[24];
    for (int i = 0; i < 12; i++) {
        int d = dibitAt(se + (i - 12 - 77) * kSps);
        c[kCachInterleave[2 * i]] = (uint8_t)((d >> 1) & 1);
        c[kCachInterleave[2 * i + 1]] = (uint8_t)(d & 1);
    }
    uint8_t p[3];
    hamming74(c, p);
    int syn = (p[0] ^ c[4]) << 2 | (p[1] ^ c[5]) << 1 | (p[2] ^ c[6]);
    *clean = syn == 0;
    if (syn == kP74[1]) c[1] ^= 1;  // single error in the TC bit; elsewhere it does not matter here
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

// BPTC(196,96), ETSI TS 102 361-1 clause B.1.1: de-interleave (bit i goes to 13*i mod 196, the
// inverse of formula B.1), 13x15 matrix after the first reserved bit, rows Hamming(15,11),
// columns Hamming(13,9). Rows and columns are corrected in turn; the block counts only when a
// whole pass finds every row and every column a code word. (The reserved bits R(0)-R(3), zero
// in the standard, are not looked at: the LC checksum follows, and a radio that sets them
// should not lose its headers.)
bool DmrDecoder::bptcDecode(const uint8_t in[196], uint8_t out[96]) {
    uint8_t d[196];
    for (int i = 0; i < 196; i++) d[(13 * i) % 196] = in[i] & 1;
    uint8_t m[13][15];
    for (int k = 1, r = 0; r < 13; r++) for (int c = 0; c < 15; c++) m[r][c] = d[k++];
    bool clean = false;
    for (int pass = 0; pass < 4 && !clean; pass++) {
        clean = true;
        for (int r = 0; r < 13; r++) clean &= hammingFix(m[r], 11, kP1511);
        for (int c = 0; c < 15; c++) {
            uint8_t col[13];
            for (int r = 0; r < 13; r++) col[r] = m[r][c];
            clean &= hammingFix(col, 9, kP139);
            for (int r = 0; r < 13; r++) m[r][c] = col[r];
        }
    }
    int k = 0;
    for (int c = 3; c < 11; c++) out[k++] = m[0][c];
    for (int r = 1; r < 9; r++) for (int c = 0; c < 11; c++) out[k++] = m[r][c];
    return clean;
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
    slotRef_[0] = slotRef_[1] = -1;
    for (int s = 0; s < 3; s++) { voiceLeft_[s] = 0; inCall_[s] = false; call_[s] = Call(); }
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
                // levels and timing of the sync this burst belongs to (the other slot may carry
                // another transmitter)
                dc_ = q.dc;
                level_ = q.level;
                mu_ = q.mu;
                processBurst(q);
            } else {
                p++;
            }
        }
        // a call without terminator ends after 0.5 s without voice
        if ((end & 1023) == 0) {
            for (int s = 0; s < 3; s++) {
                if (inCall_[s] && end - lastVoice_[s] > 24000) {
                    inCall_[s] = false;
                    call_[s] = Call();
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
        syncs_++;
        // a real sync replaces a scheduled voice burst at the same place
        pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const Pending& q) { return std::labs(q.syncEnd - se) < 100; }),
                       pending_.end());
        pending_.push_back({se + 54 * kSps + 5, se, type, (type & 1) != 0, 0, type, 0, dc, L, mu});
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

// Time slot of a burst with a sync (TS 102 361-1 clauses 4.2 and 4.5, table 9.2):
//   - TDMA direct mode: the sync word itself says slot 1 or 2,
//   - repeater (BS sourced): the TC bit of the CACH before the burst. A TACT word that needed
//     correction is only believed if it agrees with the 60 ms rhythm of the bursts before it,
//   - handheld (MS sourced): there is no CACH, the 2.5 ms before the burst are guard time. The
//     first transmitter heard is called slot 1, one that sends 30 ms beside it slot 2.
int DmrDecoder::slotOf(long se, int type) {
    if (type >= 4) return type < 6 ? 1 : 2;
    long& ref = slotRef_[type < 2 ? 0 : 1];
    int byTime = 0;  // 0 = no rhythm known
    if (ref >= 0 && se - ref < kSlotRefAge) {
        long d = ((se - ref) % kSlotPeriod + kSlotPeriod) % kSlotPeriod;
        byTime = (d > kSlotPeriod / 4 && d < 3 * kSlotPeriod / 4) ? 2 : 1;
    }
    int slot = byTime ? byTime : 1;
    bool sure = true;
    if (type < 2) {
        int tc = cachSlot(se, &sure);
        if (sure || !byTime) slot = tc;
    }
    if (sure) ref = slot == 1 ? se : se - kSlotPeriod / 2;  // follows a slow clock drift
    return slot;
}

void DmrDecoder::processBurst(const Pending& q) {
    const long se = q.syncEnd;
    const int type = q.type;
    // Voice bursts B-F carry no sync: they are in the slot of the burst A that started their
    // superframe. (Reading a CACH for them gave MS sourced and direct mode voice, which have
    // none, a random slot for every burst.)
    const int slot = type < 0 ? q.slot : slotOf(se, type);
    Burst tr{Burst::Voice, se, type, q.origin, slot};
    auto done = [&](Burst::Result r) { tr.result = r; if (trace_) trace_(tr); };
    if (q.voice) {
        if (type >= 0) voiceLeft_[slot] = 5;  // superframe start (burst A)
        tr.index = q.index;
        // a header of a call that was not heard says nothing about this one
        Call& c = call_[slot];
        if (!inCall_[slot] && c.headerAt >= 0 && se - c.headerAt > kHeaderAge) c = Call();
        const bool news = type < 0 && embedded(se, slot, tr);
        tr.privacy = c.encrypted();
        done(Burst::Voice);
        voiceBurst(se, slot);
        if (news) tell(slot, true);
        if (voiceLeft_[slot] > 0) {
            voiceLeft_[slot]--;
            long next = se + kSlotPeriod;
            pending_.push_back({next + 54 * kSps + 5, next, -1, true, slot, q.origin, q.index + 1, q.dc, q.level, q.mu});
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
    // slot type (TS 102 361-1 table 9.4): colour code and data type, protected by Golay(20,8)
    uint32_t rx = 0;
    for (int i = 0; i < 20; i++) rx = rx << 1 | st[i];
    int ccdt = golayDecode(rx);
    if (ccdt < 0) return done(Burst::SlotTypeBad);
    int cc = tr.colorCode = ccdt >> 4, dt = tr.dataType = ccdt & 15;
    if (dt > 2) return done(Burst::OtherData);  // only PI header, Voice LC header, terminator with LC (table 6.1)
    uint8_t lc[96];
    if (!bptcDecode(info.data(), lc)) return done(Burst::BptcBad);
    uint8_t b[12];
    for (int i = 0; i < 12; i++) { b[i] = 0; for (int j = 0; j < 8; j++) b[i] = (uint8_t)(b[i] << 1 | lc[8 * i + j]); }
    Call& c = call_[slot];
    if (dt == 0) {
        // PI header (clause 5.1.2.1, figure 5.6): follows the Voice LC header of a call with
        // privacy; trunked systems send it alone (figure 5.7). Its content is the
        // manufacturer's; that it is there says the voice is encrypted.
        if (!piCrcOk(b)) return done(Burst::CrcBad);
        done(Burst::PiHeader);
        if (cc != c.cc || (!inCall_[slot] && c.headerAt >= 0 && se - c.headerAt > kHeaderAge)) c = Call();
        c.cc = cc;
        c.piAt = c.headerAt = se;
        tell(slot, false);
        return;
    }
    // Full LC: 9 octets and the RS(12,9) checksum under the mask of the data type (table B.21)
    for (int i = 9; i < 12; i++) b[i] ^= dt == 1 ? 0x96 : 0x99;
    if (!rs129Ok(b)) return done(Burst::RsBad);
    Event e;
    e.slot = slot;
    e.colorCode = cc;
    // TS 102 361-2 tables 7.1/7.2: FLCO 0 = group call, 3 = unit to unit; target and source ID
    // follow in octets 3-5 and 6-8. Other LCs have another layout: no IDs taken from them.
    int flco = tr.flco = b[0] & 0x3F;
    tr.fid = b[1];
    e.group = flco == 0;
    if (flco == 0 || flco == 3) {
        tr.dst = e.dst = (uint32_t)(b[3] << 16 | b[4] << 8 | b[5]);
        tr.src = e.src = (uint32_t)(b[6] << 16 | b[7] << 8 | b[8]);
        tr.privacy = (b[2] & kPrivacy) != 0;
    }
    done(Burst::Lc);
    if (flco != 0 && flco != 3 && dt == 1) return;
    std::lock_guard<std::mutex> l(mtx_);
    // a PI header of this call start (the bursts before it; headers may be repeated) stays
    const long piAt = c.cc == cc && c.piAt >= 0 && se - c.piAt < kSlotRefAge / 2 ? c.piAt : -1;
    e.encrypted = tr.privacy || (dt == 1 ? piAt >= 0 : c.encrypted());
    c = Call();
    if (dt == 1) {
        c.cc = cc;
        c.lc = true;
        c.group = e.group;
        c.src = e.src;
        c.dst = e.dst;
        c.encLc = tr.privacy;
        c.piAt = piAt;
        c.headerAt = se;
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

// Embedded signalling of a voice burst B-F (TS 102 361-1 clause 6.1, figure 6.4, table E.6):
// the 48 bits where burst A has its sync are EMB (8 bits) | embedded signalling (32) | EMB (8).
// EMB (table 9.3): colour code (4), PI (1), LCSS (2), QR(16,7,6) parity (9).
//   - Colour code: a call whose colour code is not known takes it from the first EMB received
//     as a code word (of random bits one word in 512 is one). A known colour code changes only
//     with two such EMBs in a row that agree, and then the IDs known so far are dropped: it is
//     another transmitter.
//   - Embedded LC (clause 7.1.3): LCSS (table 9.20) 1 = first, 3 = continuation, 2 = last
//     fragment, on four voice bursts in a row, each with a readable EMB of the same colour code
//     and PI = 0. LCSS 0 is a single fragment (Null message of annex D.1, reverse channel,
//     privacy information of a manufacturer) and PI = 1 reverse channel signalling for the
//     other slot (table 9.19): both are left out and end a started LC.
//   - Full LC (TS 102 361-2 tables 7.1, 7.2): FLCO 0 = group call, 3 = unit to unit, with
//     target and source in octets 3-5 and 6-8; other LCs carry no IDs.
bool DmrDecoder::embedded(long se, int slot, Burst& tr) {
    Call& c = call_[slot];
    uint8_t b[48];
    for (int j = 0; j < 24; j++) {
        int d = dibitAt(se + (j - 23) * kSps);
        b[2 * j] = (uint8_t)((d >> 1) & 1);
        b[2 * j + 1] = (uint8_t)(d & 1);
    }
    unsigned rx = 0;
    for (int i = 0; i < 8; i++) rx = rx << 1 | b[i];
    for (int i = 40; i < 48; i++) rx = rx << 1 | b[i];
    int errors = 0;
    const int emb = embDecode((uint16_t)rx, &errors);
    if (emb < 0) {
        tr.emb = Burst::EmbBad;
        c.nFrag = 0;
        c.ccOther = -1;
        return false;
    }
    const int cc = tr.embCc = emb >> 3, pi = tr.embPi = (emb >> 2) & 1, lcss = tr.lcss = emb & 3;
    tr.emb = errors ? Burst::EmbFixed : Burst::EmbClean;
    bool news = false;
    if (cc == c.cc) {
        c.ccOther = -1;
    } else if (errors) {
        c.ccOther = -1;
    } else if (c.cc < 0 || cc == c.ccOther) {
        news = true;
        if (c.cc >= 0) { c.lc = c.encLc = false; c.src = c.dst = 0; c.group = true; c.piAt = -1; }
        c.cc = cc;
        c.ccOther = -1;
    } else {
        c.ccOther = cc;
    }
    const bool next = c.nFrag > 0 && cc == c.fragCc && std::labs(se - c.fragAt - kSlotPeriod) < kSps;
    if (pi || lcss == 0 || (lcss != 1 && !next) || (lcss == 3 && c.nFrag > 2) || (lcss == 2 && c.nFrag != 3)) {
        c.nFrag = 0;
        return news;
    }
    if (lcss == 1) c.nFrag = 0;
    memcpy(c.frag + 32 * c.nFrag, b + 8, 32);
    c.fragCc = cc;
    c.fragAt = se;
    if (++c.nFrag < 4) return news;
    c.nFrag = 0;
    uint8_t lc[9];
    const int bad = embLcDecode(c.frag, lc);
    Burst t = tr;
    t.result = bad == 0 ? Burst::EmbLc : bad == 1 ? Burst::EmbLcBptc : Burst::EmbLcChecksum;
    if (!bad) {
        t.colorCode = cc;
        t.flco = lc[0] & 0x3F;
        t.fid = lc[1];
        if (t.flco == 0 || t.flco == 3) {
            t.dst = (uint32_t)(lc[3] << 16 | lc[4] << 8 | lc[5]);
            t.src = (uint32_t)(lc[6] << 16 | lc[7] << 8 | lc[8]);
            t.privacy = (lc[2] & kPrivacy) != 0;
        }
    }
    if (trace_) trace_(t);
    // IDs only of a call LC, with the colour code the call has, and not the all-zero block
    if (bad || cc != c.cc || (t.flco != 0 && t.flco != 3) || (t.src == 0 && t.dst == 0)) return news;
    const bool group = t.flco == 0;
    if (!c.lc || c.src != t.src || c.dst != t.dst || c.group != group || c.encLc != t.privacy) news = true;
    c.lc = true;
    c.group = group;
    c.src = t.src;
    c.dst = t.dst;
    c.encLc = t.privacy;
    return news;
}

// Header event with what is known of the call in `slot`: after news from the embedded
// signalling or a PI header
void DmrDecoder::tell(int slot, bool embedded) {
    const Call& c = call_[slot];
    Event e;
    e.kind = Event::Header;
    e.slot = slot;
    e.colorCode = c.cc;
    e.group = c.group;
    e.src = c.src;
    e.dst = c.dst;
    e.embedded = embedded;
    e.encrypted = c.encrypted();
    std::lock_guard<std::mutex> l(mtx_);
    out_.push_back(e);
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
    // an encrypted call: the frames are no speech without the key
    if (sink_ && !call_[slot].encrypted()) {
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
