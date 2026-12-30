// SPDX-License-Identifier: GPL-2.0-or-later
// P25 host test: own phase 1 transmitter (p25_tx.h) as u8 I/Q at 240 kS/s -> AnalogRx NFM
// 12.5 kHz -> complex channel samples -> P25Decoder.
//   - building blocks against the published tables (NID generator matrix, trellis, interleaving)
//     and against TSBKs received from a control channel and published with SDRTrunk's CRC test
//     (src/test/java/io/github/dsheirer/edac/CRCP25CCITTTest.java),
//   - a control channel: NAC, network/RFSS status, channel plan, neighbours, services, exact;
//     offset, clock error, the other polarity; noise sweep (table)
//   - what is not read: grants, registrations, affiliations, vendor and protected TSBKs are
//     dropped by opcode before parsing, voice and data carriers are only counted by DUID,
//   - what a subscriber unit sends inbound (the same opcodes carry its address there) is not
//     decoded: neither back to back with inbound status symbols nor as single transmissions,
//   - two stations on one channel: values are kept per NAC, never mixed,
//   - the spectrum search's check: sync, trunking data and the site within its times at the
//     centre the search measured, weak and strong, beside a neighbour and a line; voice carriers
//     in sync without trunking data; no sync on a line, noise or 4FSK,
//   - noise alone, the other digital signals against every decoder, random input.
// Usage: p25_test [DMR samples from dmr_test --samples] [--fuzz seconds (4200 rounds each)] [--noise seconds]
#define NETID_P25
#include "netid_signals.h"
#include "p25_tx.h"
#include "tetrapol_tx.h"
#include <chrono>
#include <cstring>

static std::mt19937 rng(21);

struct Rx {
    P25Decoder::Site site;
    P25Decoder::Stats st;
};

static Rx receive(const std::vector<uint8_t>& cu8) {
    AudioOut ao;
    AnalogRx rx(ao);
    P25Decoder dec;
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(kOff);
    rx.setDemod(Demod::NFM, 12500);
    rx.setSquelch(-200.f);
    rx.setIqSink([&](const std::complex<float>* p, size_t n) { dec.feed(p, n); });
    for (size_t i = 0; i < cu8.size(); i += 16384) rx.onSamples(cu8.data() + i, std::min<size_t>(16384, cu8.size() - i));
    return {dec.site(), dec.stats()};
}

static std::vector<uint8_t> iq(const p25tx::Dibits& d, double ferr, float noise, double clock = 0, bool invert = false) {
    auto dev = p25tx::c4fm(d, kFs, clock);
    if (invert) for (auto& v : dev) v = -v;
    return fmIq(dev, ferr, noise, rng);
}

// A control channel: TSDUs of three TSBKs, broadcasts in turn, every `excludedEvery`-th block one
// of the excluded kinds. Counts what was sent.
struct Sent { int broadcasts = 0; int excluded[p25tx::ExcludedCount] = {}; int tsdus = 0; };
static p25tx::Dibits controlChannel(const p25tx::SiteCfg& s, int tsdus, Sent& sent, int excludedEvery = 3) {
    p25tx::Carrier c;
    c.rng.seed(rng());
    auto bc = p25tx::broadcasts(s);
    size_t next = 0;
    int k = 0, ex = 0;
    for (int t = 0; t < tsdus; t++) {
        std::vector<std::vector<uint8_t>> blocks;
        for (int i = 0; i < 3; i++, k++) {
            if (excludedEvery && k % excludedEvery == excludedEvery - 1) {
                const int kind = ex++ % p25tx::ExcludedCount;
                blocks.push_back(p25tx::excluded(kind));
                sent.excluded[kind]++;
            } else {
                blocks.push_back(bc[next++ % bc.size()]);
                sent.broadcasts++;
            }
        }
        c.tsdu(s.nac, blocks);
        sent.tsdus++;
    }
    return c.d;
}

static bool siteOk(const P25Decoder::Site& g, const p25tx::SiteCfg& s) {
    if (!g.valid || g.nac != s.nac || !g.nsb || g.wacn != s.wacn || g.sysid != s.sysid || g.lra != s.lra || g.channel != s.ccChannel || g.ssc != s.ssc) return false;
    if (!g.rfssValid || g.rfss != s.rfss || g.site != s.site || g.rfssSysid != s.sysid || g.rfssChannel != s.ccChannel || !g.netActive) return false;
    if (!g.ssb || g.svcAvail != s.svcAvail || g.svcSupp != s.svcSupp || g.prio != s.prio) return false;
    for (auto& i : s.ids) {
        const auto& d = g.iden[i.iden];
        if (!d.valid || d.kind != i.kind || d.baseHz != i.base || d.spacingHz != i.spacing || d.offsetHz != i.offset) return false;
        if (i.kind == 0x3D && d.bandwidthHz != i.code * 125) return false;
        if (i.kind == 0x33 && (!d.tdma || d.slots != 2)) return false;
    }
    if (g.adjacent.size() != s.adj.size()) return false;
    for (auto& a : s.adj) {
        bool f = false;
        for (auto& x : g.adjacent) f |= x.sysid == a.sysid && x.rfss == a.rfss && x.site == a.site && x.channel == a.channel && x.flags == a.flags;
        if (!f) return false;
    }
    // control channel 0x1123: iden 1, channel 0x123 -> 851.00625 MHz + 291 x 6.25 kHz
    return g.frequencyOf(s.ccChannel) == 851006250LL + 291LL * 6250;
}

