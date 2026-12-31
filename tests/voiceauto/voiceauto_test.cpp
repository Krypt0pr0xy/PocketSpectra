// SPDX-License-Identifier: GPL-2.0-or-later
// The automatic choice of the digital voice mode (voice_auto.h) as the app runs it: u8 I/Q at
// 240 kS/s -> AnalogRx NFM (12.5 kHz while detecting, then the filter of the mode found, as
// Radio.kt sets it) -> VoiceAuto with every voice decoder and the network displays.
//   - each mode alone (DMR repeater and late entry, dPMR, NXDN48, NXDN96, D-STAR, YSF, M17): Auto
//     picks it and never another mode (the cross-mode matrix), its decoder reports the call,
//   - D-STAR and YSF speech (kept outside AnalogRx, as jni.cpp's sinks): through VoiceAuto::speaks
//     only once Auto picked that mode, the synthesis started afresh then; silent while it searches,
//   - noise, analog FM speech, an unmodulated carrier: nothing,
//   - TETRA main carrier, TETRA Direct Mode, Tetrapol, P25: the system type, no voice mode, silent,
//   - a sequence of different modes on one channel: each one in turn,
//   - NXDN alone (the manual NXDN choice): the rate of each signal,
//   - the narrow filter of the 6.25 kHz modes against the plain 12.5 kHz discriminator,
//   - the computing cost of detecting against one decoder.
// Arguments: the DMR recordings of tests/dmr/dmr_test --samples (repeater, late entry).
#include "netid_signals.h"
#include "nxdn_tx.h"
#include "p25_tx.h"
#include "tetrapol_tx.h"
#include "tetra_dmo_tx.h"
#include "voice_auto.h"
#include <chrono>
#include <map>
#include <set>

static std::mt19937 rng(11);
static const char* const kKind[] = {"DMR", "dPMR", "NXDN48", "NXDN96", "D-STAR", "YSF", "M17"};
static const char* const kSys[] = {"TETRA", "TETRA DMO", "Tetrapol", "P25"};
static constexpr unsigned kAll = (1u << VoiceAuto::kKinds) - 1;
static constexpr unsigned kAuto = kAll | VoiceAuto::kNetworks;

struct Heard {
    std::vector<int> kinds, systems;     // after every block
    std::set<int> kindSet, sysSet;
    size_t events[VoiceAuto::kKinds] = {};
    double firstAt = -1;                  // s until the first mode or system
    float peak = 0;                       // loudest output sample
    float dmoRate = 0;
    std::vector<float> kappa, share;      // the pre-check per block
    double seconds = 0;
};

