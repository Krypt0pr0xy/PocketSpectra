// SPDX-License-Identifier: GPL-2.0-or-later
// Tetrapol host test: own base station (tetrapol_tx.h, written from PAS 0001-2/-3-3/-3-2) as u8
// I/Q at 240 kS/s -> AnalogRx NFM 12.5 kHz -> complex channel samples -> TetrapolDecoder.
//   - building blocks against the specification's examples and against frames published with
//     tetrapol-kit (lib/test_data_block.c: coded frames and their decoded bits; misc/fcs_data.py:
//     D_SYSTEM_INFO frames received from a network, with their FCS),
//   - every D_SYSTEM_INFO field, both multiplex halves, BSC-disconnected mode, SCR 0/67/127,
//     carrier offset, clock error, the other polarity, a start in the middle of a superframe,
//   - what is not read: paging, random access answers, signalling frames (among them broadcasts
//     that start like the BCH) and voice frames are counted as dropped before channel decoding,
//     and only the BCH frames go through the decoder,
//   - broadcasts with the BCH's header and another message code (also those that differ only in
//     its highest bits) never reach the channel decoder,
//   - carrier loss: the cell leaves the display 10 s after its last D_SYSTEM_INFO, also when the
//     decoder has lost the frames,
//   - the spectrum search's check: lock, broadcast and confirmed cell within its times at the
//     centre the search measured, weak and strong, beside a neighbour and a line; traffic channels
//     in sync without a broadcast; no sync on a line, noise or 4FSK,
//   - noise sweep (table), noise alone, the other digital signals of the test tree against every
//     decoder (netid_signals.h), random and bit-flipped input.
// Usage: tetrapol_test [DMR samples from dmr_test --samples] [--fuzz seconds (36000 rounds each)] [--noise seconds]
#include "netid_signals.h"
#include "tetrapol_tx.h"
#ifdef NETID_P25
#include "p25_tx.h"
#endif
#include <chrono>
#include <cstring>

using netid::Heard;
static std::mt19937 rng(11);

struct Rx {
    TetrapolDecoder::Cell cell;
    TetrapolDecoder::Stats st;
    long long cellFirstSample = -1;  // input sample at which the cell was first shown
};

static Rx receive(const std::vector<uint8_t>& cu8) {
    AudioOut ao;
    AnalogRx rx(ao);
    TetrapolDecoder dec;
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(kOff);
    rx.setDemod(Demod::NFM, 12500);
    rx.setSquelch(-200.f);
    rx.setIqSink([&](const std::complex<float>* p, size_t n) { dec.feed(p, n); });
    Rx r;
    for (size_t i = 0; i < cu8.size(); i += 16384) {
        rx.onSamples(cu8.data() + i, std::min<size_t>(16384, cu8.size() - i));
        if (r.cellFirstSample < 0 && dec.cell().valid) r.cellFirstSample = (long long)(i / 2);
    }
    r.cell = dec.cell();
    r.st = dec.stats();
    return r;
}

static bool fieldsOk(const TetrapolDecoder::Cell& c, const tptx::SysInfo& s, int scr) {
    if (!c.valid || c.scr != scr || c.bnId != s.bn || c.cellFormat != s.format || c.rswId != s.rsw || c.bsId != s.bs) return false;
    if (c.txMax != s.txMax || c.linkTimeout != s.timeout || c.pwrTxAdjust != s.pwrAdj || c.rxlevAccess != s.rxlev) return false;
    if (s.bsc) return c.mode == 4 && c.band == s.band && c.channelId == s.channel && c.countryCode == -1;
    return c.mode == 0 && c.countryCode == s.country && c.network == s.network && c.version == s.version && c.laMode == s.laMode &&
           c.locId == s.locId && c.cellBn == s.cellBn && c.systemTime == s.time && c.minRegClass == s.regClass &&
           c.minServiceClass == s.servClass && c.muxType == s.mux && c.simulcast == (s.sim != 0) && c.doubleCoverage == (s.dc != 0) &&
           c.ncsKo == (s.ncs != 0) && c.homeOnly == (s.roam != 0) && c.experimental == (s.exp != 0) &&
           c.superframeCpt >= s.cpt && c.superframeCpt < s.cpt + 40;
}

static std::vector<uint8_t> iq(const tptx::Bits& bits, double ferr, float noise, bool uplink = false, double clock = 0) {
    return fmIq(tptx::gmsk(bits, kFs, uplink, clock), ferr, noise, rng);
}

