// SPDX-License-Identifier: GPL-2.0-or-later
// DMR decoder, see dmr.h.
#include "dmr.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {
constexpr int kSps = 10;          // 48 kHz / 4800 Bd
constexpr int64_t kHist = 16384;
// Longest look-back from a sync end: the first CACH symbol (12 + 77 symbols before it) and one
// more sample for the interpolation in dibitAt().
constexpr int64_t kLookBack = (12 + 77) * kSps + 1;
constexpr int kSlotPeriod = 2880; // 288 symbols = 60 ms: next burst of the same slot
constexpr int64_t kSlotRefAge = 48000;  // the 60 ms rhythm of a transmission is trusted for 1 s
// A Voice LC header belongs to the voice that starts within 3 s of it (DigitalVoice.kt keeps
// it as long); an older one is of a call that was not heard.
constexpr int64_t kHeaderAge = 3 * 48000;
// Capacity Plus CSBKs further apart than this are not taken as one sighting after the other:
// a rest channel sends them in its idle bursts many times a second.
constexpr int64_t kCapAge = 30 * 48000;
// After a retune a Capacity Plus CSBK counts only if its burst began this many samples after it:
// the samples still in AnalogRx's filters and decimators then are of the old channel (well under
// 30 ms). kBurstLead: from the first symbol of a data burst to the end of its sync field.
constexpr int64_t kRetuneGuard = 30 * 48, kBurstLead = 77 * 10;
// Fragments of a Capacity Plus status: each must come in the next burst of its time slot (60 ms,
// give or take this many samples), at most this many of them
constexpr int64_t kFragSlack = 100;
constexpr int kMaxFrags = 7;
// The busy list counts as current this long after the complete status it came from: a rest channel
// repeats its status several times a second (both slots, every idle burst), so 5 s without one is
// a fade of many statuses in a row or a channel that has stopped sending them; a call that starts
// or ends meanwhile changes the list, so it is not shown longer. The same 5 s let the list follow
// the other time slot when the followed one sends no status any more.
constexpr int64_t kBusyAge = 5 * 48000;
// Privacy bit of the service options, octet 2 of a call LC (TS 102 361-2 table 7.11: Emergency,
// Privacy, 2 reserved, Broadcast, OVCM, 2 bits priority)
constexpr uint8_t kPrivacy = 0x40;
// A voice transmission is followed along its 60 ms rhythm until this many bursts in a row
// were not confirmed (burst A: its sync; B-F: a readable EMB with the call's colour code). Six
// is one whole superframe: the five EMBs and the sync of a transmitter that is still there
// cannot all fail unless the signal is useless (an EMB is unreadable in 7 % of the bursts at
// 6 % bit errors, where the speech is already broken), and every superframe brings one sync
// the normal search can find again. It is also less than the 0.5 s after which a call
// without voice ends, so a transmitter that left without terminator is given up before that.
constexpr int kMaxMisses = 6;
// An expected burst A counts as found if this many of its 24 sync symbols have the right
// sign (of random symbols 0.08 % do; the data sync words are the inverted voice ones: none).
constexpr int kSyncSigns = 20;
// Symbol timing. Each burst is moved by this share of the timing error measured on its own
// 132 symbols (timingError: at most +-1 sample, so +-0.05 symbols per burst): bursts with a
// sync after the estimate from the sync word, bursts B-F after the timing of the burst before.
// The clock offset between transmitter and receiver (samples per burst, from burst A to burst
// A) is the mean of its first measurements and then follows with kDriftGain.
// Measured with tests/dmr/dmr_test --measure (bit errors of the voice bursts handed out, 5
// calls of 20 s per cell, noise 0.03 / 0.04 on the discriminator; 0 and +-100 ppm):
//   sync word alone, B-F at 60 ms steps (as before)  1.30 / 3.86 %   3.0 / 5.4 %
//   + B-F moved by half their error                  1.09 / 3.15 %   1.3 / 3.5 %
//   + clock offset                                   1.14 / 3.20 %   0.9 / 2.9 %
//   + sync bursts moved by half their error          1.09 / 3.06 %   0.75 / 2.7 %
// (all of the error instead of half: no better anywhere, worse at 0 ppm), and Voice LC headers
// verified of 693 / 477 found at noise 0.04 / 0.05: 627 / 252 without, 651 / 294 with it.
// (That was before the receive filter. With it the same holds at 2.5 times the noise: bit
// errors at 0.075 / 0.10 without any of these steps 0.40 / 1.99 %, with them 0.31 / 1.79 %,
// and none instead of a few at +-100 ppm without noise.)
constexpr float kTimingGain = 0.5f, kDriftGain = 0.1f;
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

