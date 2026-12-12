// P25 phase 1 network display, see p25.h.
#include "p25.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {
constexpr float kPi = 3.14159265358979f;
// BCH(63,16,23) generator polynomial, octal 6331 1413 6723 5453 (degree 47)
constexpr uint64_t kGen = 0xCD930BDD3B2BULL;
// rate 1/2 trellis: constellation point sent for (state = last input dibit, input dibit), as 4 bits
constexpr uint8_t kTrellis[4][4] = {{0x2, 0xC, 0x1, 0xF}, {0xE, 0x0, 0xD, 0x3}, {0x9, 0x7, 0xA, 0x4}, {0x5, 0xB, 0x6, 0x8}};
// pairs of dibits are sent column by column from 4 columns of 13, 12, 12, 12 (coded pair c is in
// column c % 4, row c / 4)
constexpr int kColumn[4] = {0, 13, 25, 37};

int bits(const uint8_t* b, int from, int n) {  // bit 0 = most significant bit of b[0]
    int v = 0;
    for (int i = from; i < from + n; i++) v = v << 1 | ((b[i >> 3] >> (7 - (i & 7))) & 1);
    return v;
}

const uint64_t* nidTable() {
    static std::vector<uint64_t> t;
    static bool init = [] {
        t.resize(65536);
        for (int i = 0; i < 65536; i++) t[(size_t)i] = P25Decoder::nidEncode(i >> 4, i & 15);
        return true;
    }();
    (void)init;
    return t.data();
}

bool validDuid(int d) { return d == 0 || d == 3 || d == 5 || d == 7 || d == 10 || d == 12 || d == 15; }

int duKind(int d) {
    switch (d) {
        case 0: return P25Decoder::DuHdu;
        case 3: return P25Decoder::DuTdu;
        case 5: case 10: return P25Decoder::DuLdu;
        case 7: return P25Decoder::DuTsdu;
        case 12: return P25Decoder::DuPdu;
        default: return P25Decoder::DuTdulc;
    }
}

// frame-relative dibit index (0 = first sync dibit) is a status symbol after every 35 dibits
bool isStatus(int i) { return i % 36 == 35; }
}  // namespace

const int8_t P25Decoder::kSync[24] = {3, 3, 3, 3, 3, -3, 3, 3, -3, -3, 3, 3, -3, -3, -3, -3, 3, -3, 3, -3, -3, -3, -3, -3};

uint64_t P25Decoder::nidEncode(int nac, int duid) {
    const uint64_t info = (uint64_t)(nac & 0xFFF) << 4 | (uint64_t)(duid & 15);
    uint64_t r = info << 47;
    for (int b = 62; b >= 47; b--)
        if ((r >> b) & 1) r ^= kGen << (b - 47);
    return info << 47 | r;
}

bool P25Decoder::nidDecode(uint64_t rx, int& nac, int& duid, int& errors) {
    // minimum distance over all 65536 codewords (63 bits), unique and at most 8 errors; the 64th
    // bit must be the one this DUID has
    const uint64_t* t = nidTable();
    const uint64_t r63 = rx >> 1;
    int best = 64, second = 64, bi = -1;
    for (int i = 0; i < 65536; i++) {
        int d = __builtin_popcountll(t[i] ^ r63);
        if (d < best) { second = best; best = d; bi = i; }
        else if (d < second) second = d;
    }
    if (bi < 0 || best > 8 || second <= best) return false;
    nac = bi >> 4;
    duid = bi & 15;
    errors = best;
    if (!validDuid(duid)) return false;
    const int par = (duid == 5 || duid == 10) ? 1 : 0;
    return (int)(rx & 1) == par;
}