static void constants() {
    printf("Bausteine gegen die veröffentlichten Tabellen und empfangene TSBKs:\n");
    int same = 0;
    for (int i = 0; i < 65536; i++) same += (p25tx::nid(i >> 4, i & 15) >> 1) == P25Decoder::nidEncode(i >> 4, i & 15);
    int dec = 0;
    for (int i = 0; i < 65536; i += 97) {
        uint64_t w = p25tx::nid(i >> 4, i & 15);
        int duid = i & 15;
        bool valid = duid == 0 || duid == 3 || duid == 5 || duid == 7 || duid == 10 || duid == 12 || duid == 15;
        for (int e = 0; e < 8; e++) w ^= 1ULL << ((i * 7 + e * 13) % 63 + 1);
        int nac, du, errs;
        bool ok = P25Decoder::nidDecode(w, nac, du, errs);
        dec += valid ? (ok && nac == (i >> 4) && du == duid && errs == 8) : !ok;
    }
    CHECK(same == 65536 && dec == (65536 + 96) / 97, "NID: Generatorpolynom = Generatormatrix für alle 65536 Wörter; %d/%d mit 8 Bitfehlern richtig (ungültige DUIDs abgewiesen)", dec, (65536 + 96) / 97);
    // TSBKs received from a P25 control channel (SDRTrunk CRCP25CCITTTest): CRC, and every field
    static const char* kRx[] = {
        "3C0000338D011B176C70F7BC", "3C0000338D011C17E47034A0", "89900C8000000000000068C7", "09900DC000000000000016CC",
        "3D001325E032091575621B36", "BD000322D0320A2510A28794", "3300233840640A251584484B", "330033A580640915756275FC",
        "0B90000000000000172C973D", "8B90000000000000172C7309", "85904080C000000008005F47", "05904080C00000000800BB73",
        "3B0000BEE0038D172C7013A7", "BB0000BEE0038D172C70F793", "3A0000338D010D172C70B5F1", "BA0000338D010D172C7051C5",
        "96000040FFFFFFFF0001BBFF", "16000040FFFFFFFF00015FCB", "B900010D16440416800451A2", "3900010D16B004164404D956",
        "B00000042A337E0AA532F5D4", "B00000042A337E0AA4ECEC56"};
    int crc = 0, enc = 0;
    P25Decoder::Site s;
    int parsed = 0, dropped = 0;
    for (const char* h : kRx) {
        uint8_t b[12];
        for (int i = 0; i < 12; i++) sscanf(h + 2 * i, "%2hhx", &b[i]);
        crc += P25Decoder::crcOk(b);
        uint8_t c[12];
        memcpy(c, b, 12);
        p25tx::sealTsbk(c);
        enc += !memcmp(b, c, 12);
        // through the transmitter's trellis and interleaver and back through the decoder's
        uint8_t back[12];
        auto d = p25tx::tsbkDibits(b);
        const int metric = P25Decoder::tsbkDecode(d.data(), back);
        enc += metric == 0 && !memcmp(back, b, 12);
        b[3] ^= 0x10;
        crc += !P25Decoder::crcOk(b);
        b[3] ^= 0x10;
        int drop = -1;
        if (P25Decoder::parseTsbk(b, s, 0, drop) >= 0) parsed++; else dropped++;
    }
    const auto& i1 = s.iden[1];
    const auto& i2 = s.iden[2];
    CHECK(crc == 44 && enc == 44, "22 empfangene TSBKs: CRC %d/44 richtig beurteilt (auch mit Bitfehler), Testsender-CRC und Trellis/Verschachtelung hin und zurück %d/44", crc, enc);
    CHECK(parsed == 10 && dropped == 12 && s.wacn == 0xBEE00 && s.sysid == 0x38D && s.channel == 0x172C && s.ssc == 0x70 && s.rfss == 1 &&
              s.site == 0x0D && s.netActive && i1.baseHz == 762006250 && i1.spacingHz == 6250 && i1.offsetHz == 30000000 && i1.bandwidthHz == 12500 &&
              i2.kind == 0x33 && i2.tdma && i2.slots == 2 && s.iden[3].tdma && s.adjacent.size() == 2,
          "gelesen nur Rundsendungen der Zelle (%d), verworfen %d (Herstellerblöcke, Datenkanal, Zweitkanal, Synchronisation): WACN %05X System %03X "
          "RFSS %d Zelle %d, Plan 1: %.5f MHz, %d Hz, %+.0f MHz, Plan 2 TDMA %d Zeitschlitze, %zu Nachbarn",
          parsed, dropped, s.wacn, s.sysid, s.rfss, s.site, i1.baseHz / 1e6, i1.spacingHz, i1.offsetHz / 1e6, i2.slots, s.adjacent.size());
}