// CRC-CCITT of the PI header and the CSBK (TS 102 361-1 clause B.3.8): remainder of x^16 M(x)
// by x^16 + x^12 + x^5 + 1 from 0000, inverted (formulas B.18 to B.20); the data type's mask
// (table B.21: PI header 6969, CSBK A5A5) lies over it. True if the last two of the 12 octets
// are that of the first 10.
bool crcOk(const uint8_t b[12], uint16_t mask) {
    uint16_t crc = 0;
    for (int i = 0; i < 10; i++) {
        crc ^= (uint16_t)(b[i] << 8);
        for (int k = 0; k < 8; k++) crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return (uint16_t)(~crc ^ mask) == (uint16_t)(b[10] << 8 | b[11]);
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
int DmrDecoder::cachSlot(int64_t se, bool* clean) const {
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

// Receive filter, ETSI TS 102 361-1 clause 10.2.2.2: the transmitter shapes its symbols with a
// square root raised cosine filter (flat to 1920 Hz, zero from 2880 Hz: roll-off 0.2 at 4800
// Bd), and the other root is the receiver's: it "rejects noise" and only after it do the
// symbols sit at their levels without disturbing each other. Here as FIR over +-kFirSpan
// symbols at 10 samples per symbol, gain 1 at 0 Hz so that levels and DC offset stay what
// they are. Everything else (sync search, burst positions, levels, timing) works on the
// filtered samples, so the filter's delay of kFirDelay samples is the same for all of it; only
// the times given out (Burst::syncEnd) are put back by it.
// Chosen by measurement (tests/dmr/dmr_test --measure, standard pulses, 2 x 20 s per cell; bit
// errors of the voice at noise 0.04 / 0.06 on the discriminator and, through AnalogRx NFM
// 12.5 kHz, at I/Q noise 0.22 / 0.26 for a carrier of 0.5; headers verified of 300 at 0.07):
//   no filter                   3.2 / 8.6 %    3.5 / 5.5 %    4
//   mean of 3 samples           0.54 / 2.8 %   1.9 / 3.5 %    193
//   mean of 5                   0.10 / 1.0 %   0.44 / 1.06 %  282
//   mean of 7                   0.01 / 0.39 %  0.02 / 0.10 %  295
//   mean of 10 (one symbol)     0.01 / 0.30 %  0.00 / 0.01 %  299
//   root raised cosine, +-2     0.01 / 0.18 %  0 / 0          300
//   root raised cosine, +-3     0.00 / 0.06 %  0 / 0          300
//   root raised cosine, +-4     0.00 / 0.04 %  0 / 0          300
//   root raised cosine, +-6     0.00 / 0.04 %  0 / 0          300
// 81 multiplications per sample at 48 kHz are nothing against the channel filters before it.
namespace {
constexpr int kFirSpan = 4, kFirDelay = kFirSpan * kSps, kFirTaps = 2 * kFirDelay + 1;
// root raised cosine of roll-off a, t in symbols
double rrc(double t, double a) {
    const double pi = 3.14159265358979323846;
    if (std::fabs(t) < 1e-9) return 1 - a + 4 * a / pi;
    if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-9) return a / std::sqrt(2.0) * ((1 + 2 / pi) * std::sin(pi / (4 * a)) + (1 - 2 / pi) * std::cos(pi / (4 * a)));
    return (std::sin(pi * t * (1 - a)) + 4 * a * t * std::cos(pi * t * (1 + a))) / (pi * t * (1 - 16 * a * a * t * t));
}
}  // namespace

void DmrDecoder::reset() {
    syncDc_.store(0, std::memory_order_relaxed);
    fir_.resize(kFirTaps);
    double sum = 0;
    for (int n = 0; n < kFirTaps; n++) sum += rrc((double)(n - kFirDelay) / kSps, 0.2);
    for (int n = 0; n < kFirTaps; n++) fir_[(size_t)n] = (float)(rrc((double)(n - kFirDelay) / kSps, 0.2) / sum);
    memset(raw_, 0, sizeof raw_);
    hist_.assign(kHist, 0.f);
    head_ = 0;
    dc_ = 0;
    level_ = 1;
    bestEnd_ = -1;
    bestCorr_ = 0;
    pending_.clear();
    slotRef_[0] = slotRef_[1] = -1;
    for (int s = 0; s < 3; s++) { chain_[s] = Chain(); inCall_[s] = false; call_[s] = Call(); }
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
    cap_ = CapacityPlus();
    capFresh_ = false;
    capFrom_ = 0;
    for (auto& f : capFrag_) f.n = 0;
}

float DmrDecoder::sampleAt(int64_t pos) const { return hist_[(size_t)(pos & (kHist - 1))]; }

// raw correlation of the 24 symbols ending at `end` with sync word `type`
float DmrDecoder::corrAt(int64_t end, int type) const {
    float c = 0;
    for (int k = 0; k < 24; k++) {
        float s = sampleAt(end - (23 - k) * kSps);
        c += kSync[type][k] == '1' ? s : -s;
    }
    return c;
}

int DmrDecoder::dibitAt(int64_t pos) const {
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
        raw_[head_ & 127] = x[i];
        float y = 0;
        for (int k = 0; k < kFirTaps; k++) y += fir_[(size_t)k] * raw_[(head_ - k) & 127];
        hist_[(size_t)(head_ & (kHist - 1))] = y;
        int64_t end = head_;
        head_++;
        // no sync before a whole burst and its CACH are in the history: after reset() the reads
        // before the sync would otherwise go below sample 0 (outside hist_)
        if (end >= kLookBack) checkSync(end);
        for (size_t p = 0; p < pending_.size();) {
            if (pending_[p].due <= end) {
                Pending q = pending_[p];
                pending_.erase(pending_.begin() + (ptrdiff_t)p);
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
                    endChain(s);
                    std::lock_guard<std::mutex> l(mtx_);
                    Event e;
                    e.kind = Event::VoiceEnd;
                    e.slot = s;
                    pushOut(e);
                }
            }
        }
    }
}

