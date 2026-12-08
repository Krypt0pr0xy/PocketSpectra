// Tetrapol network display, see tetrapol.h. "PAS 2" = PAS 0001-2 V3.0.0, "PAS 3-3" = PAS 0001-3-3
// V2.0.6, "PAS 3-2" = PAS 0001-3-2 V2.3.9.
#include "tetrapol.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kDev = 2000.f;  // PAS 2 7.4: h = 1/2 at 8 kbit/s, peak deviation 2 kHz
// PAS 2 6.2.5.2 frame synchronisation f0..f7 = 0 1 1 0 0 0 1 0; after the modulator's differential
// coding (7.2) bits 1..7 of every frame are known: M(k) = f(k) + f(k-1)
constexpr uint8_t kSyncM[7] = {1, 0, 1, 0, 0, 1, 1};
// PAS 3-3 5.1.3: BCH blocks 0-3 and 100-103, PCH 98, 99, 198, 199 (multiplex "type 2", CELL_CONFIG
// MUX_TYPE 1, also 48, 49, 148, 149), RCH 14 + 25 i, SDCH the rest
int kindOf(int fn, int mux) {
    const int h = fn % 100;
    if (h < 4) return -1;                                   // BCH
    if (h == 98 || h == 99 || (mux == 1 && (h == 48 || h == 49))) return TetrapolDecoder::DropPch;
    if (fn % 25 == 14) return TetrapolDecoder::DropRch;
    return TetrapolDecoder::DropSdch;
}

// The fixed start of every D_SYSTEM_INFO BCH block 0 (PAS 3-3 6.2.3, 7.4.1, 9.5.1; PAS 3-2 4.4.76):
// data discriminator 1, FN = 01, then octets 7F FF (address "all STs") 03 (UI, P = 0) 00 (DU header,
// broadcast TSAP) 11 (length 17, or 09 in BSC-disconnected mode) 90 (CODOP D_SYSTEM_INFO), each
// octet sent least significant bit first: d(0)..d(50) of PAS 2 6.2.1. Their coded bits
// c(0)..c(101) (both code blocks up to b"(24)) are the template.
struct Template {
    uint8_t c[102];
};
const Template* bchTemplates() {
    static Template t[2];
    static bool init = [] {
        for (int v = 0; v < 2; v++) {
            uint8_t d[51];
            int n = 0;
            d[n++] = 1;                            // D = 1
            d[n++] = 1; d[n++] = 0;                // b0, b1 = FN 01 (first block of a multi-block frame)
            const uint8_t oct[6] = {0x7F, 0xFF, 0x03, 0x00, (uint8_t)(v ? 9 : 17), 0x90};
            for (uint8_t o : oct)
                for (int i = 0; i < 8; i++) d[n++] = (uint8_t)((o >> i) & 1);
            // first block, cyclic (PAS 2 6.2.1/6.2.2): b'(-2) = d(24), b'(-1) = d(25)
            auto b1 = [&](int j) { return j >= 0 ? d[j] : d[26 + j]; };
            for (int j = 0; j < 26; j++) {
                t[v].c[2 * j] = b1(j) ^ b1(j - 1) ^ b1(j - 2);
                t[v].c[2 * j + 1] = b1(j) ^ b1(j - 2);
            }
            // second block, b"(j) = d(j + 26), b"(-2) = b"(-1) = 0; known up to b"(24) = d(50)
            auto b2 = [&](int j) { return j >= 0 ? d[26 + j] : (uint8_t)0; };
            for (int j = 0; j < 25; j++) {
                t[v].c[52 + 2 * j] = b2(j) ^ b2(j - 1) ^ b2(j - 2);
                t[v].c[53 + 2 * j] = b2(j) ^ b2(j - 2);
            }
        }
        return true;
    }();
    (void)init;
    return t;
}

