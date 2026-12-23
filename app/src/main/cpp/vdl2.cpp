// SPDX-License-Identifier: GPL-2.0-or-later
// VDL Mode 2 decoder, see vdl2.h.
#include "vdl2.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr double kSps = Vdl2Decoder::kRate / Vdl2Decoder::kSymRate;  // 4.571 samples per symbol
constexpr size_t kHist = 8192;
constexpr int kTrLen = 17, kFecLen = 5;
// header parity check rows and the single-error table of the (25,20) header code
const uint32_t H[kFecLen] = {
    0b0000000011111111111110000, 0b0011111100001111111101000, 0b1100011100110000111100100,
    0b1101101101010011001100010, 0b0110100111100101010100001};
const uint32_t kSyndTable[32] = {
    0b0000000000000000000000000, 0b0000000000000000000000001, 0b0000000000000000000000010, 0b0100000000000000000000100,
    0b0000000000000000000000100, 0b0100000000000000000000010, 0b1000000000000000000000000, 0b0100000000000000000000000,
    0b0000000000000000000001000, 0b0010000000000000000000000, 0b0001000000000000000000000, 0b0000100000000000000000000,
    0b0000010000000000000000000, 0b1000100000000000000000000, 0b0000001000000000000000000, 0b0000000100000000000000000,
    0b0000000000000000000010000, 0b0000000010000000000000000, 0b0100000000100000000000000, 0b0000000001000000000000000,
    0b0100000001000000000000000, 0b0000000000100000000000000, 0b0000000000010000000000000, 0b1000000010000000000000000,
    0b0000000000001000000000000, 0b0000000000000100000000000, 0b0000000000000010000000000, 0b0000000000000001000000000,
    0b0000000000000000100000000, 0b0000000000000000010000000, 0b0000000000000000001000000, 0b0000000000000000000100000};

uint32_t reverse(uint32_t v, int n) {
    uint32_t r = 0;
    for (int i = 0; i < n; i++) r |= ((v >> i) & 1u) << (n - 1 - i);
    return r;
}
float wrap(float a) {
    while (a > kPi) a -= 2 * kPi;
    while (a <= -kPi) a += 2 * kPi;
    return a;
}
int fecOctets(uint32_t lastBlockLen) { return lastBlockLen < 3 ? 0 : lastBlockLen < 31 ? 2 : lastBlockLen < 68 ? 4 : 6; }
}  // namespace

const int Vdl2Decoder::kPreamble[16] = {0, 3, -3, 1, 1, 2, 0, 4, -3, 4, -2, 3, 1, -2, -3, 0};
const uint8_t Vdl2Decoder::kGray[8] = {0, 1, 3, 2, 6, 7, 5, 4};

uint16_t Vdl2Decoder::fcs(const uint8_t* p, size_t n) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1);
    }
    return c;
}

uint32_t Vdl2Decoder::headerFec(uint32_t r) {
    uint32_t s = 0;
    for (int i = 0; i < kFecLen; i++) s |= (uint32_t)(__builtin_popcount(r & H[i]) & 1) << (kFecLen - 1 - i);
    return s;
}

void Vdl2Decoder::reset() {
    hist_.assign(kHist, cf(0, 0));
    head_ = 0;
    next_ = -1;
    bestErr_ = 1e9;
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
}

Vdl2Decoder::cf Vdl2Decoder::sampleAt(double pos) const {
    // 64 bits: pos counts all samples (head_), and a 32-bit size_t would be past its range after
    // 24.9 h at 48 kHz (armeabi-v7a)
    const uint64_t i = (uint64_t)pos;
    float f = (float)(pos - (double)i);
    return hist_[i % kHist] * (1 - f) + hist_[(i + 1) % kHist] * f;
}

float Vdl2Decoder::phaseAt(double pos) const { return std::arg(sampleAt(pos)); }