static void constants() {
    printf("Bausteine gegen die Spezifikation und gegen veröffentlichte Rahmen:\n");
    bool perm = true;
    {
        bool seen[152] = {};
        for (int j = 0; j < 152; j++) { if (seen[TetrapolDecoder::kInterleave[j]]) perm = false; seen[TetrapolDecoder::kInterleave[j]] = true; }
    }
    const uint8_t* K = TetrapolDecoder::kInterleave;
    CHECK(perm && K[0] == 1 && K[1] == 77 && K[2] == 38 && K[150] == 72 && K[151] == 149,
          "Verschachtelung UHF: Permutation, K(0)=1 K(1)=77 K(2)=38 K(150)=72 K(151)=149 wie im Beispiel von PAS 0001-2 6.2.4.1");
    int npc = 0;
    for (int k = 0; k < 152; k++) npc += TetrapolDecoder::preCod(k);
    bool pcSame = npc == 47;
    for (int k : tptx::kPreCod) pcSame &= TetrapolDecoder::preCod(k);
    int ones = 0;
    for (int k = 0; k < 127; k++) ones += TetrapolDecoder::scrambleBit(1, k);
    bool period = true;
    for (int k = 0; k < 300; k++) period &= TetrapolDecoder::scrambleBit(5, k) == TetrapolDecoder::scrambleBit(5, k + 127);
    CHECK(pcSame && ones == 64 && period && TetrapolDecoder::scrambleBit(0, 3) == 0,
          "PRE_COD 47 Stellen wie in der Liste, Verwürfelung: Periode 127, 64 Einsen (m-Folge), SCR 0 = keine");
    // tetrapol-kit lib/test_data_block.c: coded bits c(0..151) after deinterleaving and their bits
    // d(0..73); the first is a BCH block 0 (7F FF 03 00 11 90 ...), the second a stuffing frame
    static const char* kC[3] = {
        "11010100011010101010010001101010101010101001110000000000000000000000001110110011101100000000001110111101100111000000000000000000110101110000110110100111",
        "11101100000000110110011100000000000000110101110000000000110101111101100111000011101111101100111011111000011001001000100001011100110101110011100010001011",
        "10100111111000010111111011111000011010011100000011010011101111011010011111101100110101001000011001001011110110010001101001000110101001110011100001100111"};
    static const char* kD[3] = {
        "11011111110111111111100000000000000100010000000100111000000000001100001111",
        "10000001110000000001100000001100111000010010001001011101010110001100010101",
        "11001011001001011110000011010011110010001101011101001110111101111100010111"};
    int vecOk = 0;
    for (int v = 0; v < 3; v++) {
        float c[152];
        for (int j = 0; j < 152; j++) c[j] = kC[v][j] == '1' ? 1.f : -1.f;
        uint8_t d[74];
        bool ok = TetrapolDecoder::decodeFrame(c, d);
        for (int j = 0; j < 74; j++) ok &= d[j] == (kD[v][j] - '0');
        // the same with 4 coded bits wrong
        for (int j : {5, 40, 77, 130}) c[j] = -c[j];
        uint8_t d2[74];
        ok &= TetrapolDecoder::decodeFrame(c, d2) && !memcmp(d, d2, 74);
        vecOk += ok;
    }
    // the test transmitter's coder against the same vectors (its own code, its own CRC)
    int txOk = 0;
    for (int v = 0; v < 3; v++) {
        tptx::Bits b;
        for (int j = 1; j <= 68; j++) b.push_back((uint8_t)(kD[v][j] - '0'));
        tptx::Bits f = tptx::dataFrame(b, 0);
        // undo format/precoding/interleaving with SCR 0 the decoder's way: M from f
        float m[160];
        for (int k = 0; k < 160; k++) m[k] = (f[(size_t)k] ^ (k ? f[(size_t)k - 1] : 0)) ? 1.f : -1.f;
        float c[152];
        TetrapolDecoder::receivedToCoded(m, 0, c);
        int diff = 0;
        for (int j = 0; j < 152; j++) diff += (c[j] > 0) != (kC[v][j] == '1');
        if (diff) printf("        Vektor %d: %d Bits verschieden\n", v, diff);
        txOk += diff == 0;
    }
    CHECK(vecOk == 3 && txOk == 3, "tetrapol-kit-Vektoren: %d/3 Rahmen decodiert (auch mit 4 Bitfehlern), CRC stimmt; Testsender codiert %d/3 bitgleich", vecOk, txOk);
    // tetrapol-kit misc/fcs_data.py: received D_SYSTEM_INFO frames (octets as printed there) of
    // BCH blocks 0 and 1 of one superframe and block 0 of the next
    int fcs = 0, parsed = 0;
    static const uint8_t kOct[3][24] = {
        {0x7F, 0xFF, 0x03, 0x00, 0x11, 0x90, 0x03, 0x60, 0x02, 0x16, 0x00, 0x0A, 0x00, 0x01, 0x01, 0x47, 0x00, 0x83, 0xF5, 0x00, 0x04, 0xDF, 0xA8, 0x26},
        {0x7F, 0xFF, 0x03, 0x00, 0x11, 0x90, 0x13, 0x60, 0x02, 0x16, 0x00, 0x0A, 0x00, 0x01, 0x01, 0x47, 0x00, 0x83, 0xF5, 0x00, 0x04, 0xDF, 0x20, 0x87},
        {0x7F, 0xFF, 0x03, 0x00, 0x11, 0x90, 0x03, 0x60, 0x02, 0x16, 0x00, 0x0A, 0x00, 0x01, 0x01, 0x47, 0x00, 0x83, 0xF5, 0x00, 0x04, 0xE0, 0xDC, 0xEF}};
    for (int v = 0; v < 3; v++) {
        uint8_t bits[192];
        for (int i = 0; i < 24; i++) for (int b = 0; b < 8; b++) bits[8 * i + b] = (kOct[v][i] >> b) & 1;  // least significant bit first
        fcs += TetrapolDecoder::fcsOk(bits, 192);
        bits[100] ^= 1;
        fcs += !TetrapolDecoder::fcsOk(bits, 192);
        TetrapolDecoder::Cell c;
        if (TetrapolDecoder::parseSysinfo(kOct[v], c) && c.mode == 0 && c.countryCode == 2 && c.network == 1 && c.version == 6 &&
            c.bnId == 10 && c.cellBn == 0x101 && c.pwrTxAdjust == 8 && c.rxlevAccess == 3 && c.systemTime == 0xF5 &&
            c.superframeCpt == (v < 2 ? 0x4DF : 0x4E0) && c.homeOnly && c.experimental)
            parsed++;
    }
    CHECK(fcs == 6 && parsed == 3, "Empfangene D_SYSTEM_INFO-Rahmen (tetrapol-kit): FCS %d/6 richtig beurteilt, %d/3 gelesen (Land 2, BN 10, Superrahmen 1247/1248)", fcs, parsed);
    // the decoder's header check refuses the other broadcasts
    uint8_t o[24];
    memcpy(o, kOct[0], 24);
    o[5] = 0x92;
    TetrapolDecoder::Cell c;
    bool refused = !TetrapolDecoder::parseSysinfo(o, c);
    o[5] = 0x90; o[0] = 0x70; o[1] = 0x00;
    refused &= !TetrapolDecoder::parseSysinfo(o, c);
    CHECK(refused, "D_GROUP_LIST und Rahmen an \"kein ST\" werden nicht als D_SYSTEM_INFO gelesen");
}