int P25Decoder::tsbkDecode(const uint8_t* d, uint8_t* out) {
    // deinterleave: coded pair c sits at sent pair kColumn[c % 4] + c / 4; 49 codewords of 4 bits
    uint8_t cw[49];
    for (int c = 0; c < 49; c++) {
        const int p = kColumn[c % 4] + c / 4;
        cw[c] = (uint8_t)((d[2 * p] & 3) << 2 | (d[2 * p + 1] & 3));
    }
    // Viterbi, 4 states, Hamming metric; starts in state 0, the last (49th) input is the zero flush
    int pm[4] = {0, 1000, 1000, 1000}, nm[4];
    uint8_t surv[49][4];
    for (int k = 0; k < 49; k++) {
        for (int s = 0; s < 4; s++) nm[s] = 1 << 20;
        for (int s = 0; s < 4; s++)
            for (int u = 0; u < 4; u++) {
                int m = pm[s] + __builtin_popcount((unsigned)(cw[k] ^ kTrellis[s][u]));
                if (m < nm[u]) { nm[u] = m; surv[k][u] = (uint8_t)s; }
            }
        std::copy(nm, nm + 4, pm);
    }
    int s = 0;
    uint8_t in[49];
    for (int k = 48; k >= 0; k--) {
        in[k] = (uint8_t)s;
        s = surv[k][s];
    }
    std::memset(out, 0, 12);
    for (int k = 0; k < 48; k++) out[k >> 2] = (uint8_t)(out[k >> 2] | in[k] << (6 - 2 * (k & 3)));
    return pm[0];
}

bool P25Decoder::crcOk(const uint8_t* b) {
    // CRC-CCITT over the first 80 bits, no preset, sent inverted
    unsigned r = 0;
    for (int i = 0; i < 80; i++) {
        unsigned top = ((r >> 15) & 1u) ^ (unsigned)((b[i >> 3] >> (7 - (i & 7))) & 1);
        r = (r << 1) & 0xFFFF;
        if (top) r ^= 0x1021;
    }
    return (r ^ 0xFFFF) == (unsigned)(b[10] << 8 | b[11]);
}

long long P25Decoder::Site::frequencyOf(int channel) const {
    const Iden& d = iden[(channel >> 12) & 15];
    if (!d.valid || d.spacingHz <= 0) return 0;
    const int n = channel & 0xFFF;
    return d.baseHz + (long long)d.spacingHz * (d.tdma && d.slots > 0 ? n / d.slots : n);
}

