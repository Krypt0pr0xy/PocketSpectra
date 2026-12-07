// SPDX-License-Identifier: GPL-2.0-or-later
// Vaisala RS41 decoder, see rs41.h.
#include "rs41.h"
#include <cmath>
#include <cstring>

const uint8_t Rs41Decoder::kMask[64] = {
    0x96, 0x83, 0x3E, 0x51, 0xB1, 0x49, 0x08, 0x98, 0x32, 0x05, 0x59, 0x0E, 0xF9, 0x44, 0xC6, 0x26,
    0x21, 0x60, 0xC2, 0xEA, 0x79, 0x5D, 0x6D, 0xA1, 0x54, 0x69, 0x47, 0x0C, 0xDC, 0xE8, 0x5C, 0xF1,
    0xF7, 0x76, 0x82, 0x7F, 0x07, 0x99, 0xA2, 0x2C, 0x93, 0x7C, 0x30, 0x63, 0xF5, 0x10, 0x2E, 0x61,
    0xD0, 0xBC, 0xB4, 0xB6, 0x06, 0xAA, 0xF4, 0x23, 0x78, 0x6E, 0x3B, 0xAE, 0xBF, 0x7B, 0x4C, 0xC1};
// header as transmitted (scrambled); descrambled it reads 86 35 F4 40 93 DF 1A 60
const uint8_t Rs41Decoder::kHeader[8] = {0x10, 0xB6, 0xCA, 0x11, 0x22, 0x96, 0x12, 0xF8};

// CRC-16/CCITT-FALSE (poly 0x1021, start 0xFFFF)
uint16_t Rs41Decoder::crc16(const uint8_t* p, size_t n) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        c ^= (uint16_t)p[i] << 8;
        for (int k = 0; k < 8; k++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

// GF(2^8) with the polynomial x^8+x^4+x^3+x^2+1, a = 2
namespace {
struct Gf {
    uint8_t exp[510], log[256];
    Gf() {
        int v = 1;
        for (int i = 0; i < 255; i++) {
            exp[i] = exp[i + 255] = (uint8_t)v;
            log[v] = (uint8_t)i;
            v <<= 1;
            if (v & 0x100) v ^= 0x11D;
        }
        log[0] = 0;
    }
};
const Gf gf;
inline uint8_t mul(uint8_t a, uint8_t b) { return a && b ? gf.exp[gf.log[a] + gf.log[b]] : 0; }
inline uint8_t divide(uint8_t a, uint8_t b) { return a ? gf.exp[gf.log[a] + 255 - gf.log[b]] : 0; }
// p[0] + p[1] x + ... + p[n-1] x^(n-1)
inline uint8_t eval(const uint8_t* p, int n, uint8_t x) {
    uint8_t v = 0;
    for (int i = n - 1; i >= 0; i--) v = mul(v, x) ^ p[i];
    return v;
}
constexpr int kPar = 24, kMaxErr = kPar / 2;
}  // namespace

int Rs41Decoder::rsCorrect(uint8_t* cw, int used) {
    // syndromes: the received word at the roots a^0..a^23 of the generator
    uint8_t s[kPar];
    bool clean = true;
    for (int j = 0; j < kPar; j++) clean &= (s[j] = eval(cw, 255, gf.exp[j])) == 0;
    if (clean) return 0;
    // Berlekamp-Massey: shortest lam(x) = prod(1 - X_k x) that produces the syndromes; X_k = a^position
    uint8_t lam[kPar + 1] = {1}, old[kPar + 1] = {1}, tmp[kPar + 1];
    uint8_t oldD = 1;
    int len = 0, shift = 1;
    for (int n = 0; n < kPar; n++, shift++) {
        uint8_t d = s[n];
        for (int i = 1; i <= len; i++) d ^= mul(lam[i], s[n - i]);
        if (!d) continue;
        memcpy(tmp, lam, sizeof tmp);
        uint8_t q = divide(d, oldD);
        for (int i = 0; i + shift <= kPar; i++) lam[i + shift] ^= mul(q, old[i]);
        if (2 * len <= n) {
            len = n + 1 - len;
            memcpy(old, tmp, sizeof old);
            oldD = d;
            shift = 0;
        }
    }
    if (len > kMaxErr) return -1;
    // error evaluator om(x) = s(x) lam(x) mod x^24, derivative of lam (odd powers only in GF(2^m))
    uint8_t om[kPar] = {0}, der[kPar] = {0};
    for (int i = 0; i < kPar; i++)
        for (int j = 0; j <= len && j <= i; j++) om[i] ^= mul(lam[j], s[i - j]);
    for (int i = 1; i <= len; i += 2) der[i - 1] = lam[i];
    // Chien search: position p is wrong if lam(a^-p) = 0; Forney: value = X om(1/X) / lam'(1/X)
    int pos[kMaxErr], found = 0;
    uint8_t val[kMaxErr];
    for (int p = 0; p < 255; p++) {
        uint8_t xi = gf.exp[255 - p];
        if (eval(lam, len + 1, xi)) continue;
        uint8_t den = eval(der, len, xi);
        if (!den || p >= used || found >= len) return -1;  // error in bytes never sent = wrong
        pos[found] = p;
        val[found++] = mul(gf.exp[p], divide(eval(om, kPar, xi), den));
    }
    if (found != len) return -1;  // lam does not split into `len` positions: too many errors
    for (int i = 0; i < found; i++) cw[pos[i]] ^= val[i];
    return found;
}

void Rs41Decoder::reset() {
    dc_ = prev_ = t_ = 0;
    sr_ = 0;
    inFrame_ = false;
    buf_.clear();
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
}

// Header bits in transmission order (LSB of each byte first) as a 64-bit word, newest bit at bit 0.
static uint64_t headerWord() {
    uint64_t w = 0;
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 8; k++) w = (w << 1) | ((Rs41Decoder::kHeader[i] >> k) & 1);
    return w;
}