static void channel() {
    printf("Kontrollkanal über den Empfänger der App (240 kS/s, NFM 12,5 kHz):\n");
    struct Case { const char* name; int scr; double ferr, clock; float noise; bool uplink; int first; bool bsc; };
    const Case cases[] = {
        {"sauber, SCR 67", 67, 0, 0, 0.01f, false, 0, false},
        {"SCR 0, Start bei Rahmen 120", 0, 0, 0, 0.01f, false, 120, false},
        {"SCR 127, +1,5 kHz Ablage, Takt +100 ppm", 127, 1500, 1e-4, 0.05f, false, 37, false},
        {"-1 kHz, Takt -100 ppm, Rauschen", 21, -1000, -1e-4, 0.15f, false, 180, false},
        {"andere Polarität (nicht invertiert)", 67, 300, 0, 0.05f, true, 0, false},
        {"BSC-getrennter Betrieb (Notbetrieb)", 99, 0, 0, 0.05f, false, 0, true},
    };
    for (const Case& k : cases) {
        tptx::ControlChannel cc;
        cc.scr = k.scr;
        cc.si.bsc = k.bsc;
        cc.si.ncs = 1; cc.si.sim = 1; cc.si.mux = 0;
        cc.frames(600, k.first);  // 12 s
        Rx r = receive(iq(cc.bits, k.ferr, k.noise, k.uplink, k.clock));
        int bch = 0;
        for (auto kd : cc.kinds) bch += kd == tptx::BCH;
        long long drop = r.st.dropped[TetrapolDecoder::DropPch] + r.st.dropped[TetrapolDecoder::DropRch] + r.st.dropped[TetrapolDecoder::DropSdch];
        CHECK(fieldsOk(r.cell, cc.si, k.scr) && r.st.sysinfos >= bch / 4 - 3 && r.st.decodedFrames <= bch && r.st.dropped[TetrapolDecoder::DropNotSysinfo] == 0,
              "%s: Land %d Netz %d/%d LA %d/%d BN %d Zelle %d/%d (Format %d) BN-Feld %03X, SCR %d; %lld D_SYSTEM_INFO von %d, %lld CRC-Fehler, "
              "%lld Rahmen decodiert (BCH gesendet %d), %lld vor der Decodierung verworfen, Ablage %.0f Hz",
              k.name, r.cell.countryCode, r.cell.network, r.cell.version, r.cell.laMode, r.cell.locId, r.cell.bnId, r.cell.rswId, r.cell.bsId,
              r.cell.cellFormat, r.cell.cellBn < 0 ? 0 : r.cell.cellBn, r.cell.scr, r.st.sysinfos, bch / 4, r.st.crcErrors, r.st.decodedFrames, bch,
              drop + r.st.dropped[TetrapolDecoder::DropSearch], r.st.freqErrHz);
    }
}

