// TETRA host test: own base station transmitter after ETSI EN 300 392-2 (synchronization and
// normal continuous downlink bursts, BSCH/SCH-HD coding with CRC, RCPC 2/3, interleaving and
// scrambling, pi/4-DQPSK with root raised cosine pulses) at 1.92 MS/s (and 240 kS/s) -> AnalogRx 25 kHz channel
// -> TetraDecoder. Checks the cell identity (SYNC) and the system information (SYSINFO), with
// noise, a carrier offset, a sample clock error, a cell change and noise alone. The transmitter maps
// the broadcast channels like a control carrier (clause 9.5.2, table 9.29): in frame 18 the BSCH in
// the synchronization burst of the timeslot with (MN + TN) mod 4 = 3, with other signalling (SCH/HD)
// in its block 2, and the BNCH in block 2 of the normal burst with (MN + TN) mod 4 = 1.
// The station checks: the error vector magnitude of the symbols over a noise sweep, burst and SYNC
// success at the positions the cell must send them, the CRC of BSCH and BNCH counted apart, the
// further SYSINFO fields with the security flags of the extended services broadcast, and a carrier
// whose other blocks all hold decodable SYSINFO of another cell: none of them may be read.
#include "analog_rx.h"
#include "tetra.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

static int fails = 0;
// Gaussian noise from the generator's raw output (Box-Muller): the same numbers with every standard
// library, unlike std::normal_distribution
static double gauss(std::mt19937& rng) {
    const double u1 = (rng() + 0.5) / 4294967296.0, u2 = (rng() + 0.5) / 4294967296.0;
    return std::sqrt(-2 * std::log(u1)) * std::cos(2 * M_PI * u2);
}
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

using B = std::vector<uint8_t>;
static void put(B& b, long v, int n) { for (int i = n - 1; i >= 0; i--) b.push_back((uint8_t)((v >> i) & 1)); }

struct CellCfg {
    int mcc, mnc, cc, la, band, carrier, offset, bs; bool cck = false;
    // SYSINFO fields the first tests leave at these values; opt/optVal: optional field flag and its 20 bits
    int duplex = 1, reverse = 0, secondary = 0, access = 0, timeout = 0, opt = 0; long optVal = 0;
};
// When set, every block the decoder must leave alone (block 2 of the synchronization bursts, both
// half slots of the other signalling bursts) carries a SYSINFO of this cell instead, with a right CRC
// and the real cell's scrambling: had the decoder read any of them, its values would show.
static const CellCfg* gDecoy = nullptr;

static B syncPdu(const CellCfg& c, int tn, int fn, int mn) {
    B b;
    put(b, 3, 4); put(b, c.cc, 6); put(b, tn - 1, 2); put(b, fn, 5); put(b, mn, 6);
    put(b, 0, 2); put(b, 0, 3); put(b, 0, 1); put(b, 0, 1); put(b, 0, 1);       // sharing .. reserved
    put(b, c.mcc, 10); put(b, c.mnc, 14); put(b, 2, 2); put(b, 1, 2); put(b, 1, 1);
    return b;
}
static B sysinfoPdu(const CellCfg& c) {
    B b;
    put(b, 2, 2); put(b, 0, 2); put(b, c.carrier, 12); put(b, c.band, 4); put(b, c.offset, 2);
    put(b, c.duplex, 3); put(b, c.reverse, 1); put(b, c.secondary, 2); put(b, 5, 3); put(b, 2, 4); put(b, c.access, 4); put(b, c.timeout, 4);
    put(b, c.cck, 1); put(b, 0x1234, 16); put(b, c.opt, 2); put(b, c.optVal, 20);  // hyperframe number or CCK id
    put(b, c.la, 14); put(b, 0xFFFF, 16); put(b, c.bs, 12);
    return b;
}
static B otherPdu(std::mt19937& rng) {  // MAC-RESOURCE-like block (type 00): the decoder must not use it
    if (gDecoy) return sysinfoPdu(*gDecoy);
    B b;
    put(b, 0, 2);
    for (int i = 2; i < 124; i++) b.push_back((uint8_t)(rng() & 1));
    return b;
}

static int dphi(int b1, int b2) { return b1 == 0 ? (b2 == 0 ? 1 : 3) : (b2 == 1 ? 5 : 7); }  // units of pi/4, mod 8
// clause 9.4.4.3.6: the pair at 1-based bit position pos cancels the phase of symbols n1..n2
static void phaseAdjust(B& bits, int pos, int n1, int n2) {
    int sum = 0;
    for (int n = n1; n <= n2; n++) sum += dphi(bits[2 * n - 2], bits[2 * n - 1]);
    int want = ((-sum) % 8 + 8) % 8;
    static const int pairs[4][2] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
    for (auto& p : pairs)
        if (dphi(p[0], p[1]) == want) { bits[pos - 1] = (uint8_t)p[0]; bits[pos] = (uint8_t)p[1]; }
}

static B syncBurst(const CellCfg& c, int tn, int fn, int mn, std::mt19937& rng, bool spoil, bool bnch = false) {
    B b(510);
    for (int i = 0; i < 12; i++) b[i] = TetraDecoder::kNormal3[10 + i];
    for (int i = 0; i < 80; i++) b[14 + i] = (i < 8 || i >= 72) ? 1 : 0;
    B sb = TetraDecoder::encodeBlock(syncPdu(c, tn, fn, mn), 0);
    if (spoil) for (int i = 0; i < 120; i += 3) sb[i] ^= 1;
    std::copy(sb.begin(), sb.end(), b.begin() + 94);
    for (int i = 0; i < 38; i++) b[214 + i] = TetraDecoder::kSyncSeq[i];
    for (int i = 0; i < 30; i++) b[252 + i] = (uint8_t)(rng() & 1);
    // block 2: SCH/HD on a control carrier (other signalling), BNCH only where the BNCH is mapped
    B k2 = TetraDecoder::encodeBlock(bnch ? sysinfoPdu(c) : otherPdu(rng), TetraDecoder::extendedColour(c.mcc, c.mnc, c.cc));
    std::copy(k2.begin(), k2.end(), b.begin() + 282);
    for (int i = 0; i < 10; i++) b[500 + i] = TetraDecoder::kNormal3[i];
    phaseAdjust(b, 13, 8, 108);
    phaseAdjust(b, 499, 109, 249);
    return b;
}