// s(k) of PAS 2 6.2.5.1: s(0..6) = 1, s(k) = s(k-1) + s(k-7), period 127
const uint8_t* scrSeq() {
    static uint8_t s[127] = {};
    static bool init = [] {
        for (int k = 0; k < 127; k++) s[k] = k < 7 ? 1 : (uint8_t)(s[k - 1] ^ s[k - 7]);
        return true;
    }();
    (void)init;
    return s;
}

// LSB-first octet from 8 bits
uint8_t octet(const uint8_t* b) {
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) v = (uint8_t)(v | (b[i] & 1) << i);
    return v;
}
}  // namespace

// PAS 2 6.2.4.1 (UHF), K(j) row by row
const uint8_t TetrapolDecoder::kInterleave[152] = {
    1, 77, 38, 114, 20, 96, 59, 135, 3, 79, 41, 117, 23, 99, 62, 138, 5, 81, 44, 120, 26, 102, 65, 141,
    8, 84, 47, 123, 29, 105, 68, 144, 11, 87, 50, 126, 32, 108, 71, 147, 14, 90, 53, 129, 35, 111, 74, 150,
    17, 93, 56, 132, 37, 112, 76, 148, 2, 88, 40, 115, 19, 97, 58, 133, 4, 75, 43, 118, 22, 100, 61, 136,
    7, 85, 46, 121, 25, 103, 64, 139, 10, 82, 49, 124, 28, 106, 67, 142, 13, 91, 52, 127, 31, 109, 73, 145,
    16, 94, 55, 130, 34, 113, 70, 151, 0, 80, 39, 116, 21, 95, 57, 134, 6, 78, 42, 119, 24, 98, 60, 137,
    9, 83, 45, 122, 27, 101, 63, 140, 12, 86, 48, 125, 30, 104, 66, 143, 15, 89, 51, 128, 33, 107, 69, 146,
    18, 92, 54, 131, 36, 110, 72, 149,
};

bool TetrapolDecoder::preCod(int k) {
    // PAS 2 6.2.4.2: PRE_COD = 7, 10, ..., 76 and 83, 86, ..., 149
    return (k >= 7 && k <= 76 && (k - 7) % 3 == 0) || (k >= 83 && k <= 149 && (k - 83) % 3 == 0);
}

int TetrapolDecoder::scrambleBit(int scr, int k) {
    if (scr <= 0 || k < 0) return 0;  // S(0, k) = 0
    return scrSeq()[(k + scr) % 127];
}

bool TetrapolDecoder::crc5ok(const uint8_t* d) {
    // PAS 2 6.2.1: d(0) D^73 + ... + d(73) is a multiple of 1 + D^2 + D^5
    unsigned r = 0;
    for (int i = 0; i < 74; i++) {
        r = (r << 1) | (d[i] & 1u);
        if (r & 0x20) r ^= 0x25;
    }
    return r == 0;
}

bool TetrapolDecoder::fcsOk(const uint8_t* bits, int nbits) {
    // PAS 3-3 7.4.1.1: ones' complement of the CRC (X^16 + X^12 + X^5 + 1, register preset to ones)
    // over the bits in the order sent; the FCS follows, highest term first
    if (nbits < 16 + 8) return false;
    unsigned r = 0xFFFF;
    for (int i = 0; i < nbits - 16; i++) {
        unsigned top = ((r >> 15) & 1u) ^ (bits[i] & 1u);
        r = (r << 1) & 0xFFFF;
        if (top) r ^= 0x1021;
    }
    r ^= 0xFFFF;
    for (int i = 0; i < 16; i++)
        if ((bits[nbits - 16 + i] & 1u) != ((r >> (15 - i)) & 1u)) return false;
    return true;
}