static void control() {
    printf("Steuerkanal über den Empfänger der App (240 kS/s, NFM 12,5 kHz):\n");
    struct Case { const char* name; double ferr, clock; float noise; bool invert; };
    const Case cases[] = {
        {"sauber", 0, 0, 0.01f, false},
        {"+1,5 kHz Ablage, Takt +100 ppm, Rauschen", 1500, 1e-4, 0.1f, false},
        {"-1 kHz, Takt -100 ppm", -1000, -1e-4, 0.05f, false},
        {"andere Polarität", 300, 0, 0.05f, true},
    };
    for (const Case& k : cases) {
        p25tx::SiteCfg cfg;
        Sent sent;
        Rx r = receive(iq(controlChannel(cfg, 60, sent), k.ferr, k.noise, k.clock, k.invert));  // ~ 4.5 s
        int ex = 0;
        for (int v : sent.excluded) ex += v;
        const long long drop = r.st.dropped[0] + r.st.dropped[1] + r.st.dropped[2];
        // up to 4 TSDUs lost while the receiver settles, then the first kOutboundFrames - 1 are only
        // counted (not yet known to be a control channel), each with 2 broadcasts and 1 excluded block
        const long long skip = r.st.notOutbound;
        CHECK(siteOk(r.site, cfg) && r.st.locked && r.st.outbound && skip == P25Decoder::kOutboundFrames - 1 && r.st.crcErrors <= 2 &&
                  drop >= ex - 6 - skip && drop <= ex - skip && r.st.parsed <= sent.broadcasts - 2 * skip && r.st.parsed >= sent.broadcasts - 12 - 2 * skip,
              "%s: NAC %03X WACN %05X System %03X RFSS %d Zelle %d, Steuerkanal %.5f MHz, %zu Nachbarn; %lld TSDU (%lld vor der Bestätigung als Steuerkanal "
              "nicht decodiert), %lld TSBK, %lld CRC-Fehler, %lld gelesen (gesendet %d Rundsendungen), %lld nach Opcode verworfen (gesendet %d), Ablage %.0f Hz, invertiert %d",
              k.name, r.site.nac, r.site.wacn, r.site.sysid, r.site.rfss, r.site.site, r.site.frequencyOf(r.site.channel) / 1e6, r.site.adjacent.size(),
              r.st.du[P25Decoder::DuTsdu], skip, r.st.tsbks, r.st.crcErrors, r.st.parsed, sent.broadcasts, drop, ex, r.st.freqErrHz, r.st.inverted);
    }
}

static void excludedKinds() {
    printf("Was nicht gelesen wird:\n");
    {
        // only excluded blocks: grants, registrations, affiliations, vendor, protected
        p25tx::Carrier c;
        int sent[p25tx::ExcludedCount] = {};  // after the first kOutboundFrames - 1 TSDUs, which are only counted
        for (int t = 0; t < 60; t++) {
            std::vector<std::vector<uint8_t>> blocks;
            for (int i = 0; i < 3; i++) {
                int k = (3 * t + i) % p25tx::ExcludedCount;
                blocks.push_back(p25tx::excluded(k));
                if (t >= P25Decoder::kOutboundFrames - 1) sent[k]++;
            }
            c.tsdu(0x293, blocks);
        }
        Rx r = receive(iq(c.d, 0, 0.02f));
        int byOpcode = 0;
        for (int k = 0; k < p25tx::Vendor; k++) byOpcode += sent[k];
        CHECK(r.st.parsed == 0 && !r.site.nsb && !r.site.rfssValid && r.site.adjacent.empty() && r.st.notOutbound == P25Decoder::kOutboundFrames - 1 &&
                  r.st.dropped[P25Decoder::DropOpcode] == byOpcode &&
                  r.st.dropped[P25Decoder::DropVendor] == sent[p25tx::Vendor] && r.st.dropped[P25Decoder::DropProtected] == sent[p25tx::Protected],
              "nur Zuteilungen, Anmeldungen, Gruppenzuordnungen, Herstellerblöcke, geschützte Blöcke (180 TSBK, die der ersten 3 TSDUs vor der Bestätigung als Steuerkanal nur gezählt): 0 gelesen, verworfen nach Opcode %lld (%d), "
              "Hersteller %lld (%d), geschützt %lld (%d); NAC %03X bleibt sichtbar",
              r.st.dropped[P25Decoder::DropOpcode], byOpcode, r.st.dropped[P25Decoder::DropVendor], sent[p25tx::Vendor],
              r.st.dropped[P25Decoder::DropProtected], sent[p25tx::Protected], r.site.nac);
    }
    {
        // a voice carrier: header, LDU1/LDU2 superframes, terminator with link control; a data unit
        p25tx::Carrier c;
        int sent[P25Decoder::DuCount] = {};
        for (int call = 0; call < 3; call++) {
            c.other(0x2A5, 0, 648); sent[P25Decoder::DuHdu]++;
            for (int i = 0; i < 10; i++) { c.other(0x2A5, i % 2 ? 10 : 5, 1568); sent[P25Decoder::DuLdu]++; }
            c.other(0x2A5, 15, 288); sent[P25Decoder::DuTdulc]++;
            c.other(0x2A5, 3, 28); sent[P25Decoder::DuTdu]++;
            c.other(0x2A5, 12, 196 * 3); sent[P25Decoder::DuPdu]++;
        }
        Rx r = receive(iq(c.d, 0, 0.02f));
        bool counts = true;
        for (int k = 0; k < P25Decoder::DuCount; k++) counts &= r.st.du[k] == sent[k];
        CHECK(counts && r.st.tsbks == 0 && r.st.parsed == 0 && r.site.nac == 0x2A5 && !r.site.valid && r.st.locked,
              "Sprach- und Datenträger: als P25 erkannt (NAC %03X), nur gezählt: HDU %lld/%d, LDU %lld/%d, TDULC %lld/%d, TDU %lld/%d, PDU %lld/%d; "
              "0 TSBK, nichts gelesen",
              r.site.nac, r.st.du[P25Decoder::DuHdu], sent[P25Decoder::DuHdu], r.st.du[P25Decoder::DuLdu], sent[P25Decoder::DuLdu],
              r.st.du[P25Decoder::DuTdulc], sent[P25Decoder::DuTdulc], r.st.du[P25Decoder::DuTdu], sent[P25Decoder::DuTdu], r.st.du[P25Decoder::DuPdu], sent[P25Decoder::DuPdu]);
    }
}