static void excluded() {
    printf("Was nicht gelesen wird:\n");
    {
        tptx::ControlChannel cc;
        cc.frames(1000, 50);  // 20 s from frame 50
        Rx r = receive(iq(cc.bits, 0, 0.02f));
        // frames by kind after the first BCH block (frames 100-103) gave the position
        long long pch = 0, rch = 0, sdch = 0, bch = 0;
        for (size_t i = 0; i < cc.kinds.size(); i++) {
            if (50 + i < 104) continue;
            switch (cc.kinds[i]) { case tptx::PCH: pch++; break; case tptx::RCH: rch++; break; case tptx::SDCH: sdch++; break; default: bch++; }
        }
        const auto& d = r.st.dropped;
        CHECK(r.cell.valid && d[TetrapolDecoder::DropPch] == pch && d[TetrapolDecoder::DropRch] == rch && d[TetrapolDecoder::DropSdch] >= sdch && d[TetrapolDecoder::DropSdch] <= sdch + 8 &&
                  r.st.decodedFrames == bch + 4 && d[TetrapolDecoder::DropNotSysinfo] == 0,
              "Paging %lld (gesendet %lld), RACH-Antworten %lld (%lld), Signalisierung %lld (%lld, darunter D_GROUP_LIST an alle) "
              "vor der Kanaldecodierung verworfen (Signalisierung bis 8 mehr: Rahmen nach dem Ende, bis die Synchronisation verloren ist); decodiert nur %lld BCH-Rahmen (gesendet %lld nach dem ersten Block + dieser), "
              "%lld nicht-D_SYSTEM_INFO",
              d[TetrapolDecoder::DropPch], pch, d[TetrapolDecoder::DropRch], rch, d[TetrapolDecoder::DropSdch], sdch, r.st.decodedFrames, bch,
              d[TetrapolDecoder::DropNotSysinfo]);
    }
    {
        // the search compares coded bits only: D_GROUP_LIST blocks (header equal up to one bit of
        // the code) are not taken for a BCH, even before the position is known
        tptx::ControlChannel cc;
        std::vector<uint8_t> o = {0x7F, 0xFF, 0x03, 0x00, 17, 0x92};
        for (int k = 0; k < 16; k++) o.push_back((uint8_t)rng());
        auto blk = tptx::blocks(o);
        tptx::Bits bits;
        for (int rep = 0; rep < 100; rep++)
            for (auto& b : blk) { auto f = tptx::dataFrame(b, 67); bits.insert(bits.end(), f.begin(), f.end()); }
        Rx r = receive(iq(bits, 0, 0.01f));
        CHECK(r.st.locked && r.st.decodedFrames == 0 && r.st.dropped[TetrapolDecoder::DropSearch] > 350 && !r.cell.valid,
              "nur D_GROUP_LIST-Rundsendungen (8 s): Träger erkannt, %lld Rahmen verworfen, %lld decodiert",
              r.st.dropped[TetrapolDecoder::DropSearch], r.st.decodedFrames);
    }
    {
        std::mt19937 vr(4);
        Rx r = receive(iq(tptx::voiceChannel(500, 33, vr), 0, 0.02f));
        CHECK(r.st.locked && r.st.syncs > 400 && r.st.decodedFrames == 0 && !r.cell.valid,
              "Verkehrskanal mit Sprache (10 s): als Tetrapol-Träger erkannt (%lld Rahmen mit Sync), %lld Rahmen decodiert, keine Zelle",
              r.st.syncs, r.st.decodedFrames);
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

// deviation at 48 kS/s -> complex channel samples of amplitude 1 with complex noise
static std::vector<std::complex<float>> channelIq(const std::vector<double>& dev, float noise, Gauss& g) {
    std::vector<std::complex<float>> x(dev.size());
    double ph = 0;
    for (size_t i = 0; i < dev.size(); i++) {
        ph += 2 * M_PI * dev[i] / TetrapolDecoder::kRate;
        x[i] = std::complex<float>((float)(std::cos(ph) + noise * g()), (float)(std::sin(ph) + noise * g()));
    }
    return x;
}

static void feedAll(TetrapolDecoder& d, const std::vector<std::complex<float>>& x) {
    for (size_t i = 0; i < x.size(); i += 4800) d.feed(x.data() + i, std::min<size_t>(4800, x.size() - i));
}

static void carrierLoss() {
    printf("Träger weg:\n");
    // 12 s control channel, then noise and silence: the decoder loses the frames, the cell must
    // still leave the display 10 s after its last good D_SYSTEM_INFO
    Gauss g(77);
    tptx::ControlChannel cc;
    cc.frames(600, 0);
    TetrapolDecoder d;
    feedAll(d, channelIq(tptx::gmsk(cc.bits, TetrapolDecoder::kRate), 0.05f, g));
    const bool shown = d.cell().valid;
    std::vector<std::complex<float>> noise((size_t)(5 * TetrapolDecoder::kRate));
    for (auto& v : noise) v = std::complex<float>((float)(0.5 * g()), (float)(0.5 * g()));
    feedAll(d, noise);  // 5 s
    const bool after5 = d.cell().valid, unlocked = !d.stats().locked;
    feedAll(d, std::vector<std::complex<float>>((size_t)(10 * TetrapolDecoder::kRate), std::complex<float>(0, 0)));
    CHECK(shown && after5 && unlocked && !d.cell().valid,
          "Kontrollkanal 12 s, dann 5 s Rauschen: Zelle noch angezeigt (%s, Decoder %s); dann 10 s Stille: %s",
          after5 ? "ja" : "nein", unlocked ? "nicht eingerastet" : "eingerastet", d.cell().valid ? "noch angezeigt" : "nicht mehr angezeigt");
}

static void otherCodes() {
    // Broadcasts to all terminals with the BCH's header but another message code (D_RETURN 0x10,
    // 0x50, 0xD0 differ only in the code's two highest bits, D_GROUP_LIST 0x92, D_NEIGHBOURING_CELL
    // 0x94, 0x98), lengths 17 and 9: before the superframe position is known the search compares
    // the coded header, and none of them may reach the channel decoder
    Gauss g(5);
    long long decoded = 0, dropped = 0;
    bool locked = true;
    char list[128] = "";
    for (uint8_t code : {0x10, 0x50, 0xD0, 0x92, 0x94, 0x98}) {
        for (uint8_t len : {17, 9}) {
            tptx::Bits bits;
            const int scr = (int)(g.uniform() * 128);
            for (int rep = 0; rep < 25; rep++) {
                std::vector<uint8_t> o = {0x7F, 0xFF, 0x03, 0x00, len, code};
                for (int k = 0; k < 16; k++) o.push_back((uint8_t)(g.uniform() * 256));
                for (auto& b : tptx::blocks(o)) { auto f = tptx::dataFrame(b, scr); bits.insert(bits.end(), f.begin(), f.end()); }
            }
            TetrapolDecoder d;
            feedAll(d, channelIq(tptx::gmsk(bits, TetrapolDecoder::kRate), 0.05f, g));
            const auto st = d.stats();
            decoded += st.decodedFrames;
            dropped += st.dropped[TetrapolDecoder::DropSearch];
            locked &= st.syncs > 0;
        }
        snprintf(list + strlen(list), sizeof list - strlen(list), "%s%02X", list[0] ? " " : "", code);
    }
    CHECK(locked && decoded == 0 && dropped > 1000, "andere Nachrichtencodes mit dem Kopf des BCH (%s, Länge 17 und 9, je 2 s): %lld Rahmen verworfen, %lld decodiert",
          list, dropped, decoded);
}

static void noiseTable() {
    printf("Rauschen (je I/Q-Komponente, Träger 0,5): Erkennung und D_SYSTEM_INFO je BCH-Block, 12 s ab zufälligem Rahmen\n");
    printf("   Rauschen  SNR (12,5 kHz)  Trägererkennung  Zelle angezeigt  D_SYSTEM_INFO/BCH-Blöcke\n");
    for (float noise : {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f}) {
        int det = 0, shown = 0;
        long long sys = 0, blocks = 0;
        const int runs = 4;
        for (int run = 0; run < runs; run++) {
            tptx::ControlChannel cc;
            cc.scr = (int)(rng() % 128);
            cc.rng.seed(rng());
            cc.frames(600, (int)(rng() % 200));
            Rx r = receive(iq(cc.bits, (double)(int)(rng() % 600) - 300, noise));
            det += r.st.locked || r.st.syncs > 0;
            shown += fieldsOk(r.cell, cc.si, cc.scr);
            sys += r.st.sysinfos;
            for (auto kd : cc.kinds) blocks += kd == tptx::BCH;
        }
        blocks /= 4;
        const double snr = 10 * log10(0.25 / (2.0 * noise * noise * 12500 / kFs));
        printf("   %.2f      %5.1f dB        %d/%d              %d/%d              %lld/%lld\n", noise, snr, det, runs, shown, runs, sys, blocks);
        if (noise <= 0.21f) CHECK(shown == runs, "bei Rauschen %.2f immer angezeigt", noise);
    }
}

// The spectrum search's check of one carrier (Tetrapol.kt TetrapolCheck, TetrapolCheckTiming): the
// decoder is started on the centre the search spectrum measured, which can be up to about 1 kHz
// beside the carrier, among neighbours 12.5 kHz away and the stick's lines. Measured here: when
// the decoder locks, when the first D_SYSTEM_INFO and the confirmed cell come, read every 100 ms
// like the search does. The search gives 2 s for the lock (weak carriers on a stick took up to 1.6 s), then 4.5 s for the broadcast (two
// chances: a weak or off-centre carrier misses one BCH now and then), then 2.5 s for the
// confirmation; these times must hold at every start position in the superframe down to 18 dB.
// At 14 dB the carrier is always in sync, the broadcast is read in most runs (noise table: about
// nine in ten BCH blocks there). A line inside the channel (6 kHz beside the centre at -6 dB) stops
// the decoder altogether; the search cannot help that.
static constexpr int kCheckLockMs = 2000, kCheckBchMs = 4500, kCheckCellMs = 2500;

struct BandSignal { std::vector<double> dev; double off; double amp; };  // dev empty: an unmodulated line

// several signals and noise -> u8 I/Q at kFs, as the stick delivers them
static std::vector<uint8_t> band(const std::vector<BandSignal>& sigs, size_t n, float noise, std::mt19937& g) {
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
        cu8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (re[i] + nd(g))), 0, 255);
        cu8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (im[i] + nd(g))), 0, 255);
    }
    return cu8;
}