void TetrapolDecoder::receivedToCoded(const float* m, int scr, float* c) {
    // PAS 2 7.2: M(8 + k) = f(8 + k) + f(7 + k); 6.2.5.2: f(8 + k) = e'(k) + S(k); 6.2.4.2: e'(0) = e(0)
    // + f(7) with f(7) = 0, e'(k) = e(k) + e'(k-1), or + e'(k-2) at PRE_COD positions. Hence
    // e(k) = M(8+k) + S(k) + S(k-1), and at PRE_COD positions also + e(k-1). No error propagation.
    float e[152];
    for (int k = 0; k < 152; k++) {
        float v = m[8 + k];
        if (scrambleBit(scr, k) ^ scrambleBit(scr, k - 1)) v = -v;
        if (preCod(k)) {
            const float a = e[k - 1];
            // XOR of two soft bits (> 0 = 1): 1 when their signs differ, as reliable as the weaker
            v = (std::signbit(v) != std::signbit(a) ? 1.f : -1.f) * std::min(std::fabs(v), std::fabs(a));
        }
        e[k] = v;
    }
    for (int j = 0; j < 152; j++) c[j] = e[kInterleave[j]];  // 6.2.4.1: e(K(j)) = c(j)
}

namespace {
// PAS 2 6.2.2: C(2j) = b(j) + b(j-1) + b(j-2), C(2j+1) = b(j) + b(j-2). Viterbi over 4 states (the
// last two bits), soft correlation metric. start/end: forced state (-1 free).
float viterbi(const float* c, int nSteps, int start, int end, uint8_t* out) {
    float pm[4], nm[4];
    std::vector<uint8_t> surv((size_t)nSteps * 4);
    for (int s = 0; s < 4; s++) pm[s] = (start < 0 || s == start) ? 0.f : -1e30f;
    for (int j = 0; j < nSteps; j++) {
        for (int s = 0; s < 4; s++) nm[s] = -1e30f;
        for (int s = 0; s < 4; s++) {           // s = b(j-1) | b(j-2) << 1
            if (pm[s] < -1e29f) continue;
            const int b1 = s & 1, b2 = s >> 1;
            for (int u = 0; u < 2; u++) {
                const int o0 = u ^ b1 ^ b2, o1 = u ^ b2;
                const float m = pm[s] + (o0 ? c[2 * j] : -c[2 * j]) + (o1 ? c[2 * j + 1] : -c[2 * j + 1]);
                const int ns = u | b1 << 1;
                if (m > nm[ns]) { nm[ns] = m; surv[(size_t)j * 4 + ns] = (uint8_t)s; }
            }
        }
        std::copy(nm, nm + 4, pm);
    }
    int s = 0;
    if (end >= 0) s = end;
    else for (int k = 1; k < 4; k++) if (pm[k] > pm[s]) s = k;
    const float best = pm[s];
    for (int j = nSteps - 1; j >= 0; j--) {
        out[j] = (uint8_t)(s & 1);
        s = surv[(size_t)j * 4 + s];
    }
    return best;
}
}  // namespace

bool TetrapolDecoder::decodeFrame(const float* c, uint8_t* d) {
    // first block (PAS 2 6.2.1): 26 bits, cyclically encoded - the start state is its own last two
    // bits; try the four and keep the best path that ends where it began
    uint8_t tmp[26];
    float best = -1e30f;
    for (int s = 0; s < 4; s++) {
        float m = viterbi(c, 26, s, s, tmp);
        if (m > best) { best = m; std::copy(tmp, tmp + 26, d); }
    }
    // second block: b"(-2) = b"(-1) = 0, 48 bits and two zero tail bits
    uint8_t b2[50];
    viterbi(c + 52, 50, 0, 0, b2);
    std::copy(b2, b2 + 48, d + 26);
    return d[0] == 1 && crc5ok(d);
}