// Own generator for the sample-level cases below, so they give the same samples with every
// standard library (xorshift64* and Box-Muller)
struct Gauss {
    uint64_t s;
    explicit Gauss(uint64_t seed) : s(seed) {}
    double uniform() {
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        return (double)((s * 2685821657736338717ULL) >> 11) * (1.0 / 9007199254740992.0);
    }
    double operator()() {
        const double u = 1 - uniform(), v = uniform();
        return std::sqrt(-2 * std::log(u)) * std::cos(2 * M_PI * v);
    }
};

// dibits -> complex channel samples at 48 kS/s (amplitude 1, complex noise), appended to x
static void channelIq(const p25tx::Dibits& d, float noise, Gauss& g, std::vector<std::complex<float>>& x) {
    const auto dev = p25tx::c4fm(d, P25Decoder::kRate);
    double ph = 0;
    for (double f : dev) {
        ph += 2 * M_PI * f / P25Decoder::kRate;
        x.emplace_back((float)(std::cos(ph) + noise * g()), (float)(std::sin(ph) + noise * g()));
    }
}

static P25Decoder::Stats feedAll(P25Decoder& d, const std::vector<std::complex<float>>& x) {
    for (size_t i = 0; i < x.size(); i += 4800) d.feed(x.data() + i, std::min<size_t>(4800, x.size() - i));
    return d.stats();
}

// What a subscriber unit sends inbound: authentication blocks whose opcodes (0x38, 0x3A, 0x3B, MFID
// 0) are site broadcasts on the outbound channel, carrying the unit address 0xABCDEF
static std::vector<std::vector<uint8_t>> inboundBlocks() {
    std::vector<std::vector<uint8_t>> out;
    for (int op : {0x3B, 0x38, 0x3A}) {
        p25tx::Writer w;
        w.put(2, 6, op); w.put(16, 8, 0x12); w.put(24, 24, 0x00ABCD); w.put(56, 24, 0xABCDEF);
        out.emplace_back(w.b, w.b + 12);
    }
    return out;
}

static void uplink() {
    printf("Eingangskanal (Geräte an die Station):\n");
    auto blocks = inboundBlocks();
    auto none = [](const P25Decoder::Site& s) { return !s.valid && !s.nsb && !s.rfssValid && !s.ssb && s.adjacent.empty(); };
    {
        // a unit sending its blocks back to back, with the status symbols of an inbound transmission
        Gauss g(31);
        p25tx::Carrier c;
        c.status = 2;
        for (int rep = 0; rep < 12; rep++)
            for (auto& b : blocks) c.tsdu(0x293, {b});
        std::vector<std::complex<float>> x;
        channelIq(c.d, 0.05f, g, x);
        P25Decoder d;
        const auto st = feedAll(d, x);
        CHECK(st.du[P25Decoder::DuTsdu] == 36 && st.parsed == 0 && st.tsbks == 0 && st.notOutbound == 36 && none(d.site()),
              "36 TSDUs eines Geräts ohne Lücke (Statussymbole 10): %lld erkannt, %lld als nicht abgehend ungelesen, %lld TSBK decodiert, %lld gelesen",
              st.du[P25Decoder::DuTsdu], st.notOutbound, st.tsbks, st.parsed);
    }
    {
        // the same as single transmissions with pauses, even with the status symbols of a station
        Gauss g(32);
        std::vector<std::complex<float>> x;
        for (int rep = 0; rep < 12; rep++)
            for (auto& b : blocks) {
                p25tx::Carrier c;
                c.tsdu(0x293, {b});
                channelIq(c.d, 0.05f, g, x);
                for (int k = 0; k < 4800 + 37 * rep; k++) x.emplace_back((float)(0.05 * g()), (float)(0.05 * g()));
            }
        P25Decoder d;
        const auto st = feedAll(d, x);
        CHECK(st.du[P25Decoder::DuTsdu] == 36 && st.parsed == 0 && st.tsbks == 0 && st.notOutbound == 36 && none(d.site()),
              "36 einzelne Sendungen mit Pausen (Statussymbole 01/11): %lld erkannt, %lld als nicht abgehend ungelesen, %lld TSBK decodiert, %lld gelesen",
              st.du[P25Decoder::DuTsdu], st.notOutbound, st.tsbks, st.parsed);
    }
}

