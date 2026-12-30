// SPDX-License-Identifier: GPL-2.0-or-later
// D-STAR decoder, see dstar.h.
#include "dstar.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {
constexpr int kSps = 10;  // 48 kHz / 4800 bit/s
constexpr int64_t kHist = 4096;
constexpr int kTaps = 31;
constexpr int kHeaderBits = 660;
// sign of bit k (0 = first sent) of an n-bit word: a one is the lower frequency
inline float signOf(uint32_t word, int n, int k) { return (word >> (n - 1 - k)) & 1 ? -1.f : 1.f; }

std::string text(const uint8_t* p, int n) {
    std::string s;
    for (int i = 0; i < n; i++) s += p[i] >= 0x20 && p[i] < 0x7F ? (char)p[i] : '?';
    return s;
}

// "ddmm.mm" / "dddmm.mm" (any number of decimals) -> degrees; false when it is not that
bool degrees(const std::string& f, int degDigits, double* out) {
    if ((int)f.size() < degDigits + 2) return false;
    for (size_t i = 0; i < f.size(); i++) {
        bool dot = (int)i == degDigits + 2;
        if (dot ? f[i] != '.' : (f[i] < '0' || f[i] > '9')) return false;
    }
    double deg = atof(f.substr(0, (size_t)degDigits).c_str()), min = atof(f.substr((size_t)degDigits).c_str());
    if (min >= 60 || deg > (degDigits == 2 ? 90 : 180)) return false;
    *out = deg + min / 60;
    return true;
}

bool hemisphere(const std::string& lat, char ns, const std::string& lon, char ew, double* la, double* lo) {
    if ((ns != 'N' && ns != 'S') || (ew != 'E' && ew != 'W')) return false;
    if (!degrees(lat, 2, la) || !degrees(lon, 3, lo) || *la > 90 || *lo > 180) return false;
    if (ns == 'S') *la = -*la;
    if (ew == 'W') *lo = -*lo;
    return true;
}

int hexValue(const std::string& s) {
    int v = 0;
    for (char c : s) {
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) return -1;
        v = v << 4 | d;
    }
    return v;
}
}  // namespace

const uint8_t DstarDecoder::kSlowScramble[3] = {0x70, 0x4F, 0x93};

void DstarDecoder::scrambler(uint8_t* seq, int n) {
    uint8_t s[7] = {1, 1, 1, 1, 1, 1, 1};  // s[0] = the newest bit
    for (int i = 0; i < n; i++) {
        uint8_t b = s[3] ^ s[6];
        memmove(s + 1, s, 6);
        s[0] = b;
        seq[i] = b;
    }
}

int DstarDecoder::interleave(int i) {
    static int table[kHeaderBits];
    static bool made = false;
    if (!made) {
        int n = 0;
        for (int k = 0; k < 24; k++) for (int p = k; p < kHeaderBits; p += 24) table[n++] = p;
        made = true;
    }
    return table[i];
}

uint16_t DstarDecoder::crc(const uint8_t* d, size_t n) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        c ^= d[i];
        for (int b = 0; b < 8; b++) c = c & 1 ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1);
    }
    return (uint16_t)~c;
}

bool DstarDecoder::decodeHeader(const float* soft, uint8_t out[41]) {
    uint8_t scr[kHeaderBits];
    scrambler(scr, kHeaderBits);
    float c[kHeaderBits];
    for (int i = 0; i < kHeaderBits; i++) c[interleave(i)] = scr[i] ? -soft[i] : soft[i];
    // Viterbi: state = the two bits before (d1 << 1 | d2); the smallest cost wins, a coded one
    // costs minus its soft value
    constexpr int kSteps = kHeaderBits / 2;
    float pm[4] = {0, 1e9f, 1e9f, 1e9f};
    static thread_local uint8_t from[kSteps][4];
    for (int t = 0; t < kSteps; t++) {
        float nm[4] = {1e9f, 1e9f, 1e9f, 1e9f};
        for (int s = 0; s < 4; s++) {
            int d1 = s >> 1, d2 = s & 1;
            for (int d = 0; d < 2; d++) {
                int g1 = d ^ d1 ^ d2, g0 = d ^ d2, ns = d << 1 | d1;
                float m = pm[s] + (g1 ? -c[2 * t] : c[2 * t]) + (g0 ? -c[2 * t + 1] : c[2 * t + 1]);
                if (m < nm[ns]) { nm[ns] = m; from[t][ns] = (uint8_t)s; }
            }
        }
        memcpy(pm, nm, sizeof pm);
    }
    memset(out, 0, 41);
    int s = 0;  // the two tail bits end in state 0
    for (int t = kSteps - 1; t >= 0; t--) {
        if ((s >> 1) && t < 328) out[t >> 3] |= (uint8_t)(1 << (t & 7));
        s = from[t][s];
    }
    uint16_t want = crc(out, 39);
    return out[39] == (want & 0xFF) && out[40] == (want >> 8);
}