bool TetrapolDecoder::parseSysinfo(const uint8_t* o, Cell& c) {
    // PAS 3-3 7.4.1.4.2 address "all STs" (Z = 0, Y = 111, X = all ones), 7.5.4.2 UI (P/E ignored),
    // 9.5.1.1 DU header EXT = 0 SEG = 0, TSAP 0 = BROADCAST (PAS 3-2 5.3 TSAP_ID), then the length
    if (o[0] != 0x7F || o[1] != 0xFF || (o[2] & 0xEF) != 0x03 || (o[3] & 0xCF) != 0x00) return false;
    const int len = o[4];
    const uint8_t* t = o + 5 - 1;  // t[1] = CODOP: octet numbers of PAS 3-2 figure 78
    if (t[1] != 0x90) return false;  // PAS 3-2 6: D_SYSTEM_INFO = 10010000
    Cell r;
    r.mode = t[2] >> 5;
    if (r.mode == 4) {
        // figure 79, BSC-disconnected mode: 9 octets
        if (len != 9) return false;
        r.cellFormat = t[3] >> 6;
        const int f1 = t[3] & 0x3F, f2 = t[2] & 0x0F;
        r.rswId = r.cellFormat == 0 ? f2 : f1;
        r.bsId = r.cellFormat == 0 ? f1 : f2;
        r.bnId = t[4];
        r.txMax = t[6] >> 5; r.linkTimeout = t[6] & 0x1F;
        r.pwrTxAdjust = t[7] >> 4; r.rxlevAccess = t[7] & 0x0F;
        r.band = t[8] >> 4;
        r.channelId = (t[8] & 0x0F) << 8 | t[9];
    } else {
        // figure 78: 17 octets
        if (len != 17) return false;
        r.ncsKo = (t[2] >> 3) & 1;           // 5.3.23 CELL_STATE: MODE(3) BCH NCS 0 ROAM EXP
        r.homeOnly = (t[2] >> 1) & 1;
        r.experimental = t[2] & 1;
        r.muxType = (t[3] >> 2) & 7;         // 5.3.20 CELL_CONFIG: ... MUX_TYPE(3) SIM DC
        r.simulcast = (t[3] >> 1) & 1;
        r.doubleCoverage = t[3] & 1;
        r.countryCode = t[4];                // 5.3.26
        r.network = t[5] >> 4;               // 5.3.76 SYSTEM_ID: NETWORK, VERSION
        r.version = t[5] & 0x0F;
        r.laMode = t[6] >> 6;                // 5.3.43 LOC_AREA_ID: MODE(2) LOC_ID(6)
        r.locId = t[6] & 0x3F;
        r.bnId = t[7];                       // 5.3.9
        r.cellFormat = t[8] >> 6;            // 5.3.21 CELL_ID: FORMAT(2) Field 1(6), Field 2(4)
        const int f1 = t[8] & 0x3F, f2 = t[9] >> 4;
        r.rswId = r.cellFormat == 0 ? f2 : f1;
        r.bsId = r.cellFormat == 0 ? f1 : f2;
        r.cellBn = (t[9] & 0x0F) << 8 | t[10];  // 5.3.19 CELL_BN: R1 | R2 R3
        r.txMax = t[12] >> 5;                // 5.3.22 CELL_RADIO_PARAM
        r.linkTimeout = t[12] & 0x1F;
        r.pwrTxAdjust = t[13] >> 4;
        r.rxlevAccess = t[13] & 0x0F;
        r.systemTime = t[14];                // 5.3.77
        r.minRegClass = t[15] >> 4;          // 5.3.18 CELL_ACCESS
        r.minServiceClass = t[15] & 0x0F;
        r.superframeCpt = (t[16] & 0x0F) << 8 | t[17];  // 5.3.75, 0..2699
        if (r.superframeCpt > 2699) return false;
    }
    c = r;
    return true;
}

TetrapolDecoder::TetrapolDecoder() : f_(kRing), box_(kSps) { reset(); }