// ms after the start of the decoder: lock, first D_SYSTEM_INFO, confirmed cell (-1 = not within the samples)
struct CheckTimes { int lock = -1, bch = -1, cell = -1; TetrapolDecoder::Cell c; };

static CheckTimes checkTimes(const std::vector<uint8_t>& cu8, double tuneOff) {
    AudioOut ao;
    AnalogRx rx(ao);
    TetrapolDecoder dec;
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(tuneOff);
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
        if (t.bch < 0 && st.sysinfos > 0) t.bch = ms;
        if (t.cell < 0 && dec.cell().valid) { t.cell = ms; t.c = dec.cell(); }
    }
    return t;
}

static void searchCheck() {
    printf("Prüfung eines Trägers in der Spektrumsuche (Decoder auf der gemessenen Mitte; Sync bis %d ms, Rundsendung bis %d ms danach, Bestätigung bis %d ms danach):\n",
           kCheckLockMs, kCheckBchMs, kCheckCellMs);
    std::mt19937 g(29);
    const size_t n = (size_t)(kFs * (kCheckLockMs + kCheckBchMs + kCheckCellMs + 400) / 1000);
    auto control = [&](int first, int scr) {
        tptx::ControlChannel cc;
        cc.scr = scr;
        cc.rng.seed(g());
        cc.frames((int)(n / kFs * 50) + 2, first);
        return tptx::gmsk(cc.bits, kFs, false, 0, 0.0, 0.0);
    };
    auto traffic = [&]() { return tptx::gmsk(tptx::voiceChannel((int)(n / kFs * 50) + 2, 13, g), kFs, false, 0, 0.0, 0.0); };
    // control channels: strong and weak, the search's centre up to 1 kHz off, every eighth of the superframe
    struct Case { const char* name; double err; float noise; double neighbour; bool weak; };
    const Case cases[] = {
        {"stark, Mitte genau", 0, 0.05f, 0, false},
        {"stark, Mitte +1 kHz daneben", 1000, 0.05f, 0, false},
        {"18 dB, Mitte -1 kHz daneben", -1000, 0.2f, 0, false},
        {"Nachbar 12,5 kHz daneben 6 dB stärker, Linie 10 kHz daneben", 500, 0.06f, -12500, false},
        {"14 dB, Mitte -600 Hz", -600, 0.3f, 0, true},
    };
    for (const Case& k : cases) {
        int worstLock = 0, worstBch = 0, worstCell = 0, ok = 0, runs = 0, synced = 0;
        bool idOk = true;
        for (int first = 0; first < 200; first += 25, runs++) {
            // the band's sum stays below full scale: with the neighbour the control channel is lower
            std::vector<BandSignal> sigs = {{control(first, 21), kOff + k.err, k.neighbour != 0 ? 0.3 : 0.5}};
            if (k.neighbour != 0) {
                sigs.push_back({traffic(), kOff + k.err + k.neighbour, 0.6});
                sigs.push_back({{}, kOff + k.err + 10000, 0.15});
            }
            const CheckTimes t = checkTimes(band(sigs, n, k.noise, g), kOff);
            const bool in = t.lock >= 0 && t.lock <= kCheckLockMs && t.bch >= 0 && t.bch - t.lock <= kCheckBchMs && t.cell >= 0 && t.cell - t.bch <= kCheckCellMs;
            ok += in;
            synced += t.lock >= 0 && t.lock <= kCheckLockMs;
            idOk &= t.cell < 0 || (t.c.bnId == 7 && t.c.rswId == 5 && t.c.bsId == 33);
            worstLock = std::max(worstLock, t.lock < 0 ? 99999 : t.lock);
            worstBch = std::max(worstBch, t.bch < 0 ? 99999 : t.bch - std::max(0, t.lock));
            worstCell = std::max(worstCell, t.cell < 0 ? 99999 : t.cell - std::max(0, t.bch));
        }
        CHECK((k.weak ? synced == runs && 2 * ok >= runs : ok == runs) && idOk,
              "Steuerkanal %s: %d/%d in Sync, %d/%d mit Zelle in der Zeit, längstens Sync %d ms, Rundsendung %d ms danach, Zelle %d ms danach",
              k.name, synced, runs, ok, runs, worstLock, worstBch, worstCell);
    }
    // a traffic channel: in sync, never a broadcast; also weak and off-centre
    for (const Case& k : {Case{"stark", 0, 0.05f, 0}, Case{"schwach (14 dB), Mitte +800 Hz", 800, 0.3f, 0}}) {
        int worstLock = 0, ok = 0, runs = 4;
        for (int r = 0; r < runs; r++) {
            const CheckTimes t = checkTimes(band({{traffic(), kOff + k.err, 0.5}}, n, k.noise, g), kOff);
            ok += t.lock >= 0 && t.lock <= kCheckLockMs && t.bch < 0 && t.cell < 0;
            worstLock = std::max(worstLock, t.lock < 0 ? 99999 : t.lock);
        }
        CHECK(ok == runs, "Verkehrskanal %s: %d/%d in Sync ohne Rundsendung, längstens Sync %d ms", k.name, ok, runs, worstLock);
    }
    // what is no Tetrapol carrier: no sync within the check's first part
    {
        const size_t m = (size_t)(kFs * kCheckLockMs / 1000);
        const CheckTimes line = checkTimes(band({{{}, kOff + 300, 0.5}}, m, 0.05f, g), kOff);
        const CheckTimes noise = checkTimes(band({}, m, 0.3f, g), kOff);
        std::vector<double> fsk(m);  // 4FSK 4800 Bd like DMR, ±648/±1944 Hz
        double d = 648;
        for (size_t i = 0; i < m; i++) {
            if (i % 50 == 0) d = (g() % 2 ? 1 : -1) * (g() % 2 ? 648.0 : 1944.0);
            fsk[i] = d;
        }
        const CheckTimes other = checkTimes(band({{fsk, kOff, 0.5}}, m, 0.05f, g), kOff);
        CHECK(line.lock < 0 && noise.lock < 0 && other.lock < 0, "unmodulierte Linie, Rauschen, 4FSK: kein Sync in %d ms (%d, %d, %d)",
              kCheckLockMs, line.lock, noise.lock, other.lock);
    }
}