// Correlation of the last 24 symbols with each sync word; the best match over a few samples
// gives the symbol timing, a line fit through the sync symbols the DC offset and the level.
void DmrDecoder::checkSync(int64_t end) {
    if (bestEnd_ >= 0 && end - bestEnd_ > 3) {
        int64_t se = bestEnd_;
        int type = bestType_;
        bestEnd_ = -1;
        bestCorr_ = 0;
        float dc, L, mu;
        if (!measureSync(se, type, &dc, &L, &mu)) return;
        // every sync symbol must really sit at +3 or -3 (rejects payload that only correlates)
        for (int k = 0; k < 24; k++) {
            float p = kSync[type][k] == '1' ? 1.f : -1.f;
            if (std::fabs(sampleAt(se - (23 - k) * kSps) - dc - L * p) > 0.6f * L) return;
        }
        syncs_++;
        syncDc_.store(dc, std::memory_order_relaxed);
        const int64_t due = se + 54 * kSps + 5;
        if (type & 1) {
            // a voice sync replaces a scheduled voice burst at the same place: burst A
            pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const Pending& q) { return std::llabs(q.syncEnd - se) < 100; }),
                           pending_.end());
        } else {
            // A data sync where a voice burst is expected: the data burst is read first. If it
            // is a verified header or terminator it ends the voice there; if not, the place
            // counts as a missed voice burst and the transmission is followed on.
            pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const Pending& q) { return q.type >= 0 && std::llabs(q.syncEnd - se) < 100; }),
                           pending_.end());
            for (auto& q : pending_)
                if (q.type < 0 && std::llabs(q.syncEnd - se) < 100) { q.shadow = true; q.due = std::max(q.due, due + 1); }
        }
        pending_.push_back({due, se, type, (type & 1) != 0, 0, type, 0, false, dc, L, mu});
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

// Timing and levels of the sync word `type` ending at sample `se`: fractional peak of the
// correlation (parabola through three samples), DC offset and level of +-3 by a line fit
// through the 24 symbols. False if the level comes out below nothing.
bool DmrDecoder::measureSync(int64_t se, int type, float* dc, float* level, float* mu) const {
    float cm = corrAt(se - 1, type), c0 = corrAt(se, type), cp = corrAt(se + 1, type);
    float den = cm - 2 * c0 + cp;
    *mu = std::fabs(den) > 1e-9f ? std::clamp(0.5f * (cm - cp) / den, -0.5f, 0.5f) : 0.f;
    float sp = 0, ss = 0, spp = 0, sps = 0;
    for (int k = 0; k < 24; k++) {
        float p = kSync[type][k] == '1' ? 1.f : -1.f;
        float s = sampleAt(se - (23 - k) * kSps);
        sp += p; ss += s; spp += p * p; sps += p * s;
    }
    float L = (sps - sp * ss / 24) / (spp - sp * sp / 24);
    if (L < 1e-6f) return false;
    *level = L;
    *dc = (ss - L * sp) / 24;
    return true;
}

// Burst A of a transmission that is being followed, where the search found no sync (it wants
// every symbol within 0.6 of its level: at a noise that still lets the speech through, a
// third of the sync words fail that). Looked for only within two samples of the expected
// place: the best correlation there counts if kSyncSigns of the 24 symbols have the right sign
// against the DC offset so far and the level fits. Then timing and levels are taken from it
// as from a found sync.
bool DmrDecoder::expectedSync(Pending& q) {
    int64_t best = q.syncEnd;
    float bc = -1e30f;
    for (int64_t d = -2; d <= 2; d++) {
        float c = corrAt(q.syncEnd + d, q.origin);
        if (c > bc) { bc = c; best = q.syncEnd + d; }
    }
    int signs = 0;
    for (int k = 0; k < 24; k++) signs += (sampleAt(best - (23 - k) * kSps) > q.dc) == (kSync[q.origin][k] == '1');
    float dc, L, mu;
    if (signs < kSyncSigns || !measureSync(best, q.origin, &dc, &L, &mu) || L < 0.5f * q.level || L > 2 * q.level) return false;
    q.syncEnd = best;
    q.dc = dc;
    q.level = L;
    q.mu = mu;
    return true;
}

// How far (in samples, + = later) the symbols of the burst around `se` are from where dc_,
// level_ and mu_ put them: the squared distance of all 132 symbols from their nearest level,
// taken one sample early, in place and one sample late, and the minimum of the parabola
// through the three. Within +-1 sample (a tenth of a symbol).
float DmrDecoder::timingError(int64_t se) const {
    float J[3] = {0, 0, 0};
    for (int o = 0; o < 3; o++)
        for (int j = 0; j < 132; j++) {
            const int64_t pos = se + (j - 77) * kSps + (o - 1);
            const float a = sampleAt(pos), b = mu_ >= 0 ? sampleAt(pos + 1) : sampleAt(pos - 1);
            const float v = std::fabs((a + (b - a) * std::fabs(mu_) - dc_) / level_);
            const float e = v - (v > 2.f / 3 ? 1.f : 1.f / 3);
            J[o] += e * e;
        }
    const float den = J[0] - 2 * J[1] + J[2];
    return den > 1e-9f ? std::clamp(0.5f * (J[0] - J[2]) / den, -1.f, 1.f) : 0.f;
}