void TetrapolDecoder::reset() {
    std::fill(f_.begin(), f_.end(), 0.f);
    std::fill(box_.begin(), box_.end(), 0.f);
    n_ = 0;
    prev_ = cf(1, 0);
    boxSum_ = dc_ = 0;
    scan_ = 0;
    next_ = -1;
    pol_ = 1;
    misses_ = 0;
    frameNo_ = -1;
    bchFails_ = 0;
    scr_ = -1;
    mux_ = 0;
    bchHave_ = -1;
    lastGood_ = -1;
    pendingSet_ = false;
    std::lock_guard<std::mutex> l(mtx_);
    cell_ = Cell();
    st_ = Stats();
}

void TetrapolDecoder::feed(const cf* x, size_t n) {
    // FM discriminator in units of the peak deviation, a one-bit moving sum (centre of a bit at its
    // sample + kSps/2) and slow removal of the carrier offset (time constant 0.25 s)
    for (size_t i = 0; i < n; i++) {
        cf v = x[i];
        if (!std::isfinite(v.real()) || !std::isfinite(v.imag())) v = cf(0, 0);
        float d = std::arg(v * std::conj(prev_)) * kRate / (2 * kPi);
        prev_ = v;
        dc_ += (d - dc_) * (1.f / (0.25f * kRate));
        float y = (d - dc_) / kDev;
        float& slot = box_[(size_t)(n_ % kSps)];
        boxSum_ += y - slot;
        slot = y;
        f_[(size_t)n_ & kMask] = boxSum_ / kSps;
        n_++;
    }
    {
        std::lock_guard<std::mutex> l(mtx_);
        st_.freqErrHz = dc_;
    }
    process();
    // a confirmed cell that has not been heard for 10 s is no longer shown, whether the decoder is
    // still locked or the carrier is gone
    std::lock_guard<std::mutex> l(mtx_);
    if (cell_.valid && lastGood_ >= 0 && n_ - lastGood_ > 10LL * kRate) cell_.valid = false;
}

bool TetrapolDecoder::search() {
    // a frame start p is accepted when bits 1..7 of kLockFrames consecutive frames all carry the
    // synchronisation pattern (either polarity); on noise one position passes with 2^-56
    const long long span = (long long)kLockFrames * kFrameBits * kSps;
    if (scan_ < n_ - (long long)kRing + 64) scan_ = n_ - (long long)kRing + 64;
    if (scan_ < 0) scan_ = 0;
    while (scan_ + span + kSps < n_) {
        for (int p = 0; p < 2; p++) {
            const float pol = p ? -1.f : 1.f;
            int fr = 0;
            for (; fr < kLockFrames; fr++) {
                const long long base = scan_ + (long long)fr * kFrameBits * kSps;
                int k = 0;
                for (; k < 7; k++)
                    if ((f_[(size_t)(base + (long long)(k + 1) * kSps) & kMask] * pol > 0) != (kSyncM[k] == 1)) break;
                if (k < 7) break;
            }
            if (fr == kLockFrames) {
                // fine timing: the sample offset with the largest mean |soft| over the eight frames
                long long best = scan_;
                float be = -1;
                for (int o = -2; o <= 2; o++) {
                    float e = 0;
                    for (long long s = scan_ + o; s < scan_ + o + span; s += kSps) e += std::fabs(f_[(size_t)s & kMask]);
                    if (e > be) { be = e; best = scan_ + o; }
                }
                pol_ = pol;
                next_ = best;
                misses_ = 0;
                frameNo_ = -1;
                bchHave_ = -1;
                std::lock_guard<std::mutex> l(mtx_);
                st_.locked = true;
                return true;
            }
        }
        scan_++;
    }
    return false;
}

void TetrapolDecoder::process() {
    for (;;) {
        if (next_ < 0 && !search()) return;
        if (next_ + (long long)(kFrameBits + 2) * kSps >= n_) return;
        if (next_ < n_ - (long long)kRing + 64) {  // fell behind
            next_ = -1;
            std::lock_guard<std::mutex> l(mtx_);
            st_.locked = st_.superframe = false;
            continue;
        }
        frame(next_);
    }
}