// u8 I/Q -> the app's receiver with the automatic choice (mask); the channel filter follows what
// was found as in the app
static Heard listen(const std::vector<uint8_t>& cu8, unsigned mask = kAuto, bool narrowPath = true,
                    const std::function<void(DstarDecoder&, YsfDecoder&, VoiceAuto&)>& sinks = nullptr) {
    AudioOut ao;
    AnalogRx rx(ao);
    DstarDecoder ds;
    YsfDecoder ys;
    M17Decoder m17;
    TetraDecoder te;
    TetrapolDecoder tp;
    P25Decoder p25;
    VoiceAuto va;
    va.setNarrowPathForTest(narrowPath);
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(kOff);
    int bw = 12500;
    rx.setDemod(Demod::NFM, bw);
    rx.setSquelch(-200.f);
    VoiceAuto::Decoders d;
    d.dmr = &rx.dmr; d.dpmr = &rx.dpmr; d.nxdn48 = &rx.nxdn; d.nxdn96 = &rx.nxdnHi;
    d.dstar = &ds; d.ysf = &ys; d.m17 = &m17; d.tetra = &te; d.tetrapol = &tp; d.p25 = &p25;
    va.start(mask, d);
    if (sinks) sinks(ds, ys, va);
    rx.setVoiceAuto([&](const cf* pre, const cf* chan, const float* disc, size_t n, int hz) { va.feed(pre, chan, disc, n, hz); },
                    [&](int k) { return va.plays(k); });
    Heard h;
    const size_t block = 16384;
    for (size_t i = 0; i < cu8.size(); i += block) {
        rx.onSamples(cu8.data() + i, std::min(block, cu8.size() - i));
        const VoiceAuto::State st = va.state();
        h.kinds.push_back(st.kind);
        h.systems.push_back(st.system);
        if (st.kind >= 0) h.kindSet.insert(st.kind);
        if (st.system >= 0) h.sysSet.insert(st.system);
        if (h.firstAt < 0 && (st.kind >= 0 || st.system >= 0)) h.firstAt = (double)(i + block) / 2 / kFs;
        h.dmoRate = std::max(h.dmoRate, st.dmoPerSecond);
        h.kappa.push_back(va.lastKappa());
        h.share.push_back(va.lastInChannel());
        const int want = st.kind >= 0 ? VoiceAuto::filterHz(st.kind) : 12500;
        if (want != bw) { bw = want; rx.setDemod(Demod::NFM, bw); }
        h.events[VoiceAuto::Dmr] += rx.dmr.poll().size();
        h.events[VoiceAuto::Dpmr] += rx.dpmr.poll().size();
        h.events[VoiceAuto::Nxdn48] += rx.nxdn.poll().size();
        h.events[VoiceAuto::Nxdn96] += rx.nxdnHi.poll().size();
        h.events[VoiceAuto::Dstar] += ds.poll().size();
        h.events[VoiceAuto::Ysf] += ys.poll().size();
        h.events[VoiceAuto::M17] += m17.poll().size();
    }
    for (float v : ao.L) h.peak = std::max(h.peak, std::fabs(v));
    h.seconds = (double)cu8.size() / 2 / kFs;
    return h;
}

// the signals of the test tree, as deviation at kFs
static std::vector<double> nxdnDev(bool nxdn96) {
    nxdntx::Call c;
    c.mode = nxdn96 ? 2 : 0;
    c.superframes = 4;
    std::vector<nxdntx::Frame> sent;
    std::vector<int> sym;
    nxdntx::randomSymbols(sym, 50, rng);
    auto s = nxdntx::call(c, nxdn96, rng, sent);
    sym.insert(sym.end(), s.begin(), s.end());
    const int baud = nxdn96 ? 4800 : 2400;
    return nxdntx::deviation(sym, kFs, baud, nxdn96 ? 800 : 350);
}
static std::vector<double> p25Dev() {
    p25tx::Carrier c;
    c.rng.seed(rng());
    p25tx::SiteCfg cfg;
    auto bc = p25tx::broadcasts(cfg);
    for (int t = 0; t < 50; t++) {
        std::vector<std::vector<uint8_t>> blocks;
        for (int i = 0; i < 3; i++) blocks.push_back(bc[(size_t)(3 * t + i) % bc.size()]);
        c.tsdu(cfg.nac, blocks);
    }
    return p25tx::c4fm(c.d, kFs);
}
static std::vector<double> tetrapolDev() {
    tptx::ControlChannel cc;
    cc.frames(300, 0);
    return tptx::gmsk(cc.bits, kFs);
}
// analog FM speech: a few tones moving like a voice, 3 kHz peak deviation, a CTCSS tone
static std::vector<double> analogDev(double seconds) {
    std::vector<double> d((size_t)(seconds * kFs));
    for (size_t i = 0; i < d.size(); i++) {
        const double t = (double)i / kFs, env = 0.5 + 0.5 * std::sin(2 * M_PI * 3.1 * t);
        d[i] = 2500 * env * (0.5 * std::sin(2 * M_PI * (420 + 80 * std::sin(2 * M_PI * 1.3 * t)) * t) + 0.3 * std::sin(2 * M_PI * 1250 * t) +
                             0.2 * std::sin(2 * M_PI * 2400 * t)) + 300 * std::sin(2 * M_PI * 88.5 * t);
    }
    return d;
}
static std::vector<double> silence(double seconds) { return std::vector<double>((size_t)(seconds * kFs), 0.0); }
static std::vector<uint8_t> noiseIq(double seconds, float noise) {
    std::normal_distribution<float> nd(0, noise);
    std::vector<uint8_t> cu8((size_t)(2 * kFs * seconds));
    for (auto& v : cu8) v = (uint8_t)std::clamp((int)lrint(127.4 + 100 * nd(rng)), 0, 255);
    return cu8;
}
// noise only where the carrier is off: the FM signal with a carrier of 0 there
static std::vector<uint8_t> burstsIq(const std::vector<std::vector<double>>& parts, double gap, float noise) {
    std::vector<uint8_t> out;
    for (auto& p : parts) {
        auto a = fmIq(p, 0, noise, rng);
        out.insert(out.end(), a.begin(), a.end());
        auto g = noiseIq(gap, noise);
        out.insert(out.end(), g.begin(), g.end());
    }
    return out;
}
static std::vector<uint8_t> tmoIq(double seconds, float noise) {
    tetratx::Sym s;
    tetratx::tmoCarrier(s, (int)(seconds * 18000 / 255), rng);
    return tetratx::iq(s, kFs, kOff, 0, 0.35, noise, rng);
}
static std::vector<uint8_t> dmoIq(int multiframes, float noise) {
    tetratx::Sym s;
    tetratx::dmoCall(s, multiframes, rng);
    for (int i = 0; i < 18000; i++) s.push_back(0);  // a second without carrier after it
    return tetratx::iq(s, kFs, kOff, 300, 0.35, noise, rng);
}