void DstarDecoder::voiceFrame(const uint8_t bits[72], char frame[4][24]) {
    for (int s = 0; s < 72; s++) {
        const int p = 8 * (s / 8) + 7 - s % 8;                   // MMDVMHost's place: octets high bit first
        const int word = p % 6 / 2, j = (p % 2 ? 12 : 0) + p / 6;  // A, B, C and the bit in it, highest first
        const int q = 24 * word + j;                             // in A B C one after the other
        const char b = (char)(bits[s] & 1);
        if (q < 24) frame[0][23 - q] = b;
        else if (q < 47) frame[1][22 - (q - 24)] = b;
        else if (q < 58) frame[2][10 - (q - 47)] = b;
        else frame[3][13 - (q - 58)] = b;
    }
}

bool DstarDecoder::gpsLine(const std::string& line, double* lat, double* lon) {
    if (line.rfind("$$CRC", 0) == 0) {
        // D-PRS: "$$CRC" + 4 hex digits + "," + APRS packet; the CRC covers the packet and its CR
        if (line.size() < 12 || line[9] != ',') return false;
        std::string pkt = line.substr(10) + "\r";
        if (hexValue(line.substr(5, 4)) != crc(reinterpret_cast<const uint8_t*>(pkt.data()), pkt.size())) return false;
        size_t colon = line.find(':', 10);
        if (colon == std::string::npos || colon + 1 >= line.size()) return false;
        std::string p = line.substr(colon + 1);
        size_t at = p[0] == '!' || p[0] == '=' ? 1 : p[0] == '/' || p[0] == '@' ? 8 : std::string::npos;
        if (at == std::string::npos || p.size() < at + 19) return false;
        // DDMM.mmN, symbol table, DDDMM.mmE
        return hemisphere(p.substr(at, 7), p[at + 7], p.substr(at + 9, 8), p[at + 17], lat, lon);
    }
    // NMEA: $ttGGA / $ttRMC, "*" and the XOR of all characters between as two hex digits
    size_t star = line.find('*');
    if (line.size() < 10 || line[0] != '$' || star == std::string::npos || star + 3 > line.size()) return false;
    int sum = 0;
    for (size_t i = 1; i < star; i++) sum ^= (uint8_t)line[i];
    if (hexValue(line.substr(star + 1, 2)) != sum) return false;
    std::vector<std::string> f(1);
    for (size_t i = 0; i < star; i++) {
        if (line[i] == ',') f.emplace_back();
        else f.back() += line[i];
    }
    if (f[0].size() != 6) return false;
    std::string kind = f[0].substr(3);
    if (kind == "GGA" && f.size() >= 7 && !f[6].empty() && f[6] != "0" && f[3].size() == 1 && f[5].size() == 1)
        return hemisphere(f[2], f[3][0], f[4], f[5][0], lat, lon);
    if (kind == "RMC" && f.size() >= 7 && f[2] == "A" && f[4].size() == 1 && f[6].size() == 1)
        return hemisphere(f[3], f[4][0], f[5], f[6][0], lat, lon);
    return false;
}