void TetrapolDecoder::frame(long long start) {
    // timing: compare the mean |soft| one sample early and late over this frame
    float e[3] = {};
    for (int o = -1; o <= 1; o++)
        for (int b = 0; b < kFrameBits; b++) e[o + 1] += std::fabs(soft(start + o + (long long)b * kSps));
    if (e[0] > e[1] * 1.02f && e[0] > e[2]) start -= 1;
    else if (e[2] > e[1] * 1.02f && e[2] > e[0]) start += 1;
    float m[kFrameBits];
    for (int b = 0; b < kFrameBits; b++) m[b] = soft(start + (long long)b * kSps);
    next_ = start + (long long)kFrameBits * kSps;
    int errs = 0;
    for (int k = 0; k < 7; k++) errs += (m[k + 1] > 0) != (kSyncM[k] == 1);
    const bool sync = errs <= 1;
    misses_ = sync ? 0 : misses_ + 1;
    if (misses_ >= 8) {  // carrier gone: search again from here
        next_ = -1;
        scan_ = start;
        frameNo_ = -1;
        bchHave_ = -1;
        std::lock_guard<std::mutex> l(mtx_);
        st_.locked = st_.superframe = false;
        return;
    }
    {
        std::lock_guard<std::mutex> l(mtx_);
        st_.frames++;
        if (sync) st_.syncs++;
    }
    // ---- demultiplexing: from here on only BCH frames reach the channel decoder ----
    const int fn = frameNo_;
    if (fn >= 0) frameNo_ = (frameNo_ + 1) % 200;
    if (fn < 0 && bchHave_ < 0) {
        // superframe position unknown: is this the first frame of a BCH block? Compared in its
        // coded form only; anything else is dropped as it is
        int scr = scr_;
        if (!bchHeader(m, scr)) {
            std::lock_guard<std::mutex> l(mtx_);
            st_.dropped[DropSearch]++;
            return;
        }
        scr_ = scr;
        bchHave_ = 0;
    } else if (fn >= 0) {
        const int kind = kindOf(fn, mux_);
        if (kind >= 0) {
            std::lock_guard<std::mutex> l(mtx_);
            st_.dropped[kind]++;
            return;
        }
        if (fn % 100 == 0) bchHave_ = 0;
        if (bchHave_ < 0) return;  // middle of a block we did not see the start of
    }
    std::copy(m, m + kFrameBits, bch_[bchHave_]);
    if (++bchHave_ == 4) {
        bchHave_ = -1;
        decodeBch();
    }
}

bool TetrapolDecoder::bchHeader(const float* m, int& scr) const {
    // the received bits with the line coding undone (scrambling, precoding, interleaving: no
    // channel decoding) against the template's 102 coded bits; at most 3 differ, and none of the
    // last 16, c(86)..c(101). Those are the coded bits of the message code d(43)..d(50) and of the
    // two bits before it: given the state, the code is one-to-one, so every other code and length
    // differs from the template there in at least one bit (the code's highest bit changes only
    // c(100) and c(101)). The other broadcasts to all terminals share the rest of the header and
    // are not taken for a BCH, however few bits their code differs in
    const Template* t = bchTemplates();
    int bestErr = 1000, best = -1;
    for (int s = 0; s < 128; s++) {
        if (scr >= 0 && s != scr) continue;
        float c[152];
        receivedToCoded(m, s, c);
        for (int v = 0; v < 2; v++) {
            int j = 86;
            for (; j < 102; j++)
                if ((c[j] > 0) != (t[v].c[j] == 1)) break;
            if (j < 102) continue;
            int err = 0;
            for (j = 0; j < 86 && err <= 3; j++) err += (c[j] > 0) != (t[v].c[j] == 1);
            if (err < bestErr) { bestErr = err; best = s; }
        }
    }
    if (best < 0 || bestErr > 3) return false;
    scr = best;
    return true;
}