static B normalBurst(const CellCfg& c, bool signalling, std::mt19937& rng, bool bnch = false) {
    B b(510);
    for (int i = 0; i < 12; i++) b[i] = TetraDecoder::kNormal3[10 + i];
    const uint32_t ecc = TetraDecoder::extendedColour(c.mcc, c.mnc, c.cc);
    B k1, k2;
    if (signalling) {
        k1 = TetraDecoder::encodeBlock(otherPdu(rng), ecc);
        k2 = TetraDecoder::encodeBlock(bnch ? sysinfoPdu(c) : otherPdu(rng), ecc);
    } else {
        for (int i = 0; i < 216; i++) { k1.push_back((uint8_t)(rng() & 1)); k2.push_back((uint8_t)(rng() & 1)); }
    }
    std::copy(k1.begin(), k1.end(), b.begin() + 14);
    for (int i = 0; i < 14; i++) b[230 + i] = (uint8_t)(rng() & 1);
    const uint8_t* tr = signalling ? TetraDecoder::kNormal2 : TetraDecoder::kNormal1;
    for (int i = 0; i < 22; i++) b[244 + i] = tr[i];
    for (int i = 0; i < 16; i++) b[266 + i] = (uint8_t)(rng() & 1);
    std::copy(k2.begin(), k2.end(), b.begin() + 282);
    for (int i = 0; i < 10; i++) b[500 + i] = TetraDecoder::kNormal3[i];
    phaseAdjust(b, 13, 8, 122);
    phaseAdjust(b, 499, 123, 249);
    return b;
}

// A synchronization burst that is not what the cell sends (forged): other identity and/or counters.
struct Forged { int syncNo; CellCfg cell; int fnShift; };
// Slot numbers (counted from 0 within one carrier() call) of the SYNC and BNCH bursts sent.
struct TxLog { std::vector<int> sync, bnch; };

// Continuous main carrier: timeslot 1 = signalling (MCCH), timeslots 2-4 = traffic, except frame 18,
// the control frame: BSCH in a synchronization burst where (MN + TN) mod 4 = 3, BNCH in block 2 of a
// normal burst where (MN + TN) mod 4 = 1, signalling in the other two timeslots. nSlots from frame fn0.
static void carrier(std::vector<std::complex<double>>& sym, const CellCfg& c, int nSlots, std::mt19937& rng, int spoilEvery = 0,
                    const std::vector<Forged>& forged = {}, TxLog* log = nullptr) {
    double ph = 0.3;
    int fn = 15, mn = 7, syncs = 0;
    for (int s = 0; s < nSlots; s++) {
        int tn = s % 4 + 1;
        if (s && tn == 1 && ++fn > 18) { fn = 1; mn = mn % 60 + 1; }
        B b;
        if (fn == 18 && (mn + tn) % 4 == 3) {
            ++syncs;
            if (log) log->sync.push_back(s);
            const Forged* f = nullptr;
            for (auto& x : forged) if (x.syncNo == syncs) f = &x;
            // a forged one keeps a right CRC; its frame number is shifted (wrong counters)
            b = f ? syncBurst(f->cell, tn, (fn - 1 + f->fnShift) % 18 + 1, mn, rng, false)
                  : syncBurst(c, tn, fn, mn, rng, spoilEvery && (syncs % spoilEvery == 0));
        } else if (fn == 18 && (mn + tn) % 4 == 1) {
            if (log) log->bnch.push_back(s);
            b = normalBurst(c, true, rng, true);
        } else {
            b = normalBurst(c, tn == 1 || fn == 18, rng);
        }
        for (int j = 0; j < 255; j++) {
            ph += dphi(b[2 * j], b[2 * j + 1]) * M_PI / 4;
            sym.push_back(std::polar(1.0, ph));
        }
    }
}

static double rrc(double t) {
    const double a = 0.35;
    if (std::fabs(t) < 1e-9) return 1 - a + 4 * a / M_PI;
    if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-6)
        return a / std::sqrt(2.0) * ((1 + 2 / M_PI) * std::sin(M_PI / (4 * a)) + (1 - 2 / M_PI) * std::cos(M_PI / (4 * a)));
    return (std::sin(M_PI * t * (1 - a)) + 4 * a * t * std::cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - 16 * a * a * t * t));
}

struct Result { TetraDecoder::Cell cell; TetraDecoder::Stats st; std::vector<TetraDecoder::Cell> seen; int validBlocks = 0; std::vector<int> mccs; };