void Rs41Decoder::feed(const float* x, size_t n) {
    if (!hdrBits_) hdrBits_ = headerWord();
    const float spb = (float)kRate / 4800.f;  // 10 samples per bit
    for (size_t i = 0; i < n; i++) {
        // a sample that is not a number would stay in dc_ for good and silence the decoder
        const float xi = std::isfinite(x[i]) ? x[i] : 0.f;
        dc_ += 0.0005f * (xi - dc_);  // ~40 ms: frequency offset of the sonde
        float v = xi - dc_;
        float last = t_;
        t_ += 1.f;
        // zero crossing = bit boundary; pull the clock so boundaries sit at t = 0
        if ((v > 0) != (prev_ > 0)) {
            float frac = prev_ / (prev_ - v + 1e-12f);  // where between the samples it crossed
            float at = last + frac;                      // position of the crossing in the bit
            float err = at < spb / 2 ? at : at - spb;
            t_ -= 0.12f * err;
        }
        if (last < spb / 2 && t_ >= spb / 2) bit(v > 0 ? 1 : 0);  // middle of the bit
        if (t_ >= spb) t_ -= spb;
        prev_ = v;
    }
}

void Rs41Decoder::bit(int b) {
    if (!inFrame_) {
        sr_ = (sr_ << 1) | (uint64_t)b;
        int d = __builtin_popcountll(sr_ ^ hdrBits_), di = __builtin_popcountll(~sr_ ^ hdrBits_);
        if (d <= 4 || di <= 4) {
            inverted_ = di < d;
            syncs_.fetch_add(1);
            inFrame_ = true;
            buf_.assign(kHeader, kHeader + 8);
            buf_.reserve(518);
            bitPos_ = 0;
            want_ = 320;
            buf_.push_back(0);
        }
        return;
    }
    if (inverted_) b ^= 1;
    buf_.back() |= (uint8_t)(b << bitPos_);  // LSB first
    if (++bitPos_ < 8) return;
    bitPos_ = 0;
    // frame type at byte 56 decides the length
    if (buf_.size() == 57) want_ = ((buf_[56] ^ kMask[56]) == 0xF0) ? 518 : 320;
    if (buf_.size() >= want_) {
        if (!decodeFrame(want_ == 320)) {
            want_ = 518;
            buf_.push_back(0);
            return;
        }
        inFrame_ = false;
        sr_ = 0;
        return;
    }
    buf_.push_back(0);
}

static int32_t i32(const uint8_t* p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }
static int16_t i16(const uint8_t* p) { return (int16_t)((uint16_t)p[0] | (uint16_t)p[1] << 8); }