static std::string names(const std::set<int>& s, const char* const* n) {
    std::string r;
    for (int k : s) r += (r.empty() ? "" : ", ") + std::string(n[k]);
    return r.empty() ? "-" : r;
}

struct Sig { std::string name; std::vector<uint8_t> iq; int kind; int system; };

static std::vector<Sig> voiceSignals(const std::vector<std::string>& dmrFiles, float noise) {
    std::vector<Sig> sigs;
    for (auto& f : dmrFiles) {
        auto d = netid::dmrDev(f);
        if (!d.empty()) sigs.push_back({"DMR (" + f.substr(f.find_last_of('/') + 1) + ")", fmIq(d, 0, noise, rng), VoiceAuto::Dmr, -1});
    }
    sigs.push_back({"dPMR", fmIq(dpmrDeviation(40, rng), 0, noise, rng), VoiceAuto::Dpmr, -1});
    sigs.push_back({"NXDN48", fmIq(nxdnDev(false), 0, noise, rng), VoiceAuto::Nxdn48, -1});
    sigs.push_back({"NXDN96", fmIq(nxdnDev(true), 0, noise, rng), VoiceAuto::Nxdn96, -1});
    sigs.push_back({"D-STAR", fmIq(netid::dstarDev(rng), 0, noise, rng), VoiceAuto::Dstar, -1});
    sigs.push_back({"YSF", fmIq(netid::ysfDev(rng), 0, noise, rng), VoiceAuto::Ysf, -1});
    sigs.push_back({"M17", fmIq(netid::m17Dev(rng), 0, noise, rng), VoiceAuto::M17, -1});
    return sigs;
}

static void eachModeAlone(const std::vector<std::string>& dmrFiles) {
    printf("Jede Betriebsart allein (Auto, 240 kS/s), Kreuzmatrix: Blöcke, in denen eine Betriebsart gewonnen hat\n");
    printf("   %-26s", "Signal");
    for (auto n : kKind) printf("%8s", n);
    printf("   erkannt nach\n");
    for (auto& s : voiceSignals(dmrFiles, 0.02f)) {
        Heard h = listen(s.iq);
        int count[VoiceAuto::kKinds] = {};
        for (int k : h.kinds) if (k >= 0) count[k]++;
        printf("   %-26s", s.name.c_str());
        for (int k = 0; k < VoiceAuto::kKinds; k++) printf("%8d", count[k]);
        printf("   %.2f s\n", h.firstAt);
        CHECK(h.kindSet == std::set<int>{s.kind} && h.sysSet.empty(), "%s: nur %s erkannt (%s)", s.name.c_str(), kKind[s.kind], names(h.kindSet, kKind).c_str());
        const double limit = s.kind == VoiceAuto::Dstar ? 1.5 : 1.0;  // D-STAR: three checks
        CHECK(h.firstAt >= 0 && h.firstAt < limit, "%s: in %.2f s erkannt", s.name.c_str(), h.firstAt);
        CHECK(h.events[s.kind] > 0, "%s: sein Decoder meldet das Gespräch (%zu Ereignisse)", s.name.c_str(), h.events[s.kind]);
        size_t others = 0;
        for (int k = 0; k < VoiceAuto::kKinds; k++) if (k != s.kind) others += h.events[k];
        CHECK(others == 0, "%s: kein anderer Decoder meldet etwas (%zu)", s.name.c_str(), others);
    }
}