int P25Decoder::parseTsbk(const uint8_t* b, Site& s, long long now, int& drop) {
    // octet 0: LB, P, opcode; octet 1: MFID. Bit numbers below count from the first bit sent.
    const int protect = (b[0] >> 6) & 1, op = b[0] & 0x3F, mfid = b[1];
    if (protect) { drop = DropProtected; return -1; }
    if (mfid != 0) { drop = DropVendor; return -1; }
    switch (op) {
        case 0x3B:  // network status broadcast
            s.lra = bits(b, 16, 8); s.wacn = bits(b, 24, 20); s.sysid = bits(b, 44, 12); s.channel = bits(b, 56, 16); s.ssc = bits(b, 72, 8);
            return op;
        case 0x3A:  // RFSS status broadcast
            s.rfssLra = bits(b, 16, 8); s.netActive = bits(b, 27, 1); s.rfssSysid = bits(b, 28, 12); s.rfss = bits(b, 40, 8);
            s.site = bits(b, 48, 8); s.rfssChannel = bits(b, 56, 16); s.rfssSsc = bits(b, 72, 8);
            return op;
        case 0x3D: {  // identifier update: bandwidth 125 Hz, offset 250 kHz with sign, spacing 125 Hz, base 5 Hz
            Iden& d = s.iden[bits(b, 16, 4)];
            d.kind = op; d.tdma = false; d.slots = 1;
            d.bandwidthHz = bits(b, 20, 9) * 125;
            d.offsetHz = (long long)bits(b, 30, 8) * 250000 * (bits(b, 29, 1) ? 1 : -1);
            d.spacingHz = bits(b, 38, 10) * 125;
            d.baseHz = (long long)(uint32_t)bits(b, 48, 32) * 5;
            return op;
        }
        case 0x34:    // identifier update VHF/UHF: bandwidth code (4 = 6.25, 5 = 12.5 kHz), offset in spacings
        case 0x33: {  // identifier update TDMA: channel type (0-2 FDMA, 3 and 5 two slots, 4 four slots)
            Iden& d = s.iden[bits(b, 16, 4)];
            const int code = bits(b, 20, 4);
            d.kind = op;
            d.spacingHz = bits(b, 38, 10) * 125;
            d.offsetHz = (long long)bits(b, 25, 13) * d.spacingHz * (bits(b, 24, 1) ? 1 : -1);
            d.baseHz = (long long)(uint32_t)bits(b, 48, 32) * 5;
            if (op == 0x34) {
                d.bandwidthHz = code == 4 ? 6250 : code == 5 ? 12500 : 0;
                d.tdma = false; d.slots = 1;
            } else {
                static const int bw[6] = {12500, 12500, 6250, 12500, 25000, 12500}, sl[6] = {1, 1, 1, 2, 4, 2};
                d.bandwidthHz = code < 6 ? bw[code] : 0;
                d.slots = code < 6 ? sl[code] : 1;
                d.tdma = code >= 3 && code <= 5;
            }
            return op;
        }
        case 0x3C: {  // adjacent status broadcast
            Adjacent a;
            a.lra = bits(b, 16, 8); a.flags = bits(b, 24, 4); a.sysid = bits(b, 28, 12); a.rfss = bits(b, 40, 8);
            a.site = bits(b, 48, 8); a.channel = bits(b, 56, 16); a.ssc = bits(b, 72, 8); a.last = now;
            auto it = std::find_if(s.adjacent.begin(), s.adjacent.end(), [&](const Adjacent& x) { return x.sysid == a.sysid && x.rfss == a.rfss && x.site == a.site; });
            if (it != s.adjacent.end()) *it = a;
            else if (s.adjacent.size() < 32) s.adjacent.push_back(a);
            return op;
        }
        case 0x38:  // system service broadcast
            s.svcAvail = bits(b, 24, 24); s.svcSupp = bits(b, 48, 24); s.prio = bits(b, 72, 8);
            return op;
        default:
            drop = DropOpcode;
            return -1;
    }
}

P25Decoder::P25Decoder() : y_(kRing), x_(kSps) { reset(); }

void P25Decoder::reset() {
    std::fill(y_.begin(), y_.end(), 0.f);
    std::fill(x_.begin(), x_.end(), cf(0, 0));
    prev_ = cf(1, 0);
    off_ = rot_ = 0;
    n_ = scan_ = 0;
    lastGood_ = -1;
    run_ = 0;
    nacCand_ = -1;
    nacCount_ = 0;
    chainStart_ = -1;
    chainNac_ = -1;
    chain_ = chainBusyIdle_ = chainTalk_ = 0;
    pend_ = Site();
    std::lock_guard<std::mutex> l(mtx_);
    site_ = Site();
    st_ = Stats();
}

void P25Decoder::feed(const cf* x, size_t n) {
    // carrier offset from the mean of the per-sample discriminator (time constant 0.3 s) is turned
    // out of the signal first; then the phase step over one symbol: +-1, +-3 (units of pi/4) for
    // C4FM and CQPSK alike
    for (size_t i = 0; i < n; i++) {
        cf v = x[i];
        if (!std::isfinite(v.real()) || !std::isfinite(v.imag())) v = cf(0, 0);
        const float d = std::arg(v * std::conj(prev_));
        prev_ = v;
        if (std::isfinite(d)) off_ += (d - off_) * (1.f / (0.3f * kRate));
        rot_ = std::fmod(rot_ - off_, 2 * kPi);
        v *= std::polar(1.f, rot_);
        cf& old = x_[(size_t)(n_ % kSps)];
        y_[(size_t)n_ & kMask] = std::arg(v * std::conj(old)) / (kPi / 4);
        old = v;
        n_++;
    }
    process();
}