// Corrects both codewords of a descrambled frame: codeword w has its parity at 8 + 24 w and takes
// every second byte from 56 + w. Returns the bytes corrected, -1 if one codeword has too many
// errors (the other one is still corrected), -2 if both have.
static int correctFrame(std::vector<uint8_t>& f) {
    int msg = (int)(f.size() - 56) / 2, fixed = 0, bad = 0;
    for (int w = 0; w < 2; w++) {
        uint8_t cw[255] = {0};
        memcpy(cw, &f[8 + kPar * w], kPar);
        for (int i = 0; i < msg; i++) cw[kPar + i] = f[56 + 2 * i + w];
        int n = Rs41Decoder::rsCorrect(cw, kPar + msg);
        if (n < 0) { bad++; continue; }
        fixed += n;
        memcpy(&f[8 + kPar * w], cw, kPar);
        for (int i = 0; i < msg; i++) f[56 + 2 * i + w] = cw[kPar + i];
    }
    return bad ? -bad : fixed;
}

bool Rs41Decoder::decodeFrame(bool more) {
    std::vector<uint8_t> f(buf_);
    for (size_t i = 0; i < f.size(); i++) f[i] ^= kMask[i % 64];
    if (correct_) {
        int n = correctFrame(f);
        // A frame that cannot be corrected may have a wrong type byte: a short one is read on
        // to the long length, a long one is tried as a short one.
        if (n == -2 && f.size() == 320 && more) return false;
        if (n == -2 && f.size() == 518) {
            std::vector<uint8_t> s(f.begin(), f.begin() + 320);
            if ((n = correctFrame(s)) != -2) f.swap(s);
            else if (f[56] != 0xF0) f.resize(320);
        }
        if (n < 0) uncorrectable_.fetch_add(1);
        else if (n) { corrected_.fetch_add(1); correctedBytes_.fetch_add(n); }
    }
    Frame fr;
    fr.type = "RS41";
    int good = 0;
    size_t pos = 57;
    while (pos + 4 <= f.size()) {
        uint8_t id = f[pos], len = f[pos + 1];
        if (pos + 2 + len + 2 > f.size()) break;
        const uint8_t* d = &f[pos + 2];
        uint16_t crc = (uint16_t)(d[len] | d[len + 1] << 8);
        if (crc16(d, len) == crc) {
            good++;
            if (id == 0x79 && len >= 11) {
                fr.frame = (uint16_t)(d[0] | d[1] << 8);
                char s[9] = {0};
                memcpy(s, d + 2, 8);
                for (char& c : s) if (c && (c < 0x20 || c > 0x7e)) c = '?';
                fr.serial = s;
                fr.batteryV = d[10] / 10.f;
            } else if (id == 0x7B && len >= 21) {
                double x = i32(d) / 100.0, y = i32(d + 4) / 100.0, z = i32(d + 8) / 100.0;
                double vx = i16(d + 12) / 100.0, vy = i16(d + 14) / 100.0, vz = i16(d + 16) / 100.0;
                fr.sats = d[18];
                // ECEF -> WGS84 (Bowring)
                const double a = 6378137.0, e2 = 6.69437999014e-3, b = a * std::sqrt(1 - e2), ep2 = (a * a - b * b) / (b * b);
                double p = std::sqrt(x * x + y * y);
                if (p > 1000) {
                    double th = std::atan2(z * a, p * b);
                    double lat = std::atan2(z + ep2 * b * std::pow(std::sin(th), 3), p - e2 * a * std::pow(std::cos(th), 3));
                    double lon = std::atan2(y, x);
                    double nrad = a / std::sqrt(1 - e2 * std::sin(lat) * std::sin(lat));
                    fr.alt = p / std::cos(lat) - nrad;
                    fr.lat = lat * 180 / M_PI;
                    fr.lon = lon * 180 / M_PI;
                    fr.vE = -std::sin(lon) * vx + std::cos(lon) * vy;
                    fr.vN = -std::sin(lat) * std::cos(lon) * vx - std::sin(lat) * std::sin(lon) * vy + std::cos(lat) * vz;
                    fr.vU = std::cos(lat) * std::cos(lon) * vx + std::cos(lat) * std::sin(lon) * vy + std::sin(lat) * vz;
                    fr.hasPos = true;
                }
            }
        }
        pos += 2 + len + 2;
    }
    if (good == 0 || fr.serial.empty()) return true;
    frames_.fetch_add(1);
    std::lock_guard<std::mutex> l(mtx_);
    if (out_.size() < 64) out_.push_back(fr);
    return true;
}

std::vector<Rs41Decoder::Frame> Rs41Decoder::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Frame> r;
    r.swap(out_);
    return r;
}