// NMEA sentences carry only an 8-bit XOR (two errors in the same bit of two characters pass it, and
// slow data has no error correction): a position from NMEA is taken once a second sentence lies
// within 2 km of it, or of the position shown. The second sentence may come in the same
// transmission or, for a callsign known from a header with a correct CRC, in a later one within
// 5 minutes (radios that send one sentence per over). D-PRS has a CRC-16 and is taken as it comes.
bool DstarDecoder::plausible(bool crcLine, double la, double lo) {
    auto near = [](double a1, double o1, double a2, double o2) {
        const double dy = (a1 - a2) * 111.2, dx = (o1 - o2) * 111.2 * std::cos(a1 * 0.0174533);
        return dx * dx + dy * dy < 2.0 * 2.0;  // km
    };
    if (crcLine) return true;
    if ((call_.position && near(la, lo, call_.latitude, call_.longitude)) || (nmeaHave_ && near(la, lo, nmeaLat_, nmeaLon_))) return true;
    nmeaHave_ = true;  // first sight in this transmission: wait for a second sentence
    nmeaLat_ = la;
    nmeaLon_ = lo;
    if (!call_.header) return false;  // no verified callsign: only this transmission can confirm it
    const int64_t now = head_;
    pend_.erase(std::remove_if(pend_.begin(), pend_.end(), [&](const PendingFix& p) { return now - p.at > kPendAge; }), pend_.end());
    for (auto& p : pend_) {
        if (p.my != call_.my) continue;
        if (near(la, lo, p.lat, p.lon)) return true;
        p.lat = la; p.lon = lo; p.at = now;  // another place: this one waits now
        return false;
    }
    if (pend_.size() >= kPendMax) pend_.erase(pend_.begin());  // the oldest
    pend_.push_back({call_.my, la, lo, now});
    return false;
}

void DstarDecoder::reset() {
    syncDc_.store(0, std::memory_order_relaxed);
    // receive filter: Gaussian low-pass of 0.6 x the bit rate (the transmitter's is 0.5), gain 1 at 0 Hz
    fir_.resize(kTaps);
    double sum = 0;
    for (int n = 0; n < kTaps; n++) {
        double t = (n - kTaps / 2) / (double)kSps, bt = 0.6;
        sum += fir_[(size_t)n] = (float)std::exp(-2 * 9.8696044 * bt * bt * t * t / 0.6931472);
    }
    for (auto& v : fir_) v = (float)(v / sum);
    memset(raw_, 0, sizeof raw_);
    hist_.assign(kHist, 0.f);
    head_ = 0;
    state_ = Idle;
    bestEnd_ = -1;
    bestCorr_ = 0;
    started_ = false;
    fast_ = false;
    voiceFirst_ = true;
    call_ = Event();
    pend_.clear();
    step_ = kSps;
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
}

float DstarDecoder::sampleAt(double pos) const {
    int64_t i = (int64_t)std::floor(pos);
    float f = (float)(pos - i);
    return hist_[(size_t)(i % kHist)] * (1 - f) + hist_[(size_t)((i + 1) % kHist)] * f;
}

void DstarDecoder::feed(const float* x, size_t n) {
    if (hist_.empty()) reset();
    for (size_t i = 0; i < n; i++) {
        raw_[head_ & 63] = x[i];
        float y = 0;
        for (int k = 0; k < kTaps; k++) y += fir_[(size_t)k] * raw_[(head_ - k) & 63];
        hist_[(size_t)(head_ % kHist)] = y;
        int64_t end = head_++;
        // A data sync nothing has confirmed yet may be noise: the start of a transmission is
        // still looked for meanwhile, or its header would be missed for half a second
        if ((state_ == Idle || (state_ == Voice && unconfirmed_)) && end >= 32 * kSps) checkSync(end);
        // a few samples behind the newest one: the data sync is looked for around its place
        while (state_ != Idle && nextBit_ + 6 <= (double)end) takeBit();
    }
}