// Preamble check with the newest sample as the last preamble symbol: the phases of 16 symbols must
// follow the known sequence up to a constant (carrier phase) and a linear drift (frequency).
bool Vdl2Decoder::trySync() {
    if (head_ < 16 * kSps + 4) return false;
    const double end = (double)(head_ - 2);
    float err[16];
    float prev = 0;
    for (int i = 0; i < 16; i++) {
        double pos = end - (15 - i) * kSps;
        float e = phaseAt(pos) - kPreamble[i] * kPi / 4;
        if (i) e = prev + wrap(e - prev);  // unwrap
        err[i] = prev = e;
    }
    // linear regression err = a + b*i; residual = sync quality
    float mi = 7.5f, me = 0;
    for (float e : err) me += e;
    me /= 16;
    float sxy = 0, sxx = 0;
    for (int i = 0; i < 16; i++) { sxy += (i - mi) * (err[i] - me); sxx += (i - mi) * (i - mi); }
    float b = sxy / sxx, res = 0;
    for (int i = 0; i < 16; i++) { float d = err[i] - (me + b * (i - mi)); res += d * d; }
    // power check: no sync on near-silence
    float pw = std::norm(sampleAt(end));
    if (res < 1.2f && std::fabs(b) < 0.6f && pw > 1e-6f) {
        if (res < bestErr_) { bestErr_ = res; bestPos_ = end; dphi_ = b; }
        return false;
    }
    if (bestErr_ < 1e8 && end - bestPos_ > 2) {  // passed the minimum: sync at bestPos_
        bestErr_ = 1e9;
        prevPhi_ = phaseAt(bestPos_);
        next_ = bestPos_ + kSps;
        bits_.clear();
        wantBits_ = 25;
        haveHeader_ = false;
        power_ = 0;
        nsym_ = 0;
        bestDelay_ = 0;
        return true;
    }
    return false;
}

void Vdl2Decoder::feed(const cf* x, size_t n) {
    if (hist_.empty()) reset();
    for (size_t k = 0; k < n; k++) {
        hist_[head_ % kHist] = x[k];
        head_++;
        if (next_ < 0) {
            trySync();
            continue;
        }
        while (next_ >= 0 && next_ + 1 < (double)head_) {
            cf s = sampleAt(next_);
            float phi = std::arg(s);
            float d = phi - prevPhi_ - dphi_;
            while (d < 0) d += 2 * kPi;
            while (d >= 2 * kPi) d -= 2 * kPi;
            int idx = (int)std::lround(d / (kPi / 4)) % 8;
            dphi_ += 0.05f * wrap(d - idx * kPi / 4);  // follow a small frequency drift
            prevPhi_ = phi;
            power_ += std::norm(s);
            nsym_++;
            uint8_t tri = kGray[idx];
            for (int b = 2; b >= 0; b--) bits_.push_back((tri >> b) & 1);
            next_ += kSps;
            if (bits_.size() >= wantBits_) decodeBurst();
            if (bits_.size() > 140000) next_ = -1;  // runaway
        }
    }
}

// Called when the requested number of bits is there: first the header, then the data.
void Vdl2Decoder::decodeBurst() {
    // descramble everything received so far (deterministic from the start of the header)
    std::vector<uint8_t> b(bits_.begin(), bits_.begin() + wantBits_);
    uint16_t lfsr = 0x6959;
    for (auto& v : b) {
        uint8_t s = ((lfsr >> 0) ^ (lfsr >> 14)) & 1;
        lfsr = (uint16_t)((lfsr >> 1) | (s << 14));
        v ^= s;
    }
    if (!haveHeader_) {
        uint32_t h = 0;
        for (int i = 0; i < 25; i++) h |= (uint32_t)b[i] << (24 - i);
        h &= (1u << (kTrLen + kFecLen)) - 1;
        uint32_t synd = headerFec(h);
        h ^= kSyndTable[synd];
        if ((h & ((1u << (kTrLen + kFecLen)) - 1)) != h) { next_ = -1; return; }
        datalen_ = reverse((h >> kFecLen) & ((1u << kTrLen) - 1), kTrLen);
        if (datalen_ < 8 * 11 || datalen_ > (synd ? 0x1FFFu : 0x3FFFu)) { next_ = -1; return; }
        uint32_t octets = (datalen_ + 7) / 8;
        uint32_t blocks = octets / 249, last = octets % 249;
        uint32_t fec = blocks * 6 + fecOctets(last);
        haveHeader_ = true;
        wantBits_ = 25 + 8 * (octets + fec);
        return;
    }
    next_ = -1;  // burst complete
    bursts_++;
    float level = 10.f * std::log10(power_ / std::max(nsym_, 1) + 1e-12f);
    // data octets (LSB first), de-interleaved column by column over the RS blocks
    uint32_t octets = (datalen_ + 7) / 8;
    std::vector<uint8_t> data(octets);
    for (uint32_t i = 0; i < octets; i++) {
        uint8_t v = 0;
        for (int k = 0; k < 8; k++) v |= (uint8_t)(b[25 + 8 * i + k] << k);
        data[i] = v;
    }
    uint32_t rows = (octets + 248) / 249, lastLen = octets % 249 ? octets % 249 : 249;
    std::vector<std::vector<uint8_t>> tab(rows, std::vector<uint8_t>(249, 0));
    uint32_t row = 0, col = 0;
    for (uint32_t i = 0; i < octets; i++) {
        if (row == rows - 1 && col >= lastLen) { row = 0; col++; }
        tab[row++][col] = data[i];
        if (row == rows) { row = 0; col++; }
    }
    std::vector<uint8_t> stream;  // bits of the AVLC frames
    for (uint32_t r = 0; r < rows; r++) {
        uint32_t n = r == rows - 1 ? lastLen : 249;
        for (uint32_t i = 0; i < n; i++)
            for (int k = 0; k < 8; k++) stream.push_back((tab[r][i] >> k) & 1);
    }
    if (stream.size() > datalen_) stream.resize(datalen_);
    // HDLC: frames between 0x7E flags, stuffed zero after five ones removed
    std::vector<uint8_t> fbits;
    int ones = 0;
    bool started = false;
    for (uint8_t bit : stream) {
        if (bit) {
            if (++ones > 6) { started = false; fbits.clear(); ones = 0; }
            fbits.push_back(1);
            continue;
        }
        if (ones == 5) { ones = 0; continue; }  // stuffed bit
        if (ones == 6) {                         // flag
            if (started && fbits.size() >= 6 + 8 * 11) {
                fbits.resize(fbits.size() - 6);  // the flag's leading 0 was pushed before its ones
                if (!fbits.empty()) fbits.pop_back();
                if (fbits.size() % 8 == 0) {
                    std::vector<uint8_t> f(fbits.size() / 8);
                    for (size_t i = 0; i < f.size(); i++)
                        for (int k = 0; k < 8; k++) f[i] |= (uint8_t)(fbits[8 * i + k] << k);
                    parseFrame(f, level);
                }
            }
            started = true;
            fbits.clear();
            ones = 0;
            continue;
        }
        ones = 0;
        fbits.push_back(0);
    }
}