// D-STAR's and YSF's speech as jni.cpp hands it on (dstarSpeech, ysfSpeech): the frames their
// decoders give, through VoiceAuto::speaks
static void dvSpeech(const std::vector<std::string>& dmrFiles) {
    printf("Sprache von D-STAR und YSF (Auto): Rahmen gespielt / zurückgehalten\n");
    struct Count { int played = 0, held = 0, firsts = 0, wrong = 0; bool firstPlayedFirst = false; };
    for (auto& s : voiceSignals(dmrFiles, 0.02f)) {
        Count c[2];  // 0 D-STAR, 1 YSF
        auto take = [&](VoiceAuto& va, int i, int kind, bool first) {
            if (!va.speaks(kind, first)) { c[i].held++; return; }
            if (c[i].played == 0) c[i].firstPlayedFirst = first;
            c[i].played++;
            if (first) c[i].firsts++;
            if (va.state().kind != kind) c[i].wrong++;  // played while another mode won or none
        };
        listen(s.iq, kAuto, true, [&](DstarDecoder& ds, YsfDecoder& ys, VoiceAuto& va) {
            ds.setVoiceSink([&](const char[4][24], bool first) { take(va, 0, VoiceAuto::Dstar, first); });
            ys.setVoiceSink([&](const YsfDecoder::Voice& v) { take(va, 1, VoiceAuto::Ysf, v.first); });
        });
        printf("   %-26s D-STAR %d / %d, YSF %d / %d\n", s.name.c_str(), c[0].played, c[0].held, c[1].played, c[1].held);
        for (int i = 0; i < 2; i++) {
            const int kind = i == 0 ? VoiceAuto::Dstar : VoiceAuto::Ysf;
            const char* n = kKind[kind];
            CHECK(c[i].wrong == 0, "%s: %s spricht nur, solange Auto %s gewählt hat (%d Rahmen sonst)", s.name.c_str(), n, n, c[i].wrong);
            if (s.kind == kind) {
                CHECK(c[i].played > 0, "%s: die Sprache wird gespielt, sobald Auto die Betriebsart gewählt hat (%d Rahmen)", s.name.c_str(), c[i].played);
                CHECK(c[i].firstPlayedFirst && c[i].firsts == 1, "%s: die Sprachausgabe beginnt mit dem ersten gespielten Rahmen neu (%d Neuanfänge)", s.name.c_str(), c[i].firsts);
            } else {
                CHECK(c[i].played == 0, "%s: %s bleibt stumm (%d Rahmen)", s.name.c_str(), n, c[i].played);
            }
        }
        if (s.kind == VoiceAuto::Dstar)
            CHECK(c[0].held > 0, "D-STAR: Rahmen, bevor Auto D-STAR gewählt hat, bleiben stumm (%d zurückgehalten)", c[0].held);
    }
}