static void twoSites() {
    printf("Zwei Stationen auf einem Kanal:\n");
    // station A, then station B with another NAC and other values throughout, back to back: once B's
    // NAC is shown, no value of A may be shown with it, and at the end B is shown complete
    p25tx::SiteCfg a, b;
    b.nac = 0x2A5; b.wacn = 0xBEE08; b.sysid = 0x3A2; b.lra = 0x13; b.rfss = 5; b.site = 3; b.ccChannel = 0x4123; b.ssc = 0x71;
    b.ids = {{4, 0x3D, 852006250, 12500, -45000000, 100}, {5, 0x34, 381000000, 12500, 10000000, 5}};
    b.adj = {{0x3A2, 5, 9, 0x4200, 0x3}};
    b.svcAvail = 0x0C6C01; b.svcSupp = 0x0C7C01; b.prio = 2;
    Sent sa, sb;
    p25tx::Dibits d = controlChannel(a, 60, sa), db = controlChannel(b, 60, sb);
    d.insert(d.end(), db.begin(), db.end());
    Gauss g(41);
    std::vector<std::complex<float>> x;
    channelIq(d, 0.05f, g, x);
    P25Decoder dec;
    int mixed = 0, polls = 0;
    for (size_t i = 0; i < x.size(); i += 2400) {
        dec.feed(x.data() + i, std::min<size_t>(2400, x.size() - i));
        const auto s = dec.site();
        if (s.nac != b.nac) continue;
        polls++;
        bool m = (s.nsb && (s.wacn == a.wacn || s.sysid == a.sysid || s.channel == a.ccChannel)) ||
                 (s.rfssValid && (s.rfss == a.rfss || s.site == a.site || s.rfssChannel == a.ccChannel)) ||
                 (s.ssb && (s.svcAvail == a.svcAvail || s.prio == a.prio));
        for (auto& id : a.ids) m |= s.iden[id.iden].valid;
        for (auto& j : s.adjacent) for (auto& k : a.adj) m |= j.site == k.site && j.rfss == k.rfss;
        mixed += m;
    }
    const auto s = dec.site();
    bool full = s.valid && s.nac == b.nac && s.nsb && s.wacn == b.wacn && s.sysid == b.sysid && s.channel == b.ccChannel && s.rfssValid &&
                s.rfss == b.rfss && s.site == b.site && s.ssb && s.svcAvail == b.svcAvail && s.adjacent.size() == 1 && s.iden[4].valid && s.iden[5].valid;
    for (int k = 0; k < 16; k++) full &= s.iden[k].valid == (k == 4 || k == 5);
    CHECK(polls > 0 && mixed == 0 && full,
          "A (NAC %03X) 4,5 s, dann B (NAC %03X) 4,5 s: %d von %d Abfragen mit NAC %03X zeigen Werte von A; am Ende B vollständig: %s",
          a.nac, b.nac, mixed, polls, b.nac, full ? "ja" : "nein");
}

static void noiseTable() {
    printf("Rauschen (je I/Q-Komponente, Träger 0,5), Steuerkanal 4,5 s:\n");
    printf("   Rauschen  SNR (12,5 kHz)  Träger erkannt  Zelle vollständig  TSBK mit gültiger CRC\n");
    for (float noise : {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f}) {
        int det = 0, full = 0;
        long long good = 0, all = 0;
        const int runs = 3;
        for (int run = 0; run < runs; run++) {
            p25tx::SiteCfg cfg;
            Sent sent;
            Rx r = receive(iq(controlChannel(cfg, 60, sent), (double)(int)(rng() % 600) - 300, noise));
            det += r.st.locked;
            full += siteOk(r.site, cfg);
            good += r.st.tsbks - r.st.crcErrors;
            all += 3LL * sent.tsdus;
        }
        const double snr = 10 * log10(0.25 / (2.0 * noise * noise * 12500 / kFs));
        printf("   %.2f      %5.1f dB        %d/%d             %d/%d                %lld/%lld\n", noise, snr, det, runs, full, runs, good, all);
        if (noise <= 0.21f) CHECK(full == runs, "bei Rauschen %.2f immer vollständig", noise);
    }
}

// The spectrum search's check of one carrier (P25.kt P25Check, P25CheckTiming): the decoder is
// started on the centre the search spectrum measured, up to about 1 kHz beside the carrier,
// beside a neighbour 12.5 kHz away and a line, at any point of the control channel's cycle of
// broadcasts. Measured here, read every 100 ms like the search does: when the first frame sync
// came, when the first trunking data unit (TSDU) came and when the site was shown (its network or
// RFSS status twice alike). The search gives kCheckLockMs for a frame sync (a control channel
// sends one every 75 ms, a voice carrier every 180 ms), then kCheckTsduMs for a TSDU (a voice
// or data carrier sends none: listed as a carrier in sync), then kCheckSiteMs for the site. The
// control channel here sends each of its broadcasts once a second among grants and other blocks
// (the test transmitter's excluded kinds); the site's time allows a broadcast missed or two.
static constexpr int kCheckLockMs = 600, kCheckTsduMs = 1000, kCheckSiteMs = 3500;

struct BandSignal { std::vector<double> dev; double off; double amp; };  // dev empty: an unmodulated line