// Stops following the voice transmission of a slot
void DmrDecoder::endChain(int slot) {
    chain_[slot] = Chain();
    pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const Pending& q) { return q.slot == slot && q.type < 0; }), pending_.end());
}

// Schedules the voice burst that follows `from` in its slot 60 ms later
void DmrDecoder::expect(const Pending& from, int slot, int origin, int index) {
    const double t = (double)from.syncEnd + from.mu + kSlotPeriod + chain_[slot].drift;
    const int64_t se = llround(t);
    pending_.push_back({se + 54 * kSps + 8, se, -1, true, slot, origin, index, false, from.dc, from.level, (float)(t - (double)se)});
}

// Time slot of a burst with a sync (TS 102 361-1 clauses 4.2 and 4.5, table 9.2):
//   - TDMA direct mode: the sync word itself says slot 1 or 2,
//   - repeater (BS sourced): the TC bit of the CACH before the burst. A TACT word that needed
//     correction is only believed if it agrees with the 60 ms rhythm of the bursts before it,
//   - handheld (MS sourced): there is no CACH, the 2.5 ms before the burst are guard time. The
//     first transmitter heard is called slot 1, one that sends 30 ms beside it slot 2.
int DmrDecoder::slotOf(int64_t se, int type) {
    if (type >= 4) return type < 6 ? 1 : 2;
    int64_t& ref = slotRef_[type < 2 ? 0 : 1];
    int byTime = 0;  // 0 = no rhythm known
    if (ref >= 0 && se - ref < kSlotRefAge) {
        int64_t d = ((se - ref) % kSlotPeriod + kSlotPeriod) % kSlotPeriod;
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
    const int64_t se = q.syncEnd;
    const int type = q.type;
    // Voice bursts B-F carry no sync: they are in the slot of the burst A that started their
    // superframe. (Reading a CACH for them gave MS sourced and direct mode voice, which have
    // none, a random slot for every burst.)
    const int slot = type < 0 ? q.slot : slotOf(se, type);
    if (type >= 0) mu_ += kTimingGain * timingError(se);
    Burst tr{Burst::Voice, se - kFirDelay, type, q.origin, slot};
    auto done = [&](Burst::Result r) {
        tr.result = r;
        if (r != Burst::SlotTypeBad && (r != Burst::Voice || tr.emb >= Burst::EmbFixed)) checked_++;
        if (trace_) trace_(tr);
    };
    if (q.voice) {
        // Voice chain: a burst A with a found sync starts a superframe as ever, and its bursts
        // B-F are taken at their time and handed out whatever they hold. But the transmission
        // is followed beyond that superframe: the next burst A is expected 60 ms after burst
        // F, and where its sync is not found (expectedSync) the superframe is read all the
        // same. Of such a superframe only confirmed bursts are handed out: burst A by its sync
        // symbols, B-F by an EMB that is readable (QR code) and carries the call's colour
        // code. kMaxMisses unconfirmed bursts in a row end it.
        Chain& ch = chain_[slot];
        Call& c = call_[slot];
        tr.index = q.index;
        // a header of a call that was not heard says nothing about this one
        if (!inCall_[slot] && c.headerAt >= 0 && se - c.headerAt > kHeaderAge) c = Call();
        Pending n = q;  // timing and levels as this burst is read: the next one starts from them
        bool confirmed = true, news = false;
        int index = q.index;
        if (type >= 0) {
            ch.synced = true;
            n.mu = mu_;
        } else if (q.shadow) {
            // a data burst sits here (and did not end the call): no voice burst
            ch.sinceA++;
            if (++ch.misses >= kMaxMisses) return endChain(slot);
            return expect(n, slot, q.origin, index == 0 ? 0 : (index + 1) % 6);
        } else if (index == 0) {
            ch.synced = false;
            confirmed = expectedSync(n);
            tr.syncEnd = n.syncEnd - kFirDelay;
            dc_ = n.dc;
            level_ = n.level;
            mu_ = n.mu;
        } else {
            // the timing moves on with the burst only if its EMB confirms it
            mu_ += kTimingGain * timingError(se);
            news = embedded(se, slot, tr);
            confirmed = tr.emb >= Burst::EmbFixed && (c.cc < 0 || tr.embCc == c.cc);
            if (confirmed) {
                n.mu = mu_;
                // the LC starts on burst B and ends on burst E (clause 7.1.3): puts a
                // superframe right that is being read without its burst A
                if (!ch.synced && tr.embPi == 0 && (tr.lcss == 1 || tr.lcss == 2)) tr.index = index = tr.lcss == 1 ? 1 : 4;
            } else {
                mu_ = q.mu;
            }
        }
        if (index == 0 && confirmed) {
            // the clock offset, from burst A to burst A
            const double t = (double)n.syncEnd + n.mu;
            if (ch.lastA >= 0 && ch.sinceA >= 6 && ch.sinceA <= 18) {
                const float d = std::clamp((float)((t - ch.lastA) / ch.sinceA - kSlotPeriod), -0.5f, 0.5f);
                ch.drift += std::max(kDriftGain, 1.f / (float)++ch.nDrift) * (d - ch.drift);
            }
            ch.lastA = t;
            ch.sinceA = 0;
        }
        ch.sinceA++;
        tr.dropped = !confirmed && !ch.synced;
        tr.privacy = c.encrypted();
        done(Burst::Voice);
        if (!tr.dropped) voiceBurst(n.syncEnd, slot);
        if (news) tell(slot, true);
        if (confirmed) ch.misses = 0;
        else if (++ch.misses >= kMaxMisses) return endChain(slot);
        expect(n, slot, type >= 0 ? type : q.origin, (index + 1) % 6);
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
    // only PI header, Voice LC header, terminator with LC and CSBK (table 6.1)
    if (dt > 3) return done(Burst::OtherData);
    uint8_t lc[96];
    if (!bptcDecode(info.data(), lc)) return done(Burst::BptcBad);
    uint8_t b[12];
    for (int i = 0; i < 12; i++) { b[i] = 0; for (int j = 0; j < 8; j++) b[i] = (uint8_t)(b[i] << 1 | lc[8 * i + j]); }
    if (dt == 3) {
        // CSBK (TS 102 361-2): last block, protect flag, opcode CSBKO (6 bits), feature set ID,
        // 8 octets of data, CRC under the mask A5A5 (TS 102 361-1 table B.21)
        if (!crcOk(b, 0xA5A5)) return done(Burst::CrcBad);
        tr.csbko = b[0] & 0x3F;
        tr.fid = b[1];
        done(Burst::Csbk);
        capacityPlusCsbk(b, cc, se, slot);
        return;
    }
    Call& c = call_[slot];
    if (dt == 0) {
        // PI header (clause 5.1.2.1, figure 5.6): follows the Voice LC header of a call with
        // privacy; trunked systems send it alone (figure 5.7). Its content is the
        // manufacturer's; that it is there says the voice is encrypted.
        if (!crcOk(b, 0x6969)) return done(Burst::CrcBad);
        done(Burst::PiHeader);
        if (cc != c.cc || (!inCall_[slot] && c.headerAt >= 0 && se - c.headerAt > kHeaderAge)) c = Call();
        c.cc = cc;
        c.piAt = c.headerAt = se;
        tell(slot, false);
        endChain(slot);
        expect(q, slot, type + 1, 0);  // voice follows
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
    const int64_t piAt = c.cc == cc && c.piAt >= 0 && se - c.piAt < kSlotRefAge / 2 ? c.piAt : -1;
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
        pushOut(e);
        // the voice follows: its first burst A is expected even if its sync is not found
        endChain(slot);
        expect(q, slot, type + 1, 0);
    } else {
        endChain(slot);
        if (inCall_[slot]) {
            inCall_[slot] = false;
            e.kind = Event::VoiceEnd;
            pushOut(e);
        }
    }
}

// Talker alias (TS 102 361-2 clause 5.4.3, tables 7.4, 7.5, 7.25, 7.26). The header LC
// carries format (2 bits), length in code units (5) and 49 bits of data, each block 56 bits
// more: one bit stream. Format 0: 7-bit ASCII from the first data bit. Formats 1-3 (ISO 8859,
// taken as part 1; UTF-8; UTF-16BE): the first data bit is reserved, code units of 8 or 16
// bits follow. The result is UTF-8 for the app: control characters and the field separator
// of the JNI record become spaces, what is not a character of the basic plane a question
// mark, the text ends at a NUL.
std::string DmrDecoder::talkerAlias(const uint8_t ta[4][7], unsigned have) {
    if (!(have & 1)) return "";
    const int format = ta[0][0] >> 6, len = (ta[0][0] >> 1) & 31;
    const int unit = format == 0 ? 7 : format == 3 ? 16 : 8, first = format == 0 ? 7 : 8;
    const int parts = (first + unit * len + 55) / 56;
    if (len == 0 || parts > 4) return "";
    for (int i = 0; i < parts; i++) if (!(have >> i & 1)) return "";
    std::vector<unsigned> u;
    for (int n = 0; n < len; n++) {
        unsigned v = 0;
        for (int k = 0; k < unit; k++) {
            const int i = first + n * unit + k;
            v = v << 1 | ((ta[i / 56][i % 56 / 8] >> (7 - i % 8)) & 1u);
        }
        u.push_back(v);
    }
    std::string out;
    auto put = [&](unsigned cp) {
        if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0) || cp == '|') cp = ' ';
        if (cp > 0xFFFF || (cp >= 0xD800 && cp < 0xE000)) cp = '?';
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | cp >> 6); out += (char)(0x80 | (cp & 63)); }
        else { out += (char)(0xE0 | cp >> 12); out += (char)(0x80 | (cp >> 6 & 63)); out += (char)(0x80 | (cp & 63)); }
    };
    for (size_t i = 0; i < u.size() && u[i] != 0; i++) {
        unsigned cp = u[i];
        if (format == 2 && cp >= 0x80) {
            // UTF-8: lead octet and its continuation octets, or a question mark
            const int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : -1;
            cp = more < 0 ? 0x110000 : cp & (0x3Fu >> more);
            for (int k = 0; k < more; k++) {
                if (i + 1 < u.size() && (u[i + 1] & 0xC0) == 0x80) cp = cp << 6 | (u[++i] & 63);
                else { cp = 0x110000; break; }
            }
        } else if (format == 3 && cp >= 0xD800 && cp < 0xDC00 && i + 1 < u.size() && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000) {
            cp = 0x110000;  // a pair of surrogates: one character outside the basic plane
            i++;
        }
        put(cp);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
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
//     target and source in octets 3-5 and 6-8; other LCs carry no IDs. With FID 0: FLCO 4-7
//     talker alias header and blocks (see talkerAlias), FLCO 8 GPS Info (table 7.3: 4 bits
//     reserved, position error, longitude in 360/2^25 degrees and latitude in 180/2^24
//     degrees, both two's complement, clauses 7.2.15-7.2.17; error 7 = position not known).
bool DmrDecoder::embedded(int64_t se, int slot, Burst& tr) {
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
        if (c.cc >= 0) { c.lc = c.encLc = false; c.src = c.dst = 0; c.group = true; c.piAt = -1; c.taHave = 0; c.alias.clear(); c.position = false; }
        c.cc = cc;
        c.ccOther = -1;
    } else {
        c.ccOther = cc;
    }
    const bool next = c.nFrag > 0 && cc == c.fragCc && std::llabs(se - c.fragAt - kSlotPeriod) < kSps;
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
    if (bad || cc != c.cc) return news;  // only with the colour code the call has
    if (t.fid == 0 && t.flco >= 4 && t.flco <= 7) {
        const int part = t.flco - 4;
        if (part == 0 && (c.taHave & 1) && memcmp(c.ta[0], lc + 2, 7)) c.taHave = 0;  // another alias begins
        memcpy(c.ta[part], lc + 2, 7);
        c.taHave |= 1u << part;
        const std::string alias = talkerAlias(c.ta, c.taHave);
        if (!alias.empty() && alias != c.alias) { c.alias = alias; news = true; }
        return news;
    }
    if (t.fid == 0 && t.flco == 8) {
        if ((lc[2] >> 1 & 7) == 7) return news;
        const int32_t lon = (int32_t)((uint32_t)(lc[2] & 1) << 31 | (uint32_t)lc[3] << 23 | (uint32_t)lc[4] << 15 | (uint32_t)lc[5] << 7) >> 7;
        const int32_t lat = (int32_t)((uint32_t)lc[6] << 24 | (uint32_t)lc[7] << 16 | (uint32_t)lc[8] << 8) >> 8;
        const double longitude = lon * (360.0 / 33554432), latitude = lat * (180.0 / 16777216);
        if (!c.position || longitude != c.longitude || latitude != c.latitude) news = true;
        c.position = true;
        c.longitude = longitude;
        c.latitude = latitude;
        return news;
    }
    // IDs only of a call LC, and not the all-zero block
    if ((t.flco != 0 && t.flco != 3) || (t.src == 0 && t.dst == 0)) return news;
    const bool group = t.flco == 0;
    if (!c.lc || c.src != t.src || c.dst != t.dst || c.group != group || c.encLc != t.privacy) news = true;
    if (c.lc && c.src != t.src) {  // another radio talks: alias and position were not its
        c.taHave = 0;
        c.alias.clear();
        c.position = false;
    }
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
    e.alias = c.alias;
    e.position = c.position;
    e.latitude = c.latitude;
    e.longitude = c.longitude;
    std::lock_guard<std::mutex> l(mtx_);
    pushOut(e);
}