void TetrapolDecoder::decodeBch() {
    // PAS 3-3 6.2.3: four blocks FN 01, 10, 10, 01; the last is the bitwise XOR of the three
    // before it and can replace one of them that fails its CRC
    uint8_t d[4][74];
    bool ok[4];
    int bad = 0;
    for (int i = 0; i < 4; i++) {
        float c[152];
        receivedToCoded(bch_[i], scr_, c);
        ok[i] = decodeFrame(c, d[i]);
        if (ok[i]) {
            const int fnv = d[i][1] | d[i][2] << 1;  // PAS 2 6.2: b0 = d(1), b1 = d(2)
            if (fnv != ((i == 0 || i == 3) ? 1 : 2)) ok[i] = false;
        }
        if (!ok[i]) bad++;
    }
    {
        std::lock_guard<std::mutex> l(mtx_);
        st_.decodedFrames += 4;
        st_.crcErrors += bad;
    }
    bool good = bad == 0 || (bad == 1 && !ok[3]);
    if (bad == 1 && !ok[3]) {
        // nothing to repair; the parity block itself was hit
    } else if (bad == 1) {
        int i = !ok[0] ? 0 : !ok[1] ? 1 : 2;
        for (int k = 3; k < 3 + 64; k++) d[i][k] = d[(i + 1) % 3][k] ^ d[(i + 2) % 3][k] ^ d[3][k];
        good = true;
    }
    if (bad == 0) {
        for (int k = 3; k < 3 + 64 && good; k++) good = !(d[0][k] ^ d[1][k] ^ d[2][k] ^ d[3][k]);
    }
    uint8_t bits[192], o[24];
    Cell c;
    bool sys = false;
    if (good) {
        for (int i = 0; i < 3; i++) std::copy(d[i] + 3, d[i] + 3 + 64, bits + 64 * i);
        if (fcsOk(bits, 192)) {
            for (int i = 0; i < 24; i++) o[i] = octet(bits + 8 * i);
            sys = parseSysinfo(o, c);
            if (!sys) {
                std::lock_guard<std::mutex> l(mtx_);
                st_.dropped[DropNotSysinfo]++;
            }
        } else {
            std::lock_guard<std::mutex> l(mtx_);
            st_.crcErrors++;  // FCS
        }
    }
    if (!sys) {
        if (++bchFails_ >= 4) {  // lost the superframe position (or a false start)
            frameNo_ = -1;
            bchFails_ = 0;
            std::lock_guard<std::mutex> l(mtx_);
            st_.superframe = false;
        }
        return;
    }
    bchFails_ = 0;
    // CELL_STATE BCH bit: 0 = the block at frames 0-3, 1 = the block at 100-103 (PAS 3-1 5.1.2.1);
    // the next frame is number 4 or 104
    const int bchNo = (o[6] >> 4) & 1;
    frameNo_ = c.mode == 4 ? 4 : (bchNo ? 104 : 4);
    c.scr = scr_;
    mux_ = c.muxType;
    lastGood_ = n_;
    auto sameId = [](const Cell& a, const Cell& b) {
        return a.mode == b.mode && a.countryCode == b.countryCode && a.network == b.network && a.version == b.version &&
               a.laMode == b.laMode && a.locId == b.locId && a.bnId == b.bnId && a.cellFormat == b.cellFormat &&
               a.rswId == b.rswId && a.bsId == b.bsId && a.cellBn == b.cellBn && a.channelId == b.channelId;
    };
    std::lock_guard<std::mutex> l(mtx_);
    st_.sysinfos++;
    st_.superframe = true;
    st_.uhf = true;
    // shown only when the same identity was read twice in a row
    if (pendingSet_ && sameId(pending_, c)) {
        c.valid = true;
        cell_ = c;
    } else if (cell_.valid && sameId(cell_, c)) {
        c.valid = true;
        cell_ = c;
    }
    pending_ = c;
    pendingSet_ = true;
}