// several FM signals and noise -> u8 I/Q at kFs, as the stick delivers them
static std::vector<uint8_t> bandIq(const std::vector<BandSignal>& sigs, size_t n, float noise) {
    std::normal_distribution<float> nd(0, noise);
    std::vector<double> re(n), im(n);
    for (const auto& s : sigs) {
        double ph = 0;
        for (size_t i = 0; i < n; i++) {
            ph += 2 * M_PI * (s.off + (i < s.dev.size() ? s.dev[i] : 0)) / kFs;
            re[i] += s.amp * cos(ph);
            im[i] += s.amp * sin(ph);
        }
    }
    std::vector<uint8_t> cu8(2 * n);
    for (size_t i = 0; i < n; i++) {
        cu8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (re[i] + nd(rng))), 0, 255);
        cu8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (im[i] + nd(rng))), 0, 255);
    }
    return cu8;
}

// ms after the start of the decoder: first frame sync, first TSDU, site shown (-1 = not within the samples)
struct CheckTimes { int lock = -1, tsdu = -1, site = -1; P25Decoder::Site s; };

static CheckTimes checkTimes(const std::vector<uint8_t>& cu8) {
    AudioOut ao;
    AnalogRx rx(ao);
    P25Decoder dec;
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(kOff);
    rx.setDemod(Demod::NFM, 12500);
    rx.setSquelch(-200.f);
    rx.setIqSink([&](const std::complex<float>* p, size_t n) { dec.feed(p, n); });
    CheckTimes t;
    const size_t step = 2 * (size_t)(kFs / 10);  // 100 ms
    for (size_t i = 0; i < cu8.size(); i += step) {
        rx.onSamples(cu8.data() + i, std::min(step, cu8.size() - i));
        const int ms = (int)((i + step) / 2 * 1000 / (size_t)kFs);
        const auto st = dec.stats();
        if (t.lock < 0 && (st.locked || st.syncs > 0)) t.lock = ms;
        if (t.tsdu < 0 && st.du[P25Decoder::DuTsdu] > 0) t.tsdu = ms;
        if (t.site < 0 && dec.site().valid) { t.site = ms; t.s = dec.site(); }
    }
    return t;
}

// A busy control channel: TSDUs of three TSBKs back to back, a broadcast every fifth block (each of
// the site's eight broadcasts about once a second), grants and the other excluded kinds between them;
// the samples start `skip` TSDUs into it.
static std::vector<double> busyControl(const p25tx::SiteCfg& s, double seconds, int skip) {
    p25tx::Carrier c;
    c.rng.seed(rng());
    const auto bc = p25tx::broadcasts(s);
    const int tsdus = (int)(seconds / 0.075) + skip + 2;
    int k = 0, ex = 0;
    size_t next = 0;
    for (int t = 0; t < tsdus; t++) {
        std::vector<std::vector<uint8_t>> blocks;
        for (int i = 0; i < 3; i++, k++) blocks.push_back(k % 5 == 0 ? bc[next++ % bc.size()] : p25tx::excluded(ex++ % p25tx::ExcludedCount));
        c.tsdu(s.nac, blocks);
    }
    p25tx::Dibits d(c.d.begin() + (long)skip * 360, c.d.end());  // 360 dibits per TSDU of three blocks
    return p25tx::c4fm(d, kFs, 0, 0, 0);
}

// a voice carrier: header and LDU1/LDU2 for the whole time
static std::vector<double> voiceCarrier(double seconds) {
    p25tx::Carrier c;
    c.rng.seed(rng());
    c.other(0x2A5, 0, 648);
    for (int i = 0; i < (int)(seconds / 0.18) + 2; i++) c.other(0x2A5, i % 2 ? 10 : 5, 1568);
    return p25tx::c4fm(c.d, kFs, 0, 0, 0);
}