void DmrDecoder::voiceBurst(int64_t se, int slot) {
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
        Event e;
        e.kind = Event::VoiceStart;
        e.slot = slot;
        pushOut(e);
    }
    // an encrypted call: the frames are no speech without the key
    if (sink_ && !call_[slot].encrypted()) {
        sink_(slot, f1);
        sink_(slot, f2);
        sink_(slot, f3);
    }
}

// Motorola Capacity Plus. Motorola has not published the layout; it is read here as SDRTrunk
// (CapacityPlusSiteStatus.java, CapacityPlusNeighbors.java, Opcode.java, Vendor.java) and
// DSD-FME (dmr_csbk.c) read it, in their own words and with the bits counted from the first
// bit of octet 0:
//   FID (octet 1) 10h, "Motorola Capacity Plus" in both. CSBKO 3Eh: site status ("system
//   status" / "channel status"), 3Bh: neighbour report ("adjacent sites"), both sources.
//   Bits 16-17: fragment of a status that takes several CSBKs: 3 single, 2 first, 0 continuation,
//   1 last (both: SDRTrunk SegmentIndicator, DSD-FME "FL"). Every fragment carries bits 0-23
//   (rest channel included); DSD-FME appends bits 24-79 of each continuation to those of the first
//   fragment, SDRTrunk reads the first fragment alone and marks what lies beyond it as not known.
//   Rest channel: SDRTrunk bits 19-23 (logical slot number), DSD-FME bits 20-23 with bit 18 the
//   time slot of the CSBK and bit 19 unknown. The two agree for LSN 1-15 when bit 19 is 0; read
//   are bits 19-23 and only 1-16 is taken (Capacity Plus has at most 16 logical slots).
//   Site status, bits 24 on (of the assembled status, see capStatusBusy): which logical slots are
//   busy, with the talk group or radio ID on each.
//   Neighbour report: bit 24 async/periodic, bits 25-28 the own site, bits 29-31 the number of
//   neighbours (SDRTrunk); from bit 32 six times 4 bits site and 4 bits its rest channel (both;
//   DSD-FME lists the entries with a site number other than 0).
// The system counts from the second CSBK that passed BPTC and CRC with the same colour code, each
// within kCapAge of the one before; a neighbour report that names other sites makes it Linked
// Capacity Plus. Nothing here tunes to the rest channel, and nothing of the busy list goes into
// the call log.
//
// The busy list of a site status (bits 24 on, after assembly), as both sources read it, byte by
// byte from the first:
//   1. bitmap of LSN 1-8 with group calls (MSB = LSN 1), then one octet of talk group for each
//      set bit, in LSN order (SDRTrunk getActiveIdentifierMap; DSD-FME bank_one / "tg" at 32+8k),
//   2. bitmap of LSN 9-16 and their talk groups the same way (both),
//   3. one octet: if its first bit is set (SDRTrunk; DSD-FME takes any value but 0, and reports
//      80h and 90h seen), private or data calls follow: bitmap of LSN 1-8, then 16 bits of radio
//      ID for each set bit (both; SDRTrunk calls them data revert channels with a target radio,
//      DSD-FME "private or data call(s)" with a target).
// Where the sources part, the list is not shown rather than possibly wrong:
//   - DSD-FME also reads a second private bitmap for LSN 9-16 after the first; its own notes call
//     that unsure, SDRTrunk does not read one. A status that has anything but zeros after part 3
//     (or after part 2, with no private part) is not shown.
//   - DSD-FME does not move on after a talk group 0 (it prints "Group"), SDRTrunk does; Capacity
//     Plus talk groups are 1-255 (SDRTrunk). A talk group or radio ID 0 makes the list not known.
//   - A flag octet that is not 0 without its first bit set, an LSN with both a group and a
//     private call, or a list that needs more octets than the status has: not known.
//   - Fragments: SDRTrunk does not join them, DSD-FME joins whatever comes in the slot (its slot
//     index is bit 18). Here a first fragment opens the status of its time slot (from the CACH),
//     each continuation must be the very next burst of that slot (60 ms later) with the same
//     colour code, the last one closes it; at most seven fragments. Anything else (a fragment
//     lost, another burst in between, a continuation without a first fragment, a first fragment
//     again, another colour code) drops the status being joined.
// Which list is shown:
//   - It follows one time slot: the one of the first site status heard, until that slot has sent
//     none for kBusyAge (it carries a call now), then the slot of the next status. Statuses of
//     the other slot count for the system and the rest channel but not for the list, so two
//     slots whose statuses are joined at different times do not take turns.
//   - A complete status of that slot replaces the list (or makes it not known if it cannot be
//     read). A dropped status makes it not known: an older list is not shown as current while
//     a newer status was missed. While a newer status is still being joined (up to 6 x 60 ms)
//     the list of the one before stays, so it does not blink at every multi-CSBK status.
//   - kBusyAge after the last complete status the list is not known, also when other CSBKs
//     keep coming (DigitalVoice.kt ages it the same way when the CSBKs stop).
bool DmrDecoder::capStatusBusy(const uint8_t* d, int n, CapacityPlus* c) {
    c->busyKnown = false;
    c->busyCount = 0;
    int p = 0;
    bool group[17] = {};
    auto add = [&](int lsn, int id, bool priv) {
        if (id == 0 || (priv && group[lsn])) return false;
        if (!priv) group[lsn] = true;
        c->busy[c->busyCount++] = {lsn, id, priv};
        return true;
    };
    for (int bank = 0; bank < 2; bank++) {
        if (p >= n) return false;
        const int map = d[p++];
        for (int i = 0; i < 8; i++) {
            if (!(map & (0x80 >> i))) continue;
            if (p >= n || !add(bank * 8 + i + 1, d[p++], false)) return false;
        }
    }
    if (p < n && d[p] != 0) {
        if (!(d[p] & 0x80)) return false;
        p++;
        if (p >= n) return false;
        const int map = d[p++];
        for (int i = 0; i < 8; i++) {
            if (!(map & (0x80 >> i))) continue;
            if (p + 1 >= n || !add(i + 1, d[p] << 8 | d[p + 1], true)) return false;
            p += 2;
        }
    }
    for (; p < n; p++) if (d[p]) return false;
    // in LSN order
    std::sort(c->busy, c->busy + c->busyCount, [](const CapacityPlus::Busy& a, const CapacityPlus::Busy& b) { return a.lsn < b.lsn; });
    c->busyKnown = true;
    return true;
}