// narrow: the reduced input (240 kS/s, AnalogRx::kNarrowRate) the app takes in "Fokus" on one carrier
static Result run(const std::vector<std::complex<double>>& sym, double noise, double ferr, double ppm, bool narrow = false) {
    const double fs = narrow ? AnalogRx::kNarrowRate : 1920000, off = narrow ? -50000 : -300000, sps = fs / (18000.0 * (1 + ppm * 1e-6));
    const size_t ns = (size_t)(sym.size() * sps) + 2000;
    std::vector<std::complex<double>> bb(ns);
    const int span = 8;
    for (size_t s = 0; s < sym.size(); s++) {
        if (sym[s] == std::complex<double>(0)) continue;
        double c = 1000 + s * sps;
        for (long i = (long)(c - span * sps); i <= (long)(c + span * sps); i++)
            if (i >= 0 && i < (long)ns) bb[(size_t)i] += sym[s] * rrc((i - c) / sps);
    }
    std::mt19937 rng(7);
    // the same noise density in the channel at both rates (as dmr_test does)
    const double sigma = narrow ? noise / std::sqrt(8.0) : noise;
    auto nd = [&](std::mt19937& g) { return sigma * gauss(g); };
    std::vector<uint8_t> cu8(2 * ns);
    for (size_t i = 0; i < ns; i++) {
        std::complex<double> x = bb[i] * 0.12 * std::polar(1.0, 2 * M_PI * (off + ferr) * i / fs);
        cu8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (x.real() + nd(rng))), 0, 255);
        cu8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (x.imag() + nd(rng))), 0, 255);
    }
    AudioOut ao;
    AnalogRx rx(ao);
    TetraDecoder dec;
    if (narrow) rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(off);
    rx.setDemod(Demod::AM, 25000);
    rx.setSquelch(-200);
    rx.setIqSink([&](const std::complex<float>* p, size_t n) { dec.feed(p, n); });
    Result r;
    for (size_t i = 0; i < cu8.size(); i += 65536) {
        rx.onSamples(cu8.data() + i, std::min<size_t>(65536, cu8.size() - i));
        auto c = dec.cell();
        r.validBlocks += c.valid;
        if (c.valid) r.mccs.push_back(c.mcc);
        if (c.valid && c.sysinfo && (r.seen.empty() || r.seen.back().mcc != c.mcc || r.seen.back().mnc != c.mnc)) r.seen.push_back(c);
    }
    r.cell = dec.cell();
    r.st = dec.stats();
    return r;
}

static bool fieldsOk(const TetraDecoder::Cell& c, const CellCfg& e) {
    return c.valid && c.sysinfo && c.mcc == e.mcc && c.mnc == e.mnc && c.colour == e.cc && c.la == e.la &&
           c.band == e.band && c.carrier == e.carrier && c.bsService == e.bs && c.systemCode == 3 && c.cellLoad == 1 && c.lateEntry;
}

// The spectrum search's check of one carrier (Tetra.kt TetraCheck, TetraCheckTiming): the decoder
// is started on the centre the search spectrum measured, which can be up to about 1 kHz beside the
// carrier, among neighbours 25 kHz away and the stick's lines, at any point of the multiframe.
// Measured here, read every 100 ms like the search does: when the decoder is in step with the
// bursts, when the cell is shown and when its SYSINFO came. The decoder finds the bursts only by
// the training sequence of the synchronization burst, which a carrier sends once per multiframe
// (1.02 s, frame 18); that burst carries the first SYNC, the cell is shown with the second one a
// multiframe later, and the BNCH follows in frame 18 of the same or the next multiframe. Each of
// the three times so allows one missed synchronization burst or BNCH: kCheckLockMs for the
// bursts, then kCheckCellMs for the cell, then kCheckInfoMs for the SYSINFO. The decoder misses
// the first synchronization burst now and then also on a clean carrier (in about one start in
// ten here, twice in a row in about one in a hundred): such a carrier is listed without TETRA
// bursts. So per case one of the start positions may come too late; at 12 dB half of them.
static constexpr int kCheckLockMs = 2200, kCheckCellMs = 2300, kCheckInfoMs = 2200;

struct BandCarrier { std::vector<std::complex<double>> sym; double off; double amp; };  // sym empty: an unmodulated line

// carriers (pi/4-DQPSK with root raised cosine pulses) and noise -> u8 I/Q at 240 kS/s, the input
// of "Fokus" (the search itself reads the whole band; the decoder works alike at both, see above)
static std::vector<uint8_t> bandIq(const std::vector<BandCarrier>& cs, double seconds, double noise, std::mt19937& rng, double* snrDb = nullptr) {
    const double fs = AnalogRx::kNarrowRate, sps = fs / 18000.0;
    const size_t ns = (size_t)(seconds * fs);
    std::vector<std::complex<double>> x(ns);
    const int span = 8;
    double p0 = 0;
    for (size_t k = 0; k < cs.size(); k++) {
        const auto& c = cs[k];
        std::vector<std::complex<double>> bb(ns);
        if (c.sym.empty()) {
            for (size_t i = 0; i < ns; i++) bb[i] = 1;
        } else {
            for (size_t s = 0; s < c.sym.size(); s++) {
                const double ctr = s * sps;
                if (ctr - span * sps >= (double)ns) break;
                for (long i = (long)(ctr - span * sps); i <= (long)(ctr + span * sps); i++)
                    if (i >= 0 && i < (long)ns) bb[(size_t)i] += c.sym[s] * rrc((i - ctr) / sps);
            }
        }
        double p = 0;
        for (size_t i = 0; i < ns; i++) {
            const std::complex<double> v = bb[i] * c.amp * std::polar(1.0, 2 * M_PI * c.off * i / fs);
            x[i] += v;
            p += std::norm(v);
        }
        if (k == 0) p0 = p / ns;
    }
    // the first carrier's power over the noise in its 25 kHz channel
    if (snrDb) *snrDb = 10 * std::log10(p0 / (2 * noise * noise * 25000 / fs));
    std::vector<uint8_t> cu8(2 * ns);
    for (size_t i = 0; i < ns; i++) {
        cu8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (x[i].real() + noise * gauss(rng))), 0, 255);
        cu8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (x[i].imag() + noise * gauss(rng))), 0, 255);
    }
    return cu8;
}