static void nothing() {
    printf("Kein Digitalfunk:\n");
    struct N { std::string name; std::vector<uint8_t> iq; };
    std::vector<N> sigs;
    sigs.push_back({"Rauschen 20 s", noiseIq(20, 0.3f)});
    sigs.push_back({"Rauschen schwach 10 s", noiseIq(10, 0.05f)});
    sigs.push_back({"Analoges FM 10 s", fmIq(analogDev(10), 0, 0.02f, rng)});
    sigs.push_back({"Analoges FM verrauscht 10 s", fmIq(analogDev(10), 0, 0.2f, rng)});
    sigs.push_back({"Träger ohne Modulation 5 s", fmIq(silence(5), 0, 0.02f, rng)});
    {
        // 4800 bit/s GMSK of random bits with two D-STAR data syncs in their 420 ms rhythm and
        // nothing else of D-STAR: what some other data signals look like to the D-STAR decoder
        DstarTx tx;
        static const uint8_t sync[3] = {0x55, 0x2D, 0x16};
        auto noise = [&](int n) { for (int i = 0; i < n; i++) tx.bits.push_back((uint8_t)(rng() & 1)); };
        noise(2400);
        tx.frame(sync);
        noise(21 * 96 - 96);
        tx.frame(sync);
        noise(4800);
        sigs.push_back({"GMSK mit zwei D-STAR-Datensyncs", fmIq(gmsk(tx.bits, kFs), 0, 0.02f, rng)});
    }
    for (auto& s : sigs) {
        Heard h = listen(s.iq);
        CHECK(h.kindSet.empty() && h.sysSet.empty(), "%s: nichts erkannt (%s / %s)", s.name.c_str(), names(h.kindSet, kKind).c_str(), names(h.sysSet, kSys).c_str());
    }
}

static void networks() {
    printf("Erkannt, nicht dekodiert (Auto):\n");
    std::vector<Sig> sigs;
    sigs.push_back({"TETRA (Basisstation)", tmoIq(4, 0.02f), -1, VoiceAuto::Tetra});
    sigs.push_back({"TETRA verrauscht", tmoIq(4, 0.08f), -1, VoiceAuto::Tetra});
    sigs.push_back({"TETRA DMO", dmoIq(3, 0.02f), -1, VoiceAuto::TetraDmo});
    sigs.push_back({"TETRA DMO verrauscht", dmoIq(3, 0.1f), -1, VoiceAuto::TetraDmo});
    sigs.push_back({"Tetrapol", fmIq(tetrapolDev(), 0, 0.03f, rng), -1, VoiceAuto::Tetrapol});
    sigs.push_back({"P25", fmIq(p25Dev(), 0, 0.03f, rng), -1, VoiceAuto::P25});
    for (auto& s : sigs) {
        Heard h = listen(s.iq);
        float k = 0, sh = 0;
        int n = 0;
        for (size_t i = h.kappa.size() / 4; i < h.kappa.size(); i++) { k += h.kappa[i]; sh += h.share[i]; n++; }
        printf("   %-22s Hüllkurve E|z|^4/(E|z|^2)^2 %.2f, Anteil im Kanal %.2f, erkannt nach %.2f s, DMO %.1f Bursts/s\n", s.name.c_str(), k / n, sh / n, h.firstAt, h.dmoRate);
        CHECK(h.sysSet == std::set<int>{s.system}, "%s: als %s erkannt (%s)", s.name.c_str(), kSys[s.system], names(h.sysSet, kSys).c_str());
        CHECK(h.kindSet.empty(), "%s: keine Sprech-Betriebsart (%s)", s.name.c_str(), names(h.kindSet, kKind).c_str());
        CHECK(h.peak == 0, "%s: stumm (Spitze %.4f)", s.name.c_str(), h.peak);
    }
    // the trunked decoder recognising only (as Auto runs it): it decodes no block, not the BSCH of a
    // main carrier and not the SCH/S (DMAC-SYNC) of a Direct Mode synchronization burst
    for (int dmo = 0; dmo < 2; dmo++) {
        auto iq = dmo ? dmoIq(3, 0.02f) : tmoIq(3, 0.02f);
        AudioOut ao;
        AnalogRx rx(ao);
        TetraDecoder te;
        te.setRecogniseOnly(true);
        rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(kOff);
        rx.setDemod(Demod::AM, 25000);
        rx.setSquelch(-200.f);
        rx.setIqSink([&](const cf* p, size_t n) { te.feed(p, n); });
        for (size_t i = 0; i < iq.size(); i += 16384) rx.onSamples(iq.data() + i, std::min<size_t>(16384, iq.size() - i));
        const auto st = te.stats();
        CHECK(!te.cell().valid && st.syncs == 0 && st.bschBlocks == 0 && st.bnchBlocks == 0 && st.sysinfos == 0,
              "%s: nur erkannt, kein Block dekodiert (gesperrt %d, Bursts %ld von %ld Zeitschlitzen)", dmo ? "TETRA DMO" : "TETRA-Basisstation", st.locked, st.bursts, st.burstSlots);
    }
    // Direct Mode bursts: counted in a clean signal (setup 4 + 1 synchronization bursts per
    // multiframe, 16 normal bursts per multiframe, three multiframes)
    {
        tetratx::Sym s;
        tetratx::dmoCall(s, 3, rng);
        auto iq = tetratx::iq(s, 48000, 0, 0, 0.35, 0.01f, rng);
        std::vector<cf> x(iq.size() / 2);
        for (size_t i = 0; i < x.size(); i++) x[i] = cf((iq[2 * i] - 127.4f) / 100.f, (iq[2 * i + 1] - 127.4f) / 100.f);
        TetraDmoDetector det;
        det.feed(x.data(), x.size());
        const auto& st = det.stats();
        CHECK(st.dsbs == 4 + 2 * 3 && st.dnbs == 15 + 17 * 2, "DMO-Bursts gezählt: %lld Synchronisation (soll 10), %lld normal (soll 49)", st.dsbs, st.dnbs);
        // the same on a trunked main carrier: its synchronization bursts lack the P3 preamble
        tetratx::Sym t;
        tetratx::tmoCarrier(t, 18 * 4 * 8, rng);
        auto iq2 = tetratx::iq(t, 48000, 0, 0, 0.35, 0.01f, rng);
        std::vector<cf> y(iq2.size() / 2);
        for (size_t i = 0; i < y.size(); i++) y[i] = cf((iq2[2 * i] - 127.4f) / 100.f, (iq2[2 * i + 1] - 127.4f) / 100.f);
        TetraDmoDetector det2;
        det2.feed(y.data(), y.size());
        CHECK(det2.stats().dsbs == 0 && det2.stats().dnbs == 0, "Basisstation: keine DMO-Bursts (%lld, %lld)", det2.stats().dsbs, det2.stats().dnbs);
    }
    {
        // the voice signals give no system either
        size_t wrong = 0;
        for (auto& s : voiceSignals({}, 0.02f)) wrong += listen(s.iq).sysSet.size();
        CHECK(wrong == 0, "Sprech-Betriebsarten: kein TETRA, Tetrapol oder P25 (%zu)", wrong);
    }
    // pre-check of noise: below the share TETRA needs
    {
        Heard h = listen(noiseIq(3, 0.3f));
        float sh = 0;
        for (float v : h.share) sh += v;
        sh /= (float)h.share.size();
        printf("   Rauschen: Anteil im Kanal %.2f (Schwelle %.2f)\n", sh, VoiceAuto::kNoiseShare);
        CHECK(sh < VoiceAuto::kNoiseShare - 0.03f, "Rauschen liegt unter der Schwelle der Vorprüfung");
    }
}