static void noiseAlone(double seconds) {
    std::normal_distribution<float> nd(0, 0.3f);
    std::vector<uint8_t> cu8((size_t)(2 * kFs * seconds));
    for (auto& v : cu8) v = (uint8_t)std::clamp((int)lrint(127.4 + 100 * nd(rng)), 0, 255);
    Rx r = receive(cu8);
    CHECK(r.st.syncs == 0 && r.st.frames == 0 && !r.st.locked && !r.cell.valid, "nur Rauschen, %.0f s: %lld Syncs, %lld Rahmen", seconds, r.st.syncs, r.st.frames);
}

static void matrix(const std::vector<std::string>& dmrFiles) {
    printf("Andere Signale gegen alle Decoder (240 kS/s):\n");
    struct Sig { std::string name; std::vector<uint8_t> iq; };
    std::vector<Sig> sigs;
    {
        tptx::ControlChannel cc;
        cc.frames(400, 0);
        sigs.push_back({"Tetrapol", iq(cc.bits, 0, 0.03f)});
    }
    sigs.push_back({"TETRA", netid::tetraIq(6, 0.02f, rng)});
#ifdef NETID_P25
    {
        p25tx::Carrier c;
        auto bc = p25tx::broadcasts(p25tx::SiteCfg());
        for (int t = 0; t < 60; t++) c.tsdu(0x293, {bc[(size_t)t % bc.size()], bc[(size_t)(t + 1) % bc.size()], p25tx::excluded(t % p25tx::ExcludedCount)});
        for (int i = 0; i < 10; i++) c.other(0x293, i % 2 ? 10 : 5, 1568);
        sigs.push_back({"P25", fmIq(p25tx::c4fm(c.d, kFs), 0, 0.02f, rng)});
    }
#endif
    sigs.push_back({"D-STAR", fmIq(netid::dstarDev(rng), 0, 0.02f, rng)});
    sigs.push_back({"System Fusion", fmIq(netid::ysfDev(rng), 0, 0.02f, rng)});
    sigs.push_back({"M17", fmIq(netid::m17Dev(rng), 0, 0.02f, rng)});
    sigs.push_back({"dPMR", fmIq(dpmrDeviation(40, rng), 0, 0.02f, rng)});
    for (auto& f : dmrFiles) {
        auto d = netid::dmrDev(f);
        if (!d.empty()) sigs.push_back({"DMR (" + f.substr(f.find_last_of('/') + 1) + ")", fmIq(d, 0, 0.02f, rng)});
    }
    for (auto& s : sigs) {
        Heard h = netid::listen(s.iq);
        const bool own = s.name == "Tetrapol";
        if (own) {
            bool p25Quiet = true;
#ifdef NETID_P25
            p25Quiet = h.p25Syncs == 0 && !h.p25Site;
#endif
            CHECK(h.tetrapolCell && h.dmrEv + h.dpmrEv + h.dstarEv + h.ysfEv + h.m17Ev == 0 && !h.tetraCell && p25Quiet,
                  "%s (%.1f s): Tetrapol-Zelle; DMR %zu, dPMR %zu, D-STAR %zu, YSF %zu, M17 %zu Ereignisse, TETRA %s (%ld Bursts; Syncs DMR %ld dPMR %ld D-STAR %ld YSF %ld M17 %ld)",
                  s.name.c_str(), s.iq.size() / 2 / kFs, h.dmrEv, h.dpmrEv, h.dstarEv, h.ysfEv, h.m17Ev, h.tetraCell ? "Zelle!" : "keine Zelle",
                  h.tetraBursts, h.dmrSyncs, h.dpmrSyncs, h.dstarSyncs, h.ysfSyncs, h.m17Syncs);
        } else {
            CHECK(h.tetrapolSyncs == 0 && h.tetrapolFrames == 0 && !h.tetrapolLocked,
                  "%s (%.1f s): Tetrapol %lld Syncs, %lld Rahmen (TETRA %s, DMR %ld/%zu, dPMR %ld/%zu, D-STAR %ld/%zu, YSF %ld/%zu, M17 %ld/%zu Syncs/Ereignisse)",
                  s.name.c_str(), s.iq.size() / 2 / kFs, h.tetrapolSyncs, h.tetrapolFrames, h.tetraCell ? "Zelle" : "keine Zelle",
                  h.dmrSyncs, h.dmrEv, h.dpmrSyncs, h.dpmrEv, h.dstarSyncs, h.dstarEv, h.ysfSyncs, h.ysfEv, h.m17Syncs, h.m17Ev);
        }
    }
}