// ms after the start of the decoder: in step with the bursts, cell shown, SYSINFO read (-1 = not within the samples)
struct CheckTimes { int lock = -1, cell = -1, info = -1; TetraDecoder::Cell c; };

static CheckTimes checkTimes(const std::vector<uint8_t>& cu8, double tuneOff) {
    AudioOut ao;
    AnalogRx rx(ao);
    TetraDecoder dec;
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(tuneOff);
    rx.setDemod(Demod::AM, 25000);
    rx.setSquelch(-200);
    rx.setIqSink([&](const std::complex<float>* p, size_t n) { dec.feed(p, n); });
    CheckTimes t;
    const size_t step = 2 * (size_t)(AnalogRx::kNarrowRate / 10);  // 100 ms
    for (size_t i = 0; i < cu8.size(); i += step) {
        rx.onSamples(cu8.data() + i, std::min(step, cu8.size() - i));
        const int ms = (int)((i + step) / 2 * 1000 / (size_t)AnalogRx::kNarrowRate);
        const auto st = dec.stats();
        const auto c = dec.cell();
        if (t.lock < 0 && (st.locked || st.bursts > 0)) t.lock = ms;
        if (t.cell < 0 && c.valid) t.cell = ms;
        if (t.info < 0 && c.valid && c.sysinfo) { t.info = ms; t.c = c; }
    }
    return t;
}

static void searchCheck() {
    printf("Prüfung eines Trägers in der Spektrumsuche (Decoder auf der gemessenen Mitte; Bursts bis %d ms, Zelle bis %d ms danach, SYSINFO bis %d ms danach):\n",
           kCheckLockMs, kCheckCellMs, kCheckInfoMs);
    const double seconds = (kCheckLockMs + kCheckCellMs + kCheckInfoMs + 400) / 1000.0, off = -50000;
    const CellCfg a{262, 1001, 17, 4711, 3, 3700, 0, 0x8E2};
    const CellCfg b{232, 5, 42, 300, 4, 1240, 1, 0x4C0};
    std::mt19937 rng(31);
    // a carrier of cell c whose samples start `first` slots (and 100 symbols) into its multiframes
    auto carrierFrom = [&](const CellCfg& c, int first, int spoilEvery = 0) {
        std::vector<std::complex<double>> sym;
        carrier(sym, c, first + (int)(seconds * 18000 / 255) + 2, rng, spoilEvery);
        sym.erase(sym.begin(), sym.begin() + (long)first * 255 + 100);
        return sym;
    };
    struct Case { const char* name; double err; double noise; bool neighbour; bool weak; };
    const Case cases[] = {
        {"stark, Mitte genau", 0, 0.01, false, false},
        {"stark, Mitte +1 kHz daneben", 1000, 0.01, false, false},
        {"18 dB, Mitte -1 kHz daneben", -1000, 0.0316, false, false},
        {"Nachbar 25 kHz daneben 6 dB stärker, Linie 9 kHz daneben", 500, 0.02, true, false},
        {"12 dB, Mitte +600 Hz", 600, 0.063, false, true},
    };
    for (const Case& k : cases) {
        int worstLock = 0, worstCell = 0, worstInfo = 0, ok = 0, runs = 0, locked = 0;
        bool idOk = true;
        double snr = 0;
        // every twelfth slot of the multiframe (72 slots), so the SYNC and BNCH positions come early and late
        for (int first = 0; first < 72; first += 12, runs++) {
            std::vector<BandCarrier> cs = {{carrierFrom(a, first), off + k.err, k.neighbour ? 0.06 : 0.12}};
            if (k.neighbour) {
                cs.push_back({carrierFrom(b, (first + 30) % 72), off + k.err + 25000, 0.12});
                cs.push_back({{}, off + k.err + 9000, 0.03});
            }
            const CheckTimes t = checkTimes(bandIq(cs, seconds, k.noise, rng, &snr), off);
            const bool in = t.lock >= 0 && t.lock <= kCheckLockMs && t.cell >= 0 && t.cell - t.lock <= kCheckCellMs && t.info >= 0 && t.info - t.cell <= kCheckInfoMs;
            ok += in;
            locked += t.lock >= 0 && t.lock <= kCheckLockMs;
            idOk &= t.info < 0 || (t.c.mcc == a.mcc && t.c.mnc == a.mnc && t.c.colour == a.cc && t.c.la == a.la);
            worstLock = std::max(worstLock, t.lock < 0 ? 99999 : t.lock);
            worstCell = std::max(worstCell, t.cell < 0 ? 99999 : t.cell - std::max(0, t.lock));
            worstInfo = std::max(worstInfo, t.info < 0 ? 99999 : t.info - std::max(0, t.cell));
        }
        CHECK((k.weak ? 2 * ok >= runs : ok >= runs - 1) && idOk,
              "%s (%.0f dB im Kanal): %d/%d in Tritt, %d/%d mit Zelle und SYSINFO in der Zeit, längstens Bursts %d ms, Zelle %d ms danach, SYSINFO %d ms danach",
              k.name, snr, locked, runs, ok, runs, worstLock, worstCell, worstInfo);
    }
    // bursts without a readable SYNC (every SYNC spoiled): in step, never a cell
    {
        int ok = 0, runs = 4, worstLock = 0;
        for (int r = 0; r < runs; r++) {
            const CheckTimes t = checkTimes(bandIq({{carrierFrom(a, 17 * r, 1), off, 0.12}}, seconds, 0.01, rng), off);
            ok += t.lock >= 0 && t.lock <= kCheckLockMs && t.cell < 0;
            worstLock = std::max(worstLock, t.lock < 0 ? 99999 : t.lock);
        }
        CHECK(ok == runs, "Bursts ohne lesbare SYNC: %d/%d in Tritt ohne Zelle, längstens Bursts %d ms", ok, runs, worstLock);
    }
    // what is no TETRA carrier: not in step within the check's first part
    {
        const double s = kCheckLockMs / 1000.0;
        const CheckTimes line = checkTimes(bandIq({{{}, off + 300, 0.12}}, s, 0.01, rng), off);
        const CheckTimes noise = checkTimes(bandIq({}, s, 0.3, rng), off);
        CHECK(line.lock < 0 && noise.lock < 0, "unmodulierte Linie, Rauschen: nicht in Tritt in %d ms (%d, %d)", kCheckLockMs, line.lock, noise.lock);
    }
}