// Level, offset and fractional timing of an n-bit word whose last bit sits at sample se, by
// least squares; *rms = how far the bits are from their two levels, in units of the level
bool DstarDecoder::measure(int64_t se, uint32_t word, int n, float pol, float* dc, float* level, float* mu, float* rms) const {
    float c[3] = {0, 0, 0}, sp = 0, ss = 0, sps = 0;
    for (int k = 0; k < n; k++) {
        float p = pol * signOf(word, n, k);
        int64_t at = se - (n - 1 - k) * kSps;
        for (int d = 0; d < 3; d++) c[d] += p * hist_[(size_t)((at + d - 1) % kHist)];
        float s = hist_[(size_t)(at % kHist)];
        sp += p; ss += s; sps += p * s;
    }
    float den = c[0] - 2 * c[1] + c[2];
    *mu = std::fabs(den) > 1e-9f ? std::clamp(0.5f * (c[0] - c[2]) / den, -0.5f, 0.5f) : 0.f;
    float L = (sps - sp * ss / (float)n) / ((float)n - sp * sp / (float)n);
    if (L < 1e-6f) return false;
    *level = L;
    *dc = (ss - L * sp) / (float)n;
    float e2 = 0;
    for (int k = 0; k < n; k++) {
        float e = hist_[(size_t)((se - (n - 1 - k) * kSps) % kHist)] - *dc - L * pol * signOf(word, n, k);
        e2 += e * e;
    }
    *rms = std::sqrt(e2 / (float)n) / L;
    return true;
}

// Frame sync with the bit sync before it (a transmission begins) or data sync (one is running):
// gate on the normalised correlation, time on the raw one, a few samples later the best place
// is taken. The bits must then sit near two levels: on a public recording of a real
// transmission (lossy audio, not included) the sync words were 0.28-0.52 of the level off (RMS), voice bits that
// happen to correlate 0.8 and more.
void DstarDecoder::checkSync(int64_t end) {
    if (bestEnd_ >= 0 && end - bestEnd_ > 3) {
        int64_t se = bestEnd_;
        bestEnd_ = -1;
        bestCorr_ = 0;
        const bool frame = bestWord_ == kFrameSync32;
        float mu, rms;
        if (!measure(se, bestWord_, frame ? 32 : 24, bestPol_, &dc_, &level_, &mu, &rms) || rms > 0.6f) return;
        // counted for the channel scan once something confirms it (noise meets 24 bits now and then)
        unconfirmed_ = 1;
        pol_ = bestPol_;
        step_ = kSps;
        nextBit_ = (double)se + mu + kSps;
        lastSync_ = -1;
        misses_ = 0;
        fbit_ = 0;
        data_ = 0;
        endReg_ = 0;
        half_ = false;
        hdrLen_ = 0;
        textHave_ = 0;
        gps_.clear();
        nmeaHave_ = false;
        fast_ = false;
        if (frame) {
            state_ = Header;
            soft_.clear();
            goodSyncs_ = 0;
        } else {
            state_ = Voice;  // late entry: the sync frame has just ended
            frame_ = 1;
            goodSyncs_ = 1;
            lastSync_ = (double)se + mu;
        }
        return;
    }
    float v[32];
    for (int k = 0; k < 32; k++) v[k] = hist_[(size_t)((end - (31 - k) * kSps) % kHist)];
    for (int n : {32, 24}) {
        if (n == 24 && state_ != Idle) break;
        const uint32_t word = n == 32 ? kFrameSync32 : kDataSync;
        const float* x = v + 32 - n;
        float mean = 0, a = 0, c = 0;
        for (int k = 0; k < n; k++) mean += x[k];
        mean /= (float)n;
        for (int k = 0; k < n; k++) {
            a += std::fabs(x[k] - mean);
            c += signOf(word, n, k) * (x[k] - mean);
        }
        if (a <= 1e-9f) continue;
        float pol = c < 0 ? -1.f : 1.f;
        c *= pol;
        // the longer word wins a tie: compare per bit
        if (c / a > 0.85f && c / (float)n > bestCorr_) {
            bestCorr_ = c / (float)n;
            bestEnd_ = end;
            bestWord_ = word;
            bestPol_ = pol;
        }
    }
}