static uint32_t dlcAddr(const uint8_t* b) {
    return reverse((uint32_t)(b[0] >> 1) | ((uint32_t)b[1] << 6) | ((uint32_t)b[2] << 13) | ((uint32_t)(b[3] & 0xfe) << 20), 28) & 0x0FFFFFFF;
}

void Vdl2Decoder::parseFrame(const std::vector<uint8_t>& f, float level) {
    if (f.size() < 11 || fcs(f.data(), f.size()) != 0xF0B8) return;
    size_t len = f.size() - 2;
    Message m;
    uint32_t d = dlcAddr(&f[0]), s = dlcAddr(&f[4]);
    m.dst = d & 0xFFFFFF;
    m.dstType = (d >> 24) & 7;
    m.src = s & 0xFFFFFF;
    m.srcType = (s >> 24) & 7;
    m.levelDb = level;
    uint8_t lcf = f[8];
    m.kind = (lcf & 1) == 0 ? 'I' : (lcf & 3) == 1 ? 'S' : 'U';
    const uint8_t* info = &f[9];
    size_t il = len - 9;
    if (m.kind == 'I' && il > 3 + 13 && info[0] == 0xFF && info[1] == 0xFF && info[2] == 0x01) {
        const uint8_t* a = info + 3;
        size_t al = il - 3;
        auto ch = [&](size_t i) { return (char)(a[i] & 0x7F); };
        m.acars = true;
        for (size_t i = 1; i < 8; i++) if (ch(i) != '.') m.reg += ch(i);
        m.label = std::string() + ch(9) + ch(10);
        size_t p = 12;
        char blk = ch(11);
        if (p < al && ch(p) == 0x02) p++;  // STX
        if (blk >= '0' && blk <= '9' && p + 10 <= al) {  // downlink: message number + flight
            for (size_t i = p + 4; i < p + 10; i++) m.flight += ch(i);
            p += 10;
        }
        for (; p < al; p++) {
            char c = ch(p);
            if (c == 0x03 || c == 0x17) break;
            m.text += (c == '\r' || c == '\n' || (c >= 0x20 && c < 0x7f)) ? c : ' ';
        }
    }
    std::lock_guard<std::mutex> l(mtx_);
    if (out_.size() < 200) out_.push_back(m);
}

std::vector<Vdl2Decoder::Message> Vdl2Decoder::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Message> r;
    r.swap(out_);
    return r;
}