// Random and bit-flipped input into every stage that reads received bits. A fixed number of rounds
// (36000 for each second asked for, what the sanitizer build did on the CI runner): the same inputs
// on every machine, not as many as its speed allows.
static long long fuzz(double seconds) {
    const long long rounds = (long long)(seconds * 36000);
    long long n = 0;
    std::uniform_real_distribution<float> u(-3.f, 3.f);
    tptx::ControlChannel cc;
    cc.frames(8, 0);
    while (n < rounds) {
        // stage 1: soft frames (random, or a real BCH frame with flipped bits) -> coded -> decoded
        float m[160], c[152];
        const bool real = n & 1;
        for (int k = 0; k < 160; k++) {
            m[k] = real ? ((cc.bits[(size_t)(k + 160 * (n % 4))] ^ (k ? cc.bits[(size_t)(k - 1 + 160 * (n % 4))] : 0)) ? 1.f : -1.f) : u(rng);
            if (real && rng() % 16 == 0) m[k] = -m[k];
            if (rng() % 1000 == 0) m[k] = (rng() & 1) ? INFINITY : NAN;
        }
        TetrapolDecoder::receivedToCoded(m, (int)(rng() % 128), c);
        uint8_t d[74];
        TetrapolDecoder::decodeFrame(c, d);
        // stage 2: random and flipped HDLC frames into the header check and the field parser
        uint8_t o[24];
        if (real) {
            auto f = tptx::sysinfoFrame(cc.si);
            memcpy(o, f.data(), 22);
            o[rng() % 24] ^= (uint8_t)(1 << (rng() % 8));
            if (rng() % 3 == 0) o[4] = (uint8_t)rng();
            if (rng() % 3 == 0) o[6] = (uint8_t)rng();
        } else {
            for (auto& v : o) v = (uint8_t)rng();
            o[0] = 0x7F; o[1] = 0xFF; o[2] = 0x03; o[3] = 0; o[5] = 0x90;
        }
        TetrapolDecoder::Cell cell;
        TetrapolDecoder::parseSysinfo(o, cell);
        uint8_t bits[192];
        for (auto& b : bits) b = rng() & 1;
        TetrapolDecoder::fcsOk(bits, (int)(rng() % 193));
        n++;
    }
    // stage 3: the whole decoder on random complex samples, on a flipped real signal and on extremes
    TetrapolDecoder dec;
    std::vector<std::complex<float>> x(48000);
    for (int round = 0; round < 6; round++) {
        for (auto& v : x) v = std::complex<float>(u(rng) * (round == 3 ? 1e30f : 1.f), u(rng));
        if (round == 4) for (auto& v : x) v = std::complex<float>(NAN, 0);
        if (round == 5) std::fill(x.begin(), x.end(), std::complex<float>(0, 0));
        dec.feed(x.data(), x.size());
        n += (long long)x.size() / 160;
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
    channel();
    excluded();
    carrierLoss();
    otherCodes();
    noiseTable();
    searchCheck();
    noiseAlone(noiseSeconds);
    matrix(dmrFiles);
    long long n = fuzz(fuzzSeconds);
    printf("   OK   Zufalls- und Bitfehler-Eingaben: %lld Rahmen/Nachrichten ohne Absturz\n", n);
    printf(fails ? "TETRAPOL TEST FAILED (%d)\n" : "tetrapol: all checks passed\n", fails);
    return fails ? 1 : 0;
}