int main() {
    // The transmitter above codes its blocks with the decoder's own encodeBlock(): a mistake there
    // would cancel on both sides. For its CRC there is a value published outside this project:
    // X^16 + X^12 + X^5 + 1 from all ones over "123456789" leaves 0x29B1 (CRC-16/IBM-3740 in the
    // CRC catalogues), sent inverted as 0xD64E (CRC-16/GENIBUS).
    {
        const char* m = "123456789";
        uint8_t bits[72];
        for (int i = 0; i < 9; i++) for (int k = 0; k < 8; k++) bits[8 * i + k] = (uint8_t)((m[i] >> (7 - k)) & 1);
        const uint16_t r = TetraDecoder::crc16(bits, 72);
        CHECK(r == 0x29B1 && (uint16_t)~r == 0xD64E, "CRC gegen den veröffentlichten Prüfwert: %04X (29B1), gesendet %04X (D64E)", r, (uint16_t)~r);
    }
    // building blocks against the standard's own definitions
    {
        B t1(60);
        std::mt19937 rng(1);
        for (auto& v : t1) v = (uint8_t)(rng() & 1);
        B enc = TetraDecoder::encodeBlock(t1, 0x12345678 & 0x3FFFFFFF);
        std::vector<float> soft(enc.size());
        for (size_t i = 0; i < enc.size(); i++) soft[i] = enc[i] ? 1.f : -1.f;
        for (int i = 0; i < 120; i += 20) soft[(size_t)i] = -soft[(size_t)i];  // 6 channel bit errors
        B out;
        bool ok = TetraDecoder::decodeBlock(soft.data(), 120, 0x12345678 & 0x3FFFFFFF, out) && out == t1;
        soft[5] = soft[6] = soft[7] = soft[8] = soft[9] = soft[10] = 0;
        for (int i = 0; i < 120; i += 4) soft[(size_t)i] = -soft[(size_t)i];  // far too many
        bool rej = !TetraDecoder::decodeBlock(soft.data(), 120, 0x12345678 & 0x3FFFFFFF, out);
        // scrambling of the BSCH: e = 0, the register starts with p(-30) = p(-31) = 1
        uint8_t p[8];
        TetraDecoder::scrambleSeq(0, p, 8);
        CHECK(ok && rej, "Kanalcodierung: 6 Bitfehler korrigiert (%s), zu viele Fehler von der CRC abgewiesen (Verwürfelung beginnt %d%d%d%d)", ok ? "ja" : "nein", p[0], p[1], p[2], p[3]);
    }

    const CellCfg a{262, 1001, 17, 4711, 3, 3700, 0, 0x8E2};   // 392,5000 MHz, encryption bit set
    const CellCfg b{232, 5, 42, 300, 4, 1240, 1, 0x4C0};       // 431,0062 MHz
    {
        std::mt19937 rng(3);
        std::vector<std::complex<double>> sym;
        TxLog log;
        carrier(sym, a, 4 * 18 * 4, rng, 0, {}, &log);  // 4 multiframes = 4 SYNC
        Result r = run(sym, 0.002, 0, 0);
        // SYSINFO only from the BNCH position after the cell is confirmed by the second SYNC
        long want = 0;
        for (int s : log.bnch) want += s > log.sync[1];
        CHECK(fieldsOk(r.cell, a) && r.cell.dlHz == 392500000 && r.st.syncs == 4 && want == 2 && r.st.sysinfos == want && r.st.crcErrors == 0,
              "sauber: MCC %d MNC %d Farbcode %d LA %d, %.4f MHz, Dienste %03X, %ld SYNC, %ld SYSINFO, %ld CRC-Fehler, Zeitschlitze %s",
              r.cell.mcc, r.cell.mnc, r.cell.colour, r.cell.la, r.cell.dlHz / 1e6, r.cell.bsService, r.st.syncs, r.st.sysinfos, r.st.crcErrors, r.st.slots);
        CHECK(r.st.slots[1] == 'T' && r.st.slots[2] == 'T' && r.st.slots[3] == 'T' && (r.st.slots[0] == 'S' || r.st.slots[0] == 'B'),
              "Zeitschlitze nach SYNC gezählt: %s (1 = Signalisierung, 2-4 = Verkehr)", r.st.slots);
    }
    {
        // Block 2 of the synchronization burst carries other signalling (SCH/HD), so do the half slots
        // of the signalling bursts. Only the one block 2 per multiframe at the BNCH position may be
        // channel-decoded; every other one is dropped before descrambling and decoding.
        std::mt19937 rng(12);
        std::vector<std::complex<double>> sym;
        TxLog log;
        carrier(sym, a, 4 * 18 * 8, rng, 0, {}, &log);  // 8 multiframes
        Result r = run(sym, 0.002, 0, 0);
        long bnch = 0, syncsAfter = 0;
        for (int s : log.bnch) bnch += s > log.sync[1];
        for (int s : log.sync) syncsAfter += s > log.sync[1];
        CHECK(fieldsOk(r.cell, a) && r.st.bnchBlocks == bnch && r.st.sysinfos == bnch && r.st.dropped >= syncsAfter && r.st.crcErrors == 0,
              "Block 2 nur an der BNCH-Stelle: %ld von %ld BNCH-Blöcken decodiert, %ld SYSINFO, %ld andere Blöcke 2 ungelesen verworfen (davon %ld aus SYNC-Bursts)",
              r.st.bnchBlocks, bnch, r.st.sysinfos, r.st.dropped, syncsAfter);
    }
    {
        std::mt19937 rng(4);
        std::vector<std::complex<double>> sym;
        carrier(sym, b, 4 * 18 * 4, rng);
        Result r = run(sym, 0.3, 900, 40);
        CHECK(fieldsOk(r.cell, b) && r.cell.dlHz == 431006250 && r.st.syncs >= 3 && std::fabs(r.st.freqErrHz - 900) < 150,
              "Rauschen, 900 Hz Ablage, Takt 40 ppm: MCC %d MNC %d, %.5f MHz, %ld SYNC, %ld SYSINFO, %ld CRC-Fehler, Ablage %.0f Hz, Güte %.2f",
              r.cell.mcc, r.cell.mnc, r.cell.dlHz / 1e6, r.st.syncs, r.st.sysinfos, r.st.crcErrors, r.st.freqErrHz, r.st.quality);
    }
    {
        // "Fokus" on one carrier: the stick delivers 240 kS/s, AnalogRx goes to 48 kHz in one step
        // (flat to +-13 kHz, the 25 kHz channel filter after it). The same carriers as above.
        std::mt19937 rng(3);
        std::vector<std::complex<double>> sym;
        carrier(sym, a, 4 * 18 * 4, rng);
        Result r = run(sym, 0.002, 0, 0, true);
        CHECK(fieldsOk(r.cell, a) && r.cell.dlHz == 392500000 && r.st.syncs == 4 && r.st.sysinfos == 2 && r.st.crcErrors == 0,
              "240 kS/s, sauber: MCC %d MNC %d, %ld SYNC, %ld SYSINFO, %ld CRC-Fehler", r.cell.mcc, r.cell.mnc, r.st.syncs, r.st.sysinfos, r.st.crcErrors);
        std::mt19937 rng2(4);
        std::vector<std::complex<double>> sym2;
        carrier(sym2, b, 4 * 18 * 4, rng2);
        Result w = run(sym2, 0.3, 900, 40), n = run(sym2, 0.3, 900, 40, true);
        CHECK(fieldsOk(n.cell, b) && n.st.syncs >= 3 && n.st.syncs >= w.st.syncs && n.st.crcErrors <= w.st.crcErrors && std::fabs(n.st.freqErrHz - 900) < 150,
              "240 kS/s, Rauschen, 900 Hz Ablage, Takt 40 ppm: %ld SYNC, %ld SYSINFO, %ld CRC-Fehler, Güte %.2f (bei 1,92 MS/s: %ld SYNC, %ld SYSINFO, %ld CRC-Fehler, Güte %.2f)",
              n.st.syncs, n.st.sysinfos, n.st.crcErrors, n.st.quality, w.st.syncs, w.st.sysinfos, w.st.crcErrors, w.st.quality);
    }
    {
        std::mt19937 rng(5);
        std::vector<std::complex<double>> sym;
        carrier(sym, a, 4 * 18 * 3, rng, 2);           // every second SYNC spoiled
        sym.insert(sym.end(), 18000 * 2, 0);            // 2 s nothing
        carrier(sym, b, 4 * 18 * 3, rng);
        Result r = run(sym, 0.004, -400, -25);
        bool both = r.seen.size() == 2 && fieldsOk(r.seen[0], a) && fieldsOk(r.seen[1], b);
        CHECK(both && fieldsOk(r.cell, b) && r.st.crcErrors >= 1,
              "Zellwechsel nach 2 s Pause: %zu Zellen nacheinander (%d/%d, dann %d/%d), verdorbene SYNC abgewiesen (%ld CRC-Fehler)",
              r.seen.size(), r.seen.empty() ? 0 : r.seen[0].mcc, r.seen.empty() ? 0 : r.seen[0].mnc, r.cell.mcc, r.cell.mnc, r.st.crcErrors);
    }
    {
        std::vector<std::complex<double>> sym(18000 * 4, 0);
        Result r = run(sym, 0.05, 0, 0);
        CHECK(!r.cell.valid && r.st.syncs == 0 && r.st.bursts < 20, "nur Rauschen, 4 s: keine Zelle, %ld Bursts", r.st.bursts);
    }
    {
        // the 16 bits after the hyperframe/cipher key flag: hyperframe number for 0, key id for 1
        std::mt19937 rng(11);
        std::vector<std::complex<double>> s0, s1;
        CellCfg k = a;
        k.cck = true;
        carrier(s0, a, 4 * 18 * 3, rng);
        carrier(s1, k, 4 * 18 * 3, rng);
        Result r0 = run(s0, 0.004, 0, 0), r1 = run(s1, 0.004, 0, 0);
        CHECK(r0.cell.sysinfo && !r0.cell.ccFlag && r0.cell.hyperframe == 0x1234 && r0.cell.cckId == 0 &&
              r1.cell.sysinfo && r1.cell.ccFlag && r1.cell.hyperframe == 0 && r1.cell.cckId == 0x1234,
              "SYSINFO: Hyperrahmen %04X (Kennzeichen 0), Schlüsselkennung %04X statt Hyperrahmen %d (Kennzeichen 1)", r0.cell.hyperframe, r1.cell.cckId, r1.cell.hyperframe);
    }
    {
        // a synchronization burst with a right CRC but another identity, once and twice with counters
        // that do not advance as the time between them says: the cell shown stays the real one
        std::mt19937 rng(6);
        std::vector<std::complex<double>> sym;
        const CellCfg x{901, 77, 5, 1, 4, 100, 0, 0};
        carrier(sym, a, 4 * 18 * 6, rng, 0, {{3, x, 0}, {4, x, 5}, {5, x, 9}});
        Result r = run(sym, 0.004, 0, 0);
        bool other = false;
        for (int m : r.mccs) other |= m == x.mcc;
        CHECK(!other && fieldsOk(r.cell, a) && r.st.syncs >= 5, "gefälschte SYNC (richtige CRC, andere Zelle, unpassende Zähler): nie angezeigt, Zelle bleibt %d/%d", r.cell.mcc, r.cell.mnc);
    }
    {
        // a cell is shown only after a second SYNC that confirms it
        std::mt19937 rng(8);
        std::vector<std::complex<double>> sym;
        carrier(sym, a, 4 * 18 + 8, rng);  // exactly one SYNC
        Result r = run(sym, 0.004, 0, 0);
        CHECK(r.st.syncs == 1 && !r.cell.valid, "eine einzelne SYNC: Zelle noch nicht angezeigt (%ld SYNC)", r.st.syncs);
    }
    {
        // the carrier goes away: lock and cell are dropped after a while
        std::mt19937 rng(9);
        std::vector<std::complex<double>> sym;
        carrier(sym, a, 4 * 18 * 3, rng);
        sym.insert(sym.end(), 18000 * 12, 0);  // 12 s nothing
        Result r = run(sym, 0.01, 0, 0);
        CHECK(r.validBlocks > 0 && !r.cell.valid && !r.st.locked, "Träger weg: nach 12 s keine Zelle, keine Synchronisation mehr");
    }
    {
        // signal quality of the carrier: the error vector magnitude of the symbols grows with the
        // noise, monotonically; burst and SYNC success and the CRC of the broadcast blocks are counted
        // at the positions the cell must send them
        const double noise[] = {0.002, 0.05, 0.1, 0.2, 0.3};
        float last = -1;
        bool rising = true;
        Result clean;
        for (double nz : noise) {
            std::mt19937 rng(13);
            std::vector<std::complex<double>> sym;
            carrier(sym, a, 4 * 18 * 6, rng);
            Result r = run(sym, nz, 300, 10);
            if (nz == noise[0]) clean = r;
            rising &= r.st.evm > last;
            last = r.st.evm;
            printf("        Rauschen %.3f: EVM %.1f %% (MER %.1f dB), Bursts %ld/%ld, SYNC %ld/%ld, BSCH %ld/%ld, BNCH %ld/%ld fehlerhaft\n", nz, r.st.evm * 100,
                   -20 * std::log10(std::max(r.st.evm, 1e-6f)), r.st.bursts, r.st.burstSlots, r.st.syncHit, r.st.syncDue, r.st.bschBad, r.st.bschBlocks, r.st.bnchBad, r.st.bnchBlocks);
        }
        CHECK(rising && clean.st.evm < 0.02f && last > 3 * clean.st.evm, "EVM steigt mit dem Rauschen: %.1f %% sauber, %.1f %% bei 0,3", clean.st.evm * 100, last * 100);
        {
            // the same clean carrier at the narrow input of "Fokus" (240 kS/s)
            std::mt19937 rng(13);
            std::vector<std::complex<double>> sym;
            carrier(sym, a, 4 * 18 * 6, rng);
            Result n = run(sym, noise[0], 300, 10, true);
            CHECK(n.st.evm < 0.02f && n.st.bursts == n.st.burstSlots && n.st.syncHit == n.st.syncDue && n.st.syncDue >= 4,
                  "240 kS/s, sauber: EVM %.1f %%, %ld von %ld Bursts, %ld von %ld SYNC", n.st.evm * 100, n.st.bursts, n.st.burstSlots, n.st.syncHit, n.st.syncDue);
        }
        CHECK(clean.st.burstSlots > 0 && clean.st.bursts == clean.st.burstSlots && clean.st.syncDue >= 4 && clean.st.syncHit == clean.st.syncDue &&
              clean.st.bschBlocks == clean.st.syncs && clean.st.bschBad == 0 && clean.st.bnchBad == 0 && clean.st.bnchBlocks == clean.st.sysinfos,
              "sauber: %ld von %ld Bursts, %ld von %ld SYNC an ihrer Stelle, keine CRC-Fehler", clean.st.bursts, clean.st.burstSlots, clean.st.syncHit, clean.st.syncDue);
    }
    {
        // every second SYNC spoiled: half of the SYNC positions hit, each spoiled BSCH a CRC error
        std::mt19937 rng(14);
        std::vector<std::complex<double>> sym;
        TxLog log;
        carrier(sym, a, 4 * 18 * 9, rng, 2, {}, &log);
        Result r = run(sym, 0.004, 0, 0);
        CHECK(r.cell.valid && r.st.syncDue >= 4 && 2 * r.st.syncHit >= r.st.syncDue - 1 && 2 * r.st.syncHit <= r.st.syncDue + 1 && r.st.bschBad >= 4 &&
              r.st.bschBad + r.st.syncs == r.st.bschBlocks && (long)log.sync.size() == r.st.bschBlocks,
              "jede zweite SYNC verdorben: %ld von %ld SYNC-Stellen getroffen, %ld von %ld BSCH mit CRC-Fehler", r.st.syncHit, r.st.syncDue, r.st.bschBad, r.st.bschBlocks);
    }
    {
        // the further SYSINFO fields and the security information of the extended services broadcast
        // (optional field 11): authentication required, class 1 not admitted, class 3; the key
        // details after these three flags are set but not read
        std::mt19937 rng(15);
        std::vector<std::complex<double>> s1, s2;
        CellCfg x = a;
        x.duplex = 0; x.reverse = 1; x.secondary = 2; x.access = 7; x.timeout = 3; x.opt = 3;
        x.optVal = (1L << 19) | (0L << 18) | (1L << 17) | (0x1FL << 12) | 0x5A5;
        CellCfg y = b;
        y.opt = 3; y.optVal = (0L << 19) | (1L << 18) | (0L << 17) | (0x11L << 12);
        carrier(s1, x, 4 * 18 * 3, rng);
        carrier(s2, y, 4 * 18 * 3, rng);
        Result r1 = run(s1, 0.004, 0, 0), r2 = run(s2, 0.004, 0, 0), r0 = run(s2, 0.004, 0, 0);
        const auto& c = r1.cell;
        CHECK(c.sysinfo && c.duplex == 0 && c.reverse && c.secondaryCch == 2 && c.accessParam == 7 && c.dlTimeout == 3 &&
              c.extServices && c.authRequired && !c.class1 && c.class3,
              "SYSINFO: Duplex %d, umgekehrt %d, Zweitkontrollkanäle %d, Zugangsparameter %d, Funkausfall %d, Sicherheit: Authentisierung %d, Klasse 1 %d, Klasse 3 %d",
              c.duplex, c.reverse, c.secondaryCch, c.accessParam, c.dlTimeout, c.authRequired, c.class1, c.class3);
        CHECK(r2.cell.extServices && !r2.cell.authRequired && r2.cell.class1 && !r2.cell.class3,
              "Klasse 2 mit Klasse 1 zugelassen: Authentisierung %d, Klasse 1 %d, Klasse 3 %d", r2.cell.authRequired, r2.cell.class1, r2.cell.class3);
        std::mt19937 rng2(16);
        std::vector<std::complex<double>> s3;
        carrier(s3, a, 4 * 18 * 3, rng2);
        Result r3 = run(s3, 0.004, 0, 0);
        CHECK(r3.cell.sysinfo && !r3.cell.extServices && !r3.cell.authRequired && !r3.cell.class3 && r0.cell.extServices,
              "ohne erweiterte Dienste: keine Sicherheitsangaben (%d)", r3.cell.extServices);
    }
    {
        // nothing but the broadcast is read: every other signalling block carries a SYSINFO of
        // another cell with a right CRC (it would show its location area and carrier if decoded),
        // the traffic timeslots carry speech-like bits. Only the BSCH blocks and the one BNCH
        // position per multiframe are channel-decoded; the location area stays the real one.
        const CellCfg decoy{a.mcc, a.mnc, a.cc, 999, 4, 100, 0, 0};
        gDecoy = &decoy;
        std::mt19937 rng(17);
        std::vector<std::complex<double>> sym;
        TxLog log;
        carrier(sym, a, 4 * 18 * 8, rng, 0, {}, &log);
        gDecoy = nullptr;
        Result r = run(sym, 0.002, 0, 0);
        long bnch = 0;
        for (int s : log.bnch) bnch += s > log.sync[1];
        const long decoded = r.st.bschBlocks + r.st.bnchBlocks;
        CHECK(fieldsOk(r.cell, a) && r.cell.la == a.la && r.cell.dlHz == 392500000 && r.st.sysinfos == bnch && r.st.bnchBlocks == bnch &&
              r.st.bschBlocks == (long)log.sync.size() && decoded == (long)log.sync.size() + bnch && r.st.dropped >= 6,
              "nur Rundsendung gelesen: %ld Blöcke decodiert (%zu BSCH, %ld BNCH), LA %d (nie 999), %ld Blöcke 2 ungelesen verworfen",
              decoded, log.sync.size(), bnch, r.cell.la, r.st.dropped);
    }
    {
        // filtered noise straight into the decoder (the 25 kHz channel as AnalogRx gives it), 3 minutes:
        // never locked, no bursts counted, no cell (the carrier search leaves such a channel early)
        TetraDecoder dec;
        std::mt19937 rng(10);
        auto nd = [](std::mt19937& g) { return (float)gauss(g); };
        std::vector<float> h(63);
        for (int i = 0; i < 63; i++) {  // windowed sinc, cut-off 12.5 kHz at 48 kHz
            double t = i - 31, w = 0.54 - 0.46 * std::cos(2 * M_PI * i / 62);
            h[(size_t)i] = (float)(w * (t == 0 ? 2 * 12500.0 / 48000 : std::sin(2 * M_PI * 12500.0 / 48000 * t) / (M_PI * t)));
        }
        std::vector<std::complex<float>> raw(48000 + 63), blk(48000);
        int lockedPolls = 0, polls = 0;
        for (int sec = 0; sec < 180; sec++) {
            std::copy(raw.end() - 63, raw.end(), raw.begin());
            for (size_t i = 63; i < raw.size(); i++) {
                const float re = nd(rng), im = nd(rng);  // in this order on every compiler
                raw[i] = std::complex<float>(re, im) * 0.1f;
            }
            for (size_t i = 0; i < blk.size(); i++) {
                std::complex<float> acc(0, 0);
                for (int k = 0; k < 63; k++) acc += raw[i + 63 - (size_t)k] * h[(size_t)k];
                blk[i] = acc;
            }
            for (int q = 0; q < 10; q++) {
                dec.feed(blk.data() + q * 4800, 4800);
                polls++;
                lockedPolls += dec.stats().locked;
            }
        }
        auto st = dec.stats();
        CHECK(st.bursts == 0 && lockedPolls == 0 && !dec.cell().valid, "gefiltertes Rauschen, 3 min: %ld Bursts, synchron in %d von %d Abfragen", st.bursts, lockedPolls, polls);
    }
    searchCheck();
    printf(fails ? "TETRA TEST FAILED (%d)\n" : "tetra: all checks passed\n", fails);
    return fails ? 1 : 0;
}