static void searchCheck() {
    printf("Prüfung eines Trägers in der Spektrumsuche (Decoder auf der gemessenen Mitte; Sync bis %d ms, TSDU bis %d ms danach, Station bis %d ms danach):\n",
           kCheckLockMs, kCheckTsduMs, kCheckSiteMs);
    const double seconds = (kCheckLockMs + kCheckTsduMs + kCheckSiteMs + 400) / 1000.0;
    const size_t n = (size_t)(kFs * seconds);
    struct Case { const char* name; double err; float noise; bool neighbour; bool weak; };
    const Case cases[] = {
        {"stark, Mitte genau", 0, 0.05f, false, false},
        {"stark, Mitte +1 kHz daneben", 1000, 0.05f, false, false},
        {"18 dB, Mitte -1 kHz daneben", -1000, 0.2f, false, false},
        {"Nachbar 12,5 kHz daneben 6 dB stärker, Linie 9 kHz daneben", 500, 0.06f, true, false},
        {"12 dB, Mitte +600 Hz", 600, 0.4f, false, true},
    };
    p25tx::SiteCfg cfg;
    for (const Case& k : cases) {
        int worstLock = 0, worstTsdu = 0, worstSite = 0, ok = 0, runs = 0, synced = 0;
        bool idOk = true;
        for (int skip = 0; skip < 27; skip += 5, runs++) {
            // the band's sum stays below full scale: with the neighbour the control channel is lower
            std::vector<BandSignal> sigs = {{busyControl(cfg, seconds, skip), kOff + k.err, k.neighbour ? 0.25 : 0.5}};
            if (k.neighbour) {
                sigs.push_back({voiceCarrier(seconds), kOff + k.err + 12500, 0.5});
                sigs.push_back({{}, kOff + k.err + 9000, 0.12});
            }
            const CheckTimes t = checkTimes(bandIq(sigs, n, k.noise));
            ok += t.lock >= 0 && t.lock <= kCheckLockMs && t.tsdu >= 0 && t.tsdu - t.lock <= kCheckTsduMs && t.site >= 0 && t.site - t.tsdu <= kCheckSiteMs;
            synced += t.lock >= 0 && t.lock <= kCheckLockMs;
            idOk &= t.site < 0 || (t.s.nac == cfg.nac && (!t.s.nsb || (t.s.wacn == cfg.wacn && t.s.sysid == cfg.sysid)) && (!t.s.rfssValid || t.s.site == cfg.site));
            worstLock = std::max(worstLock, t.lock < 0 ? 99999 : t.lock);
            worstTsdu = std::max(worstTsdu, t.tsdu < 0 ? 99999 : t.tsdu - std::max(0, t.lock));
            worstSite = std::max(worstSite, t.site < 0 ? 99999 : t.site - std::max(0, t.tsdu));
        }
        CHECK((k.weak ? synced == runs && 2 * ok >= runs : ok == runs) && idOk,
              "Steuerkanal %s: %d/%d in Sync, %d/%d mit Station in der Zeit, längstens Sync %d ms, TSDU %d ms danach, Station %d ms danach",
              k.name, synced, runs, ok, runs, worstLock, worstTsdu, worstSite);
    }
    // a voice carrier: in sync, never a TSDU; also weak and off-centre
    for (const Case& k : {Case{"stark", 0, 0.05f, false, false}, Case{"schwach (12 dB), Mitte +800 Hz", 800, 0.4f, false, false}}) {
        int worstLock = 0, ok = 0, runs = 3;
        for (int r = 0; r < runs; r++) {
            const CheckTimes t = checkTimes(bandIq({{voiceCarrier(seconds), kOff + k.err, 0.5}}, (size_t)(kFs * (kCheckLockMs + kCheckTsduMs + 400) / 1000), k.noise));
            ok += t.lock >= 0 && t.lock <= kCheckLockMs && t.tsdu < 0 && t.site < 0;
            worstLock = std::max(worstLock, t.lock < 0 ? 99999 : t.lock);
        }
        CHECK(ok == runs, "Sprachträger %s: %d/%d in Sync ohne TSDU, längstens Sync %d ms", k.name, ok, runs, worstLock);
    }
    // what is no P25 carrier: no sync within the check's first part (DMR's 4FSK has the same symbol rate)
    {
        const size_t m = (size_t)(kFs * kCheckLockMs / 1000);
        const CheckTimes line = checkTimes(bandIq({{{}, kOff + 300, 0.5}}, m, 0.05f));
        const CheckTimes noise = checkTimes(bandIq({}, m, 0.3f));
        std::vector<double> fsk(m);  // 4FSK 4800 Bd like DMR, ±648/±1944 Hz
        double d = 648;
        for (size_t i = 0; i < m; i++) {
            if (i % 50 == 0) d = (rng() % 2 ? 1 : -1) * (rng() % 2 ? 648.0 : 1944.0);
            fsk[i] = d;
        }
        const CheckTimes other = checkTimes(bandIq({{fsk, kOff, 0.5}}, m, 0.05f));
        CHECK(line.lock < 0 && noise.lock < 0 && other.lock < 0, "unmodulierte Linie, Rauschen, 4FSK: kein Sync in %d ms (%d, %d, %d)",
              kCheckLockMs, line.lock, noise.lock, other.lock);
    }
}

static void noiseAlone(double seconds) {
    std::normal_distribution<float> nd(0, 0.3f);
    std::vector<uint8_t> cu8((size_t)(2 * kFs * seconds));
    for (auto& v : cu8) v = (uint8_t)std::clamp((int)lrint(127.4 + 100 * nd(rng)), 0, 255);
    Rx r = receive(cu8);
    CHECK(r.st.syncs == 0 && !r.st.locked && r.site.nac < 0 && r.st.tsbks == 0, "nur Rauschen, %.0f s: %lld Syncs", seconds, r.st.syncs);
}