static void sequence(const std::vector<std::string>& dmrFiles) {
    printf("Folge verschiedener Betriebsarten auf einem Kanal (je 2 s Pause):\n");
    std::vector<std::vector<double>> parts;
    std::vector<int> want;
    if (!dmrFiles.empty()) { parts.push_back(netid::dmrDev(dmrFiles[0])); want.push_back(VoiceAuto::Dmr); }
    parts.push_back(netid::m17Dev(rng)); want.push_back(VoiceAuto::M17);
    parts.push_back(nxdnDev(true)); want.push_back(VoiceAuto::Nxdn96);
    parts.push_back(dpmrDeviation(30, rng)); want.push_back(VoiceAuto::Dpmr);
    parts.push_back(netid::ysfDev(rng)); want.push_back(VoiceAuto::Ysf);
    parts.push_back(netid::dstarDev(rng)); want.push_back(VoiceAuto::Dstar);
    parts.push_back(nxdnDev(false)); want.push_back(VoiceAuto::Nxdn48);
    if (!dmrFiles.empty()) { parts.push_back(netid::dmrDev(dmrFiles[0])); want.push_back(VoiceAuto::Dmr); }
    parts.push_back(netid::m17Dev(rng)); want.push_back(VoiceAuto::M17);
    Heard h = listen(burstsIq(parts, 2.0, 0.02f));
    std::vector<int> got;
    for (int k : h.kinds) if (k >= 0 && (got.empty() || got.back() != k)) got.push_back(k);
    std::string a, b;
    for (int k : want) a += std::string(a.empty() ? "" : " ") + kKind[k];
    for (int k : got) b += std::string(b.empty() ? "" : " ") + kKind[k];
    printf("   gesendet: %s\n   erkannt:  %s\n", a.c_str(), b.c_str());
    CHECK(got == want, "jede Sendung erkannt, in ihrer Reihenfolge");
    // back to detecting between them
    int gaps = 0;
    for (size_t i = 1; i < h.kinds.size(); i++) gaps += h.kinds[i] < 0 && h.kinds[i - 1] >= 0;
    CHECK(gaps >= (int)want.size() - 1, "zwischen den Sendungen wieder auf Suche (%d mal)", gaps);
    // and right after one another, without a pause: the next mode takes over
    std::vector<std::vector<double>> joined = {netid::m17Dev(rng), netid::ysfDev(rng), nxdnDev(true)};
    Heard j = listen(burstsIq(joined, 0.0, 0.02f));
    std::vector<int> g2;
    for (int k : j.kinds) if (k >= 0 && (g2.empty() || g2.back() != k)) g2.push_back(k);
    CHECK((g2 == std::vector<int>{VoiceAuto::M17, VoiceAuto::Ysf, VoiceAuto::Nxdn96}), "ohne Pause: M17, YSF, NXDN96 nacheinander (%zu Wechsel)", g2.size());
}