int P25Decoder::dibitAt(long long s, float dc, float unit, float pol) const {
    const float v = (at(s) - dc) / unit * pol;  // +3, +1, -1, -3 -> 01, 00, 10, 11
    return v >= 2 ? 1 : v >= 0 ? 0 : v >= -2 ? 2 : 3;
}

void P25Decoder::process() {
    // a frame needs sync and NID (57 dibits); a TSDU up to three TSBKs: 57 + 3 x 98 + status
    const long long need = 368LL * kSps;
    if (scan_ < n_ - (long long)kRing + need + 64) scan_ = n_ - (long long)kRing + need + 64;
    if (scan_ < kSps) scan_ = kSps;
    while (scan_ + need < n_) {
        // normalized correlation with the sync at symbol spacing; both polarities
        float c = 0, e = 0;
        for (int k = 0; k < 24; k++) {
            const float v = at(scan_ + (long long)k * kSps);
            c += v * kSync[k];
            e += v * v;
        }
        const float r = e > 0 ? c / std::sqrt(e * 24 * 9) : 0;
        if (std::fabs(r) > 0.85f) {
            // best sample offset nearby, then levels from the sync itself
            long long best = scan_;
            float bc = std::fabs(r);
            for (int o = 1; o < kSps; o++) {
                float c2 = 0, e2 = 0;
                for (int k = 0; k < 24; k++) {
                    const float v = at(scan_ + o + (long long)k * kSps);
                    c2 += v * kSync[k];
                    e2 += v * v;
                }
                const float r2 = e2 > 0 ? std::fabs(c2) / std::sqrt(e2 * 24 * 9) : 0;
                if (r2 > bc) { bc = r2; best = scan_ + o; }
            }
            const float pol = r > 0 ? 1.f : -1.f;
            float hi = 0, lo = 0;
            int nh = 0, nl = 0;
            for (int k = 0; k < 24; k++) {
                const float v = at(best + (long long)k * kSps) * pol;
                if (kSync[k] > 0) { hi += v; nh++; } else { lo += v; nl++; }
            }
            hi /= (float)nh; lo /= (float)nl;
            const float unit = (hi - lo) / 6, dc = (hi + lo) / 2 * pol;
            if (unit > 0.3f && frame(best, dc, unit, pol)) continue;  // frame() moved scan_ on
            scan_ = best + 1;
            continue;
        }
        scan_++;
    }
    std::lock_guard<std::mutex> l(mtx_);
    if (lastGood_ >= 0 && n_ - lastGood_ > kRate) { st_.locked = st_.outbound = false; run_ = 0; }
    if (site_.valid && lastGood_ >= 0 && n_ - lastGood_ > 15LL * kRate) site_.valid = false;
}