void DstarDecoder::takeBit() {
    float soft = pol_ * (dc_ - sampleAt(nextBit_)) / level_;
    nextBit_ += step_;
    if (state_ == Header) {
        soft_.push_back(soft);
        if ((int)soft_.size() < kHeaderBits) return;
        uint8_t h[41];
        state_ = Voice;
        frame_ = 0;
        if (decodeHeader(soft_.data(), h)) {
            syncs_ += unconfirmed_;
            unconfirmed_ = 0;
            syncDc_.store(dc_, std::memory_order_relaxed);
            setHeader(h);
            started_ = true;
            emit(Event::Start);
        }
        return;
    }
    voiceBit(soft > 0);
}

void DstarDecoder::voiceBit(int bit) {
    endReg_ = (endReg_ << 1 | (uint64_t)bit) & 0xFFFFFFFFFFFFULL;
    if (__builtin_popcountll(endReg_ ^ kEndSync) <= 2) { endCall(); return; }
    if (fbit_ < 72) vbits_[fbit_] = (uint8_t)bit;
    else data_ |= (uint32_t)bit << (fbit_ - 72);
    if (++fbit_ < 96) return;
    fbit_ = 0;
    if (frame_ == 0) {
        syncFrame();
    } else {
        uint8_t b[3] = {(uint8_t)data_, (uint8_t)(data_ >> 8), (uint8_t)(data_ >> 16)};
        // the first half of a block names its type: fast data makes the voice bits of the block data
        if (!half_) fast_ = fastData(b[0] ^ kSlowScramble[0]);
        slowData(b);
    }
    data_ = 0;
    frame_ = (frame_ + 1) % 21;
    // the voice of the frame, once the transmission counts and nothing marks it as data
    if (sink_ && state_ == Voice && started_ && !fast_ && !(call_.header && (call_.flag[0] & 0x80))) {
        char f[4][24];
        memset(f, 0, sizeof f);
        voiceFrame(vbits_, f);
        sink_(f, voiceFirst_);
        voiceFirst_ = false;
    }
}

// The data sync is due: its last bit was taken at nextBit_ - step_. It is looked for up to
// three samples to either side; found, it sets timing, level and offset anew.
void DstarDecoder::syncFrame() {
    half_ = false;   // slow data blocks start anew after every sync
    hdrLen_ = 0;
    const double at = nextBit_ - step_;
    const int64_t mid = llround(at);
    int64_t bestE = mid;
    float bestC = -1e9f;
    for (int64_t e = mid - 3; e <= mid + 3; e++) {
        float c = 0;
        for (int k = 0; k < 24; k++) c += pol_ * signOf(kDataSync, 24, k) * hist_[(size_t)((e - (23 - k) * kSps) % kHist)];
        if (c > bestC) { bestC = c; bestE = e; }
    }
    // where the sync is expected, up to 3 of its 24 bits may be wrong
    float dc, level, mu, rms;
    int wrong = 24;
    if (measure(bestE, kDataSync, 24, pol_, &dc, &level, &mu, &rms)) {
        wrong = 0;
        for (int k = 0; k < 24; k++) wrong += (hist_[(size_t)((bestE - (23 - k) * kSps) % kHist)] - dc) * pol_ * signOf(kDataSync, 24, k) < 0;
    }
    if (wrong <= 3) {
        double found = (double)bestE + mu;
        // the transmitter's clock against ours, from two syncs in a row (2016 bits apart)
        if (lastSync_ >= 0 && misses_ == 0) step_ = std::clamp(step_ + 0.5 * (found - at) / 2016, kSps - 0.005, kSps + 0.005);
        nextBit_ += found - at;
        lastSync_ = found;
        dc_ = dc;
        level_ = level;
        misses_ = 0;
        syncs_ += 1 + unconfirmed_;
        unconfirmed_ = 0;
        syncDc_.store(dc_, std::memory_order_relaxed);
        if (++goodSyncs_ >= 2 && !started_) {
            started_ = true;
            emit(Event::Start);
        }
        return;
    }
    // a frame sync whose header failed and whose first data sync is missing was none
    if (++misses_ >= 2 || (!started_ && goodSyncs_ == 0)) endCall();
}