static void nxdnOnly(const std::vector<std::string>& dmrFiles) {
    printf("Nur NXDN (Wahl „NXDN“, Rate erkannt):\n");
    const unsigned mask = 1u << VoiceAuto::Nxdn48 | 1u << VoiceAuto::Nxdn96;
    Heard a = listen(fmIq(nxdnDev(false), 0, 0.02f, rng), mask);
    Heard b = listen(fmIq(nxdnDev(true), 0, 0.02f, rng), mask);
    CHECK(a.kindSet == std::set<int>{VoiceAuto::Nxdn48}, "NXDN48 erkannt (%s)", names(a.kindSet, kKind).c_str());
    CHECK(b.kindSet == std::set<int>{VoiceAuto::Nxdn96}, "NXDN96 erkannt (%s)", names(b.kindSet, kKind).c_str());
    if (!dmrFiles.empty()) {
        Heard c = listen(fmIq(netid::dmrDev(dmrFiles[0]), 0, 0.02f, rng), mask);
        CHECK(c.kindSet.empty() && c.events[VoiceAuto::Dmr] == 0, "DMR mit „NXDN“: nichts (%s)", names(c.kindSet, kKind).c_str());
    }
    Heard t = listen(tmoIq(3, 0.02f), mask);
    CHECK(t.sysSet.empty(), "ohne Auto keine Netzerkennung");
}

// detection rate (share of runs that found the mode) over the noise, with the narrow modes' own
// filter and with the plain 12.5 kHz discriminator
static void narrowFilter() {
    printf("6,25-kHz-Betriebsarten: eigenes 8-kHz-Filter gegen den 12,5-kHz-Kanal (erkannt in 5 Läufen)\n");
    printf("   Rauschen  SNR(12,5k)   dPMR eigen/12,5   NXDN48 eigen/12,5   D-STAR eigen/12,5\n");
    int gainTotal = 0, lossTotal = 0;
    for (float noise : {0.70f, 0.80f, 0.90f, 1.00f}) {
        const double snr = 10 * log10(0.25 / (2.0 * noise * noise * 12500 / kFs));
        printf("   %.2f      %5.1f dB  ", noise, snr);
        for (int k : {VoiceAuto::Dpmr, VoiceAuto::Nxdn48, VoiceAuto::Dstar}) {
            int own = 0, wide = 0;
            for (int r = 0; r < 5; r++) {
                std::vector<double> dev = k == VoiceAuto::Dpmr ? dpmrDeviation(12, rng) : k == VoiceAuto::Nxdn48 ? nxdnDev(false) : netid::dstarDev(rng);
                auto iq = fmIq(dev, 0, noise, rng);
                own += listen(iq, kAll, true).kindSet.count(k) > 0;
                wide += listen(iq, kAll, false).kindSet.count(k) > 0;
            }
            gainTotal += own > wide;
            lossTotal += own < wide;
            printf("       %d/%d          ", own, wide);
        }
        printf("\n");
    }
    CHECK(gainTotal >= lossTotal, "das eigene Filter erkennt mindestens so oft (besser %d, schlechter %d)", gainTotal, lossTotal);
}