void DmrDecoder::capacityPlusCsbk(const uint8_t b[12], int cc, int64_t se, int slot) {
    const int csbko = b[0] & 0x3F;
    if (b[1] != 0x10 || (csbko != 0x3E && csbko != 0x3B)) return;
    // a burst that began before the last retune (still in the receive filters, the history or
    // waiting in pending_) is of the old channel
    if (se - kBurstLead < capFrom_) return;
    std::lock_guard<std::mutex> l(mtx_);
    CapacityPlus& c = cap_;
    // another system, or the first sighting after a pause: nothing of the one before is kept
    if (c.colorCode != cc || c.lastAt < 0 || se - c.lastAt > kCapAge) c = CapacityPlus();
    c.colorCode = cc;
    c.lastAt = se;
    c.sightings++;
    // the rest channel as this CSBK gives it; out of range: not known (an older one is not shown as current)
    const int rest = b[2] & 0x1F;
    c.rest = rest >= 1 && rest <= 16 ? rest : 0;
    // The busy list is current only as the latest status attempt of the followed time slot says,
    // and for at most kBusyAge after the complete status it came from (see above)
    if (c.busyKnown && se - c.busyAt > kBusyAge) c.busyKnown = false;
    if (csbko == 0x3E) {
        const int s = slot >= 1 && slot <= 2 ? slot : 0;
        if (c.busySlot < 0 || se - c.busySlotAt > kBusyAge) c.busySlot = s;
        const bool followed = s == c.busySlot;
        if (followed) c.busySlotAt = se;
        auto complete = [&](const uint8_t* d, int n) {
            if (!followed) return;
            capStatusBusy(d, n, &c);
            c.busyAt = se;
        };
        auto dropped = [&] { if (followed) c.busyKnown = false; };
        const int fl = b[2] >> 6;
        CapFrag& f = capFrag_[s];
        const bool next = f.n > 0 && f.cc == cc && s >= 1 && std::llabs(se - f.lastAt - kSlotPeriod) <= kFragSlack;
        // a status being joined that does not go on with this CSBK is dropped
        if (f.n > 0 && !(next && (fl == 0 || fl == 1))) {
            f.n = 0;
            dropped();
        }
        if (fl == 3) {
            complete(b + 3, 7);
        } else if (fl == 2) {
            if (s >= 1) {
                memcpy(f.data, b + 3, 7);
                f.n = 1;
            } else {
                dropped();  // no time slot known: the fragments cannot be joined
            }
        } else if (f.n == 0) {
            dropped();  // a continuation or last fragment without its first one
        } else if (f.n >= kMaxFrags) {
            f.n = 0;  // more fragments than a status can have
            dropped();
        } else {
            memcpy(f.data + 7 * f.n++, b + 3, 7);
            if (fl == 1) {
                complete(f.data, 7 * f.n);
                f.n = 0;
            }
        }
        f.cc = cc;
        f.lastAt = se;
    }
    if (csbko == 0x3B) {
        c.site = (b[3] >> 3) & 0x0F;
        const int n = std::min(b[3] & 7, 6);
        c.neighbours = 0;
        for (int i = 0; i < n; i++) {
            const int site = b[4 + i] >> 4, r = b[4 + i] & 0x0F;
            if (site == 0) continue;
            c.neighbourSite[c.neighbours] = site;
            c.neighbourRest[c.neighbours] = r;
            c.neighbours++;
        }
        c.linked = c.linked || c.neighbours > 0;
    }
    capFresh_ = true;
}