bool P25Decoder::frame(long long s, float dc, float unit, float pol) {
    // the sync itself must be within 4 bit errors (dibits 01 / 11 for +3 / -3)
    int serr = 0;
    for (int k = 0; k < 24; k++) {
        const int d = dibitAt(s + (long long)k * kSps, dc, unit, pol), want = kSync[k] > 0 ? 1 : 3;
        serr += __builtin_popcount((unsigned)(d ^ want));
    }
    if (serr > 4) return false;
    // NID: 33 dibits after the sync, the 12th of them (frame dibit 35) is a status symbol
    uint64_t nid = 0;
    int idx = 24;
    for (int k = 0; k < 32; idx++) {
        if (isStatus(idx)) continue;
        nid = nid << 2 | (uint64_t)dibitAt(s + (long long)idx * kSps, dc, unit, pol);
        k++;
    }
    int nac, duid, errs;
    if (!nidDecode(nid, nac, duid, errs)) return false;
    const long long now = s;
    bool shownNac;
    {
        std::lock_guard<std::mutex> l(mtx_);
        st_.syncs++;
        st_.du[duKind(duid)]++;
        st_.inverted = pol < 0;
        st_.freqErrHz = off_ * kRate / (2 * kPi) + dc * 600;
        if (lastGood_ < 0 || now - lastGood_ > kRate) run_ = 0;
        if (++run_ >= kLockFrames) st_.locked = true;
        lastGood_ = now;
        // the NAC is taken when the same value came three times in a row
        if (nac == nacCand_) nacCount_++;
        else { nacCand_ = nac; nacCount_ = 1; }
        if (nacCount_ >= 3 && site_.nac != nac) {
            // another station on this channel: its values start afresh, none of the last one's stay
            site_ = Site();
            site_.nac = nac;
            pend_ = Site();
        }
        shownNac = nac == site_.nac;
        if (shownNac) st_.nids++;
    }
    scan_ = s + (long long)idx * kSps - kSps / 2;
    // ---- demultiplexing: nothing but the TSDU is read past its NID ----
    if (duid != 7) {
        chain_ = 0;
        chainStart_ = -1;
        return true;
    }
    // ---- only from a base station's outbound control channel: back to back, busy/idle status ----
    bool next = false;
    if (chainStart_ >= 0 && nac == chainNac_)
        for (int len : {180, 288, 360}) next |= std::llabs(s - chainStart_ - (long long)len * kSps) <= kSps / 2;
    if (!next) chain_ = chainBusyIdle_ = chainTalk_ = 0;
    chain_++;
    chainStart_ = s;
    chainNac_ = nac;
    for (int i = 35; i < 180; i += 36) {  // the status symbols every TSDU has (the shortest is 180 dibits)
        const int v = dibitAt(s + (long long)i * kSps, dc, unit, pol);
        if (v == 1 || v == 3) chainBusyIdle_++;
        else if (v == 0) chainTalk_++;
    }
    // and only blocks of the station whose NAC is shown, so that two stations never mix
    const bool outbound = chain_ >= kOutboundFrames && chainBusyIdle_ >= 3 && chainBusyIdle_ > chainTalk_ && shownNac;
    {
        std::lock_guard<std::mutex> l(mtx_);
        st_.outbound = outbound;
        if (!outbound) st_.notOutbound++;
    }
    if (!outbound) {
        scan_ = s + 180LL * kSps - kSps / 2;  // the next sync may follow the shortest TSDU
        return true;
    }
    for (int b = 0; b < 3; b++) {
        uint8_t d[98];
        for (int k = 0; k < 98; idx++) {
            if (isStatus(idx)) continue;
            d[k++] = (uint8_t)dibitAt(s + (long long)idx * kSps, dc, unit, pol);
        }
        scan_ = s + (long long)idx * kSps - kSps / 2;
        if (!tsbk(d, now)) break;  // last block or CRC failed
    }
    return true;
}