void DstarDecoder::slowData(const uint8_t b[3]) {
    uint8_t* to = blk_ + (half_ ? 3 : 0);
    for (int i = 0; i < 3; i++) to[i] = b[i] ^ kSlowScramble[i];
    half_ = !half_;
    if (!half_) block(blk_);
}

void DstarDecoder::block(const uint8_t b[6]) {
    const int type = b[0] & 0xF0, n = b[0] & 0x0F;
    if (type == 0x50) {
        // the radio header again, 5 octets per block and 1 in the last
        if (n < 1 || n > 5 || hdrLen_ + n > 41) { hdrLen_ = 42; return; }
        memcpy(hdr_ + hdrLen_, b + 1, (size_t)n);
        hdrLen_ += n;
        if (hdrLen_ < 41) return;
        hdrLen_ = 42;
        uint16_t want = crc(hdr_, 39);
        if (hdr_[39] != (want & 0xFF) || hdr_[40] != (want >> 8)) return;
        bool changed = setHeader(hdr_);
        syncs_ += unconfirmed_;
        unconfirmed_ = 0;
        syncDc_.store(dc_, std::memory_order_relaxed);
        if (!started_) {
            started_ = true;
            emit(Event::Start);
        } else if (changed) {
            emit(Event::Update);
        }
    } else if (type == 0x40) {
        if (n > 3) return;
        for (int i = 1; i < 6; i++) if ((b[i] & 0x7F) < 0x20 || (b[i] & 0x7F) == 0x7F) return;
        for (int i = 0; i < 5; i++) textBuf_[5 * n + i] = b[1 + i] & 0x7F;
        textHave_ |= 1u << n;
        if (textHave_ != 15) return;
        textHave_ = 0;
        std::string t = text(textBuf_, 20);
        if (t == call_.text) return;
        call_.text = t;
        if (started_) emit(Event::Update);
    } else if (type == 0x30) {
        for (int i = 1; i <= std::min(n, 5); i++) {
            char c = (char)(b[i] & 0x7F);
            if (c == '\r' || c == '\n') {
                double la, lo;
                if (gpsLine(gps_, &la, &lo) && plausible(gps_.rfind("$$CRC", 0) == 0, la, lo) &&
                    !(call_.position && la == call_.latitude && lo == call_.longitude)) {
                    call_.position = true;
                    call_.latitude = la;
                    call_.longitude = lo;
                    if (started_) emit(Event::Update);
                }
                gps_.clear();
            } else if (c < 0x20 || c == 0x7F || gps_.size() >= 200) {
                gps_.clear();
            } else {
                gps_ += c;
            }
        }
    }
}

bool DstarDecoder::setHeader(const uint8_t h[41]) {
    Event e = call_;
    e.header = true;
    memcpy(e.flag, h, 3);
    e.rpt2 = text(h + 3, 8);
    e.rpt1 = text(h + 11, 8);
    e.ur = text(h + 19, 8);
    e.my = text(h + 27, 8);
    e.suffix = text(h + 35, 4);
    bool changed = !call_.header || e.rpt2 != call_.rpt2 || e.rpt1 != call_.rpt1 || e.ur != call_.ur || e.my != call_.my || e.suffix != call_.suffix;
    call_ = e;
    return changed;
}

void DstarDecoder::emit(Event::Kind k) {
    call_.kind = k;
    std::lock_guard<std::mutex> l(mtx_);
    pushOut(call_);
}

void DstarDecoder::endCall() {
    if (started_) emit(Event::End);
    started_ = false;
    fast_ = false;
    voiceFirst_ = true;
    call_ = Event();
    state_ = Idle;
    bestEnd_ = -1;
    bestCorr_ = 0;
}

void DstarDecoder::retuned(int64_t hz) {
    if (std::llabs(hz - tunedHz_) < kChannelHz / 2) return;  // fine tuning: still the same channel
    tunedHz_ = hz;
    endCall();  // back to the search: a header, or two data syncs, of the new channel start the next one
}

std::vector<DstarDecoder::Event> DstarDecoder::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Event> r;
    r.swap(out_);
    return r;
}