bool DmrDecoder::capacityPlus(CapacityPlus* out) {
    std::lock_guard<std::mutex> l(mtx_);
    if (!capFresh_ || cap_.sightings < 2) return false;
    capFresh_ = false;
    *out = cap_;
    return true;
}

void DmrDecoder::retuned(int64_t hz) {
    if (std::llabs(hz - tunedHz_) < kChannelHz / 2) return;  // fine tuning: still the same channel
    tunedHz_ = hz;
    // called between two feed() calls (AnalogRx holds its lock for both): head_ is not moving
    capFrom_ = head_ + kRetuneGuard;
    for (auto& f : capFrag_) f.n = 0;
    // a call does not go on over a retune: the voice of the new channel would carry on the old
    // channel's call with its own IDs. Its expected bursts and the voice bursts still waiting to
    // be read go with it (data bursts stay: they are read, their CSBKs do not count, see capFrom_)
    pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [](const Pending& q) { return q.voice; }), pending_.end());
    bool ended[3];
    for (int s = 0; s < 3; s++) {
        ended[s] = inCall_[s];
        inCall_[s] = false;
        call_[s] = Call();
        endChain(s);
    }
    std::lock_guard<std::mutex> l(mtx_);
    for (int s = 0; s < 3; s++) {
        if (!ended[s]) continue;
        Event e;
        e.kind = Event::VoiceEnd;
        e.slot = s;
        pushOut(e);
    }
    cap_ = CapacityPlus();
    capFresh_ = false;
}

std::vector<DmrDecoder::Event> DmrDecoder::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Event> r;
    r.swap(out_);
    return r;
}