bool P25Decoder::tsbk(const uint8_t* d, long long now) {
    uint8_t b[12];
    tsbkDecode(d, b);
    const bool ok = crcOk(b);
    {
        std::lock_guard<std::mutex> l(mtx_);
        st_.tsbks++;
        if (!ok) st_.crcErrors++;
    }
    if (!ok) return false;
    const bool last = b[0] >> 7;
    Site t = pend_;
    int drop = -1;
    const int op = parseTsbk(b, t, now, drop);
    std::lock_guard<std::mutex> l(mtx_);
    if (op < 0) {
        st_.dropped[drop]++;
        return !last;
    }
    st_.parsed++;
    // a broadcast is shown when the same content came twice in a row
    Site& s = site_;
    switch (op) {
        case 0x3B:
            if (pend_.nsb && pend_.wacn == t.wacn && pend_.sysid == t.sysid && pend_.lra == t.lra && pend_.channel == t.channel && pend_.ssc == t.ssc) {
                s.nsb = true; s.wacn = t.wacn; s.sysid = t.sysid; s.lra = t.lra; s.channel = t.channel; s.ssc = t.ssc; s.valid = true;
            }
            pend_.nsb = true;
            pend_.wacn = t.wacn; pend_.sysid = t.sysid; pend_.lra = t.lra; pend_.channel = t.channel; pend_.ssc = t.ssc;
            break;
        case 0x3A:
            if (pend_.rfssValid && pend_.rfss == t.rfss && pend_.site == t.site && pend_.rfssSysid == t.rfssSysid && pend_.rfssLra == t.rfssLra &&
                pend_.rfssChannel == t.rfssChannel && pend_.rfssSsc == t.rfssSsc && pend_.netActive == t.netActive) {
                s.rfssValid = true; s.rfss = t.rfss; s.site = t.site; s.rfssSysid = t.rfssSysid; s.rfssLra = t.rfssLra;
                s.rfssChannel = t.rfssChannel; s.rfssSsc = t.rfssSsc; s.netActive = t.netActive; s.valid = true;
            }
            pend_.rfssValid = true;
            pend_.rfss = t.rfss; pend_.site = t.site; pend_.rfssSysid = t.rfssSysid; pend_.rfssLra = t.rfssLra;
            pend_.rfssChannel = t.rfssChannel; pend_.rfssSsc = t.rfssSsc; pend_.netActive = t.netActive;
            break;
        case 0x3D: case 0x34: case 0x33: {
            const int i = b[2] >> 4;
            const Iden& o = pend_.iden[i];
            const Iden& n = t.iden[i];
            if (o.valid && o.kind == n.kind && o.baseHz == n.baseHz && o.offsetHz == n.offsetHz && o.spacingHz == n.spacingHz &&
                o.bandwidthHz == n.bandwidthHz && o.slots == n.slots) {
                s.iden[i] = n;
                s.iden[i].valid = true;
            }
            pend_.iden[i] = n;
            pend_.iden[i].valid = true;
            break;
        }
        case 0x3C: {
            // t.adjacent holds the new reading in place of the old one: compare with pend_
            for (const Adjacent& a : t.adjacent) {
                if (a.last != now) continue;
                auto po = std::find_if(pend_.adjacent.begin(), pend_.adjacent.end(), [&](const Adjacent& x) { return x.sysid == a.sysid && x.rfss == a.rfss && x.site == a.site; });
                if (po != pend_.adjacent.end() && po->lra == a.lra && po->channel == a.channel && po->flags == a.flags && po->ssc == a.ssc) {
                    auto it = std::find_if(s.adjacent.begin(), s.adjacent.end(), [&](const Adjacent& x) { return x.sysid == a.sysid && x.rfss == a.rfss && x.site == a.site; });
                    if (it != s.adjacent.end()) *it = a;
                    else if (s.adjacent.size() < 32) s.adjacent.push_back(a);
                }
            }
            pend_.adjacent = t.adjacent;
            break;
        }
        case 0x38:
            if (pend_.ssb && pend_.svcAvail == t.svcAvail && pend_.svcSupp == t.svcSupp && pend_.prio == t.prio) {
                s.ssb = true; s.svcAvail = t.svcAvail; s.svcSupp = t.svcSupp; s.prio = t.prio;
            }
            pend_.ssb = true;
            pend_.svcAvail = t.svcAvail; pend_.svcSupp = t.svcSupp; pend_.prio = t.prio;
            break;
    }
    // neighbours not heard for 60 s leave the list
    const long long old = now - 60LL * kRate;
    s.adjacent.erase(std::remove_if(s.adjacent.begin(), s.adjacent.end(), [&](const Adjacent& a) { return a.last < old; }), s.adjacent.end());
    pend_.adjacent.erase(std::remove_if(pend_.adjacent.begin(), pend_.adjacent.end(), [&](const Adjacent& a) { return a.last < old; }), pend_.adjacent.end());
    return !last;
}