static void matrix(const std::vector<std::string>& dmrFiles) {
    printf("Andere Signale gegen alle Decoder (240 kS/s):\n");
    struct Sig { std::string name; std::vector<uint8_t> iq; };
    std::vector<Sig> sigs;
    {
        p25tx::SiteCfg cfg;
        Sent sent;
        sigs.push_back({"P25", iq(controlChannel(cfg, 60, sent), 0, 0.03f)});
    }
    {
        tptx::ControlChannel cc;
        cc.frames(400, 0);
        sigs.push_back({"Tetrapol", fmIq(tptx::gmsk(cc.bits, kFs), 0, 0.03f, rng)});
    }
    sigs.push_back({"TETRA", netid::tetraIq(6, 0.02f, rng)});
    sigs.push_back({"D-STAR", fmIq(netid::dstarDev(rng), 0, 0.02f, rng)});
    sigs.push_back({"System Fusion", fmIq(netid::ysfDev(rng), 0, 0.02f, rng)});
    sigs.push_back({"M17", fmIq(netid::m17Dev(rng), 0, 0.02f, rng)});
    sigs.push_back({"dPMR", fmIq(dpmrDeviation(40, rng), 0, 0.02f, rng)});
    for (auto& f : dmrFiles) {
        auto d = netid::dmrDev(f);
        if (!d.empty()) sigs.push_back({"DMR (" + f.substr(f.find_last_of('/') + 1) + ")", fmIq(d, 0, 0.02f, rng)});
    }
    for (auto& s : sigs) {
        netid::Heard h = netid::listen(s.iq);
        if (s.name == "P25") {
            CHECK(h.p25Site && h.dmrEv + h.dpmrEv + h.dstarEv + h.ysfEv + h.m17Ev == 0 && !h.tetraCell && h.tetrapolSyncs == 0,
                  "P25 (%.1f s): P25-Zelle; Tetrapol %lld Syncs, DMR %zu, dPMR %zu, D-STAR %zu, YSF %zu, M17 %zu Ereignisse, TETRA %s (Syncs DMR %ld dPMR %ld D-STAR %ld YSF %ld M17 %ld)",
                  s.iq.size() / 2 / kFs, h.tetrapolSyncs, h.dmrEv, h.dpmrEv, h.dstarEv, h.ysfEv, h.m17Ev, h.tetraCell ? "Zelle!" : "keine Zelle",
                  h.dmrSyncs, h.dpmrSyncs, h.dstarSyncs, h.ysfSyncs, h.m17Syncs);
        } else {
            CHECK(h.p25Syncs == 0 && !h.p25Locked && !h.p25Site, "%s (%.1f s): P25 %lld Syncs (Tetrapol %lld Syncs, TETRA %s)", s.name.c_str(),
                  s.iq.size() / 2 / kFs, h.p25Syncs, h.tetrapolSyncs, h.tetraCell ? "Zelle" : "keine Zelle");
        }
    }
}

// A fixed number of rounds (4200 for each second asked for, what the sanitizer build did on the CI
// runner): the same inputs on every machine, not as many as its speed allows.
static long long fuzz(double seconds) {
    const long long rounds = (long long)(seconds * 4200);
    long long n = 0;
    p25tx::SiteCfg cfg;
    auto bc = p25tx::broadcasts(cfg);
    while (n < rounds) {
        // NID words: random and flipped codewords
        uint64_t w = n & 1 ? p25tx::nid((int)(rng() & 0xFFF), (int)(rng() & 15)) ^ (1ULL << (rng() % 64)) ^ (1ULL << (rng() % 64)) : ((uint64_t)rng() << 32 | rng());
        int nac, du, e;
        P25Decoder::nidDecode(w, nac, du, e);
        // TSBK dibits: random, or a real block with flipped dibits; then every opcode through the parser
        uint8_t d[98], b[12];
        if (n & 2) {
            auto x = bc[(size_t)(rng() % bc.size())];
            p25tx::sealTsbk(x.data());
            auto dd = p25tx::tsbkDibits(x.data());
            for (int i = 0; i < 98; i++) d[i] = (uint8_t)(rng() % 12 == 0 ? rng() & 3 : dd[(size_t)i]);
        } else {
            for (auto& v : d) v = (uint8_t)rng();  // also values above 3
        }
        P25Decoder::tsbkDecode(d, b);
        P25Decoder::crcOk(b);
        b[0] = (uint8_t)(0x30 | (rng() & 0x0F));  // opcodes 0x30-0x3F: the parsed ones and their neighbours
        b[1] = rng() % 4 ? 0 : (uint8_t)rng();
        P25Decoder::Site s;
        int drop;
        for (int k = 0; k < 40; k++) { b[2 + k % 8] = (uint8_t)rng(); P25Decoder::parseTsbk(b, s, k, drop); }
        n++;
    }
    P25Decoder dec;
    std::uniform_real_distribution<float> u(-3.f, 3.f);
    std::vector<std::complex<float>> x(48000);
    for (int round = 0; round < 6; round++) {
        for (auto& v : x) v = std::complex<float>(u(rng) * (round == 3 ? 1e30f : 1.f), u(rng));
        if (round == 4) for (auto& v : x) v = std::complex<float>(NAN, 0);
        if (round == 5) std::fill(x.begin(), x.end(), std::complex<float>(0, 0));
        dec.feed(x.data(), x.size());
    }
    return n;
}

int main(int argc, char** argv) {
    std::vector<std::string> dmrFiles;
    double fuzzSeconds = 3, noiseSeconds = 30;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--fuzz" && i + 1 < argc) fuzzSeconds = atof(argv[++i]);
        else if (a == "--noise" && i + 1 < argc) noiseSeconds = atof(argv[++i]);
        else dmrFiles.push_back(a);
    }
    constants();
    control();
    excludedKinds();
    uplink();
    twoSites();
    noiseTable();
    searchCheck();
    noiseAlone(noiseSeconds);
    matrix(dmrFiles);
    long long n = fuzz(fuzzSeconds);
    printf("   OK   Zufalls- und Bitfehler-Eingaben: %lld NID-Wörter und TSBKs ohne Absturz\n", n);
    printf(fails ? "P25 TEST FAILED (%d)\n" : "p25: all checks passed\n", fails);
    return fails ? 1 : 0;
}