static void cost(const std::vector<std::string>& dmrFiles) {
    printf("Rechenzeit je Sekunde Signal (Empfänger + Decoder):\n");
    auto noise = noiseIq(20, 0.3f);
    auto time = [&](const std::vector<uint8_t>& iq, const std::function<void(AnalogRx&)>& setup, VoiceAuto* va) {
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(kOff);
        rx.setDemod(Demod::NFM, 12500);
        rx.setSquelch(-200.f);
        DstarDecoder ds; YsfDecoder ys; M17Decoder m17; TetraDecoder te; TetrapolDecoder tp; P25Decoder p25;
        if (va) {
            VoiceAuto::Decoders d;
            d.dmr = &rx.dmr; d.dpmr = &rx.dpmr; d.nxdn48 = &rx.nxdn; d.nxdn96 = &rx.nxdnHi;
            d.dstar = &ds; d.ysf = &ys; d.m17 = &m17; d.tetra = &te; d.tetrapol = &tp; d.p25 = &p25;
            va->start(kAuto, d);
            rx.setVoiceAuto([&](const cf* pre, const cf* chan, const float* disc, size_t n, int hz) { va->feed(pre, chan, disc, n, hz); },
                            [&](int k) { return va->plays(k); });
        }
        setup(rx);
        auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < iq.size(); i += 16384) {
            rx.onSamples(iq.data() + i, std::min<size_t>(16384, iq.size() - i));
            rx.dmr.poll(); rx.dpmr.poll(); rx.nxdn.poll(); rx.nxdnHi.poll(); ds.poll(); ys.poll(); m17.poll();
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return s * 1000 / ((double)iq.size() / 2 / kFs);
    };
    const double fm = time(noise, [](AnalogRx&) {}, nullptr);
    const double one = time(noise, [](AnalogRx& rx) { rx.setDmrDecoder(true); }, nullptr);
    VoiceAuto va;
    const double detect = time(noise, [](AnalogRx&) {}, &va);
    double locked = -1;
    if (!dmrFiles.empty()) {
        auto d = netid::dmrDev(dmrFiles[0]);
        std::vector<double> longer;
        for (int r = 0; r < 4; r++) longer.insert(longer.end(), d.begin(), d.end());
        auto iq = fmIq(longer, 0, 0.02f, rng);
        const double dmrOnly = time(iq, [](AnalogRx& rx) { rx.setDmrDecoder(true); }, nullptr);
        VoiceAuto vb;
        locked = time(iq, [](AnalogRx&) {}, &vb);
        printf("   DMR-Signal: DMR allein %.1f ms/s, Auto (DMR gefunden) %.1f ms/s\n", dmrOnly, locked);
        CHECK(locked < dmrOnly * 1.6 + 2, "gefunden kostet Auto kaum mehr als der eine Decoder");
    }
    printf("   Rauschen: nur NFM %.1f ms/s, DMR allein %.1f ms/s, Auto suchend (7 Decoder, Vorprüfung) %.1f ms/s\n", fm, one, detect);
    CHECK(detect < 1000 * 0.25, "suchend unter einem Viertel der Echtzeit auf diesem Rechner");
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::vector<std::string> dmrFiles;
    for (int i = 1; i < argc; i++) dmrFiles.push_back(argv[i]);
    eachModeAlone(dmrFiles);
    dvSpeech(dmrFiles);
    nothing();
    networks();
    sequence(dmrFiles);
    nxdnOnly(dmrFiles);
    narrowFilter();
    cost(dmrFiles);
    printf(fails ? "VOICEAUTO TEST FAILED (%d)\n" : "voiceauto: all checks passed\n", fails);
    return fails ? 1 : 0;
}
