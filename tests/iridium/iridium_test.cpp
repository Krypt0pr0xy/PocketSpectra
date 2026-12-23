// SPDX-License-Identifier: GPL-2.0-or-later
// Host test of the Iridium recogniser (iridium.h) with the test transmitters of iridium_tx.h.
// "t full": the sensitivity table with more bursts and an hour of noise (the false-recognition rate).
// "t quick": every part once and short, for the build with the sanitizers (about five times slower):
// two rows of the sensitivity table, the other signals for 5 s each, 10 s of noise, no timing tables.
// The tables in full are run by the plain build.
#include "iridium.h"
#include "iridium_tx.h"
#include <chrono>
#include <cmath>
#include <complex>
#include <random>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

using irtx::Burst;
using irtx::Scene;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("  FEHLER %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

struct Run {
    IridiumRx::Stats st;
    std::vector<IridiumRx::Burst> bursts;
    double recognisedS = 0;  // time the recogniser said "recognised"
};

static Run run(Scene& sc, double seconds, bool u8 = false) {
    IridiumRx rx;
    rx.keepBursts(true);
    Run r;
    const size_t chunk = 8192;  // the engine's 16 KiB blocks
    std::vector<cf> x;
    std::vector<uint8_t> b(2 * chunk);
    const long long total = (long long)(seconds * irtx::kRate);
    for (long long t = 0; t < total; t += (long long)chunk) {
        sc.block(t, chunk, x);
        if (u8) {
            for (size_t i = 0; i < chunk; i++) {
                b[2 * i] = (uint8_t)std::max(0.f, std::min(255.f, std::round(x[i].real() * 128 + 127.4f)));
                b[2 * i + 1] = (uint8_t)std::max(0.f, std::min(255.f, std::round(x[i].imag() * 128 + 127.4f)));
            }
            rx.onSamples(b.data(), b.size());
        } else {
            rx.process(x.data(), chunk);
        }
        if (rx.stats().recognised) r.recognisedS += chunk / irtx::kRate;
        for (auto& v : rx.takeBursts()) r.bursts.push_back(v);
    }
    r.st = rx.stats();
    return r;
}

// the shaped burst the recogniser found for a transmitted one, or null
static const IridiumRx::Burst* found(const Run& r, const Burst& tx) {
    const double hz = IridiumRx::kCenterHz + tx.offHz;
    for (const auto& b : r.bursts)
        if (b.shaped && std::fabs(b.startMs - tx.startS * 1000) <= 1.0 && std::fabs(b.hz - hz) <= 12000) return &b;
    return nullptr;
}

// Iridium traffic: a simplex burst on [chSimplex] in a share [p] of the 90 ms frames (at the frame
// start), a duplex downlink burst (8.28 ms, 16 symbols preamble) on [chDuplex] 50.2 ms later in a share
// [pd]; [doppler] moves both; [jitterMs] moves each start at random by up to that much
static void traffic(Scene& sc, double seconds, double snr, double p, double pd, int chSimplex = 247, int chDuplex = 204, double doppler = 0,
                    double jitterMs = 0, uint32_t seed = 1, double t0 = 0.3, double frameMs = 90.0) {
    uint32_t s = seed * 7919 + 1;
    for (int k = 0; t0 + (k + 1) * frameMs / 1000 < seconds; k++) {
        const double f0 = t0 + k * frameMs / 1000;
        auto jit = [&] { return jitterMs ? ((irtx::xs(s) % 2001) / 1000.0 - 1) * jitterMs / 1000 : 0.0; };
        if ((irtx::xs(s) % 1000) < p * 1000) {
            Burst b;
            b.startS = f0 + jit();
            b.offHz = irtx::channelOff(chSimplex) + doppler;
            b.lengthS = 0.02032;
            b.preSymbols = 64;
            b.snrDb = snr;
            b.seed = irtx::xs(s);
            sc.add(b);
        }
        if ((irtx::xs(s) % 1000) < pd * 1000) {
            Burst b;
            b.startS = f0 + 0.0502 + jit();
            b.offHz = irtx::channelOff(chDuplex) + doppler;
            b.lengthS = 0.00828;
            b.preSymbols = 16;
            b.snrDb = snr;
            b.seed = irtx::xs(s);
            sc.add(b);
        }
    }
}

static void cleanTraffic() {
    printf("Iridium-Verkehr bei 20 dB (Ringruf-Kanal 1626,2708 MHz und ein Duplexkanal 1624,4792 MHz, 30 s)\n");
    Scene sc;
    traffic(sc, 30, 20, 0.3, 0.3);
    Run r = run(sc, 30);
    int n = 0, ok = 0, lenOk = 0, preOk = 0, snrOk = 0;
    double wMin = 1e9, wMax = 0, fErr = 0;
    for (const Burst& tx : sc.bursts()) {
        n++;
        const IridiumRx::Burst* b = found(r, tx);
        if (!b && getenv("IRIDIUM_DEBUG")) {
            printf("    nicht gefunden: %.2f ms %.4f MHz %.2f ms\n", tx.startS * 1000, (IridiumRx::kCenterHz + tx.offHz) / 1e6, tx.lengthS * 1000);
            for (const auto& c : r.bursts)
                if (std::fabs(c.startMs - tx.startS * 1000) < 30) printf("      %.2f ms %.4f MHz %.2f ms %.1f kHz %.1f dB Form %d Träger %d\n", c.startMs, c.hz / 1e6, c.lengthMs, c.widthHz / 1000, c.snrDb, c.shaped, c.preamble);
        }
        if (!b) continue;
        ok++;
        if (std::fabs(b->lengthMs - tx.lengthS * 1000) <= 0.7) lenOk++;
        if (b->preamble) preOk++;
        if (std::fabs(b->snrDb - tx.snrDb) <= 2.5) snrOk++;
        wMin = std::min(wMin, b->widthHz);
        wMax = std::max(wMax, b->widthHz);
        fErr = std::max(fErr, std::fabs(b->hz - IridiumRx::kCenterHz - tx.offHz));
    }
    printf("  %d von %d Bursts gefunden, Länge ±0,7 ms %d, mit Träger am Anfang %d, SNR ±2,5 dB %d; Breite %.1f–%.1f kHz, Mitte ±%.1f kHz\n", ok, n, lenOk,
           preOk, snrOk, wMin / 1000, wMax / 1000, fErr / 1000);
    printf("  Zähler: %lld Bursts, %lld im Raster, %lld andere, %.2f/s, %d Kanäle, Rastertreue %.2f, Ablage %.0f Hz, Raster der Rahmen %.2f, SNR %.1f dB\n",
           r.st.bursts, r.st.onGrid, r.st.other, r.st.perSecond, r.st.channels, r.st.rasterFit, r.st.rasterOffsetHz, r.st.gridFit, r.st.snrDb);
    if (getenv("IRIDIUM_DEBUG_ALL"))
        for (const auto& b : r.bursts)
            if (b.lengthMs >= 1.5) printf("    %9.2f ms %9.4f MHz %5.2f ms %4.1f kHz %5.1f dB %d %d\n", b.startMs, b.hz / 1e6, b.lengthMs, b.widthHz / 1000, b.snrDb, b.shaped, b.preamble);
    CHECK(ok >= n * 99 / 100, "fast alle Bursts gefunden");
    CHECK(lenOk == ok && preOk == ok && snrOk == ok, "Länge, Träger, SNR");
    CHECK(r.st.bursts <= n && r.st.bursts >= ok, "jeder Burst höchstens einmal gezählt (%lld/%d)", r.st.bursts, n);
    CHECK(r.st.other <= n / 100, "kaum andere Bursts");
    CHECK(r.st.recognised, "erkannt");
    CHECK(r.st.channels == 2, "zwei Kanäle");
    CHECK(r.st.gridFit > 0.95f, "Rahmenraster");
    CHECK(r.st.rasterFit > 0.95f && std::fabs(r.st.rasterOffsetHz) < 2000, "Kanalraster");
    CHECK(fErr < 3000 && wMin >= 20000 && wMax <= 45000, "Mitte und Breite");
}

static void dopplerAndU8() {
    printf("Doppler +31 kHz (ein Satellit), Eingabe als u8 wie vom Stick\n");
    Scene sc;
    traffic(sc, 20, 15, 0.3, 0.3, 249, 205, 31000);
    Run r = run(sc, 20, true);
    int n = 0, ok = 0;
    for (const Burst& tx : sc.bursts()) { n++; if (found(r, tx)) ok++; }
    // +31 kHz is -10.7 kHz from the next raster position
    const double expect = 31000 - IridiumRx::kRasterHz;
    printf("  %d von %d gefunden, %d Kanäle, Rastertreue %.2f, Ablage %.1f kHz (erwartet %.1f), erkannt %d\n", ok, n, r.st.channels, r.st.rasterFit,
           r.st.rasterOffsetHz / 1000, expect / 1000, r.st.recognised);
    CHECK(ok >= n * 98 / 100 && r.st.recognised && r.st.channels == 2, "Doppler");
    CHECK(r.st.rasterFit > 0.95f && std::fabs(r.st.rasterOffsetHz - expect) < 2000, "Ablage vom Raster");
}

// two satellites in view, each with its own Doppler: two offset rasters, the channels after each
static void twoSatellites() {
    printf("Zwei Satelliten: Doppler +31 kHz (Kanäle 247, 205) und -20 kHz (Kanäle 249, 204)\n");
    Scene sc(0.05, 61);
    traffic(sc, 30, 15, 0.25, 0.25, 247, 205, 31000, 0, 3);
    traffic(sc, 30, 15, 0.25, 0.25, 249, 204, -20000, 0, 4, 0.3 + 0.0071);  // the other satellite's frame 7.1 ms later
    Run r = run(sc, 30);
    const double e1 = 31000 - IridiumRx::kRasterHz, e2 = -20000;
    const bool both = (std::fabs(r.st.rasterOffsetHz - e1) < 2000 && std::fabs(r.st.rasterOffset2Hz - e2) < 2000) ||
                      (std::fabs(r.st.rasterOffsetHz - e2) < 2000 && std::fabs(r.st.rasterOffset2Hz - e1) < 2000);
    printf("  %lld Bursts, %d Kanäle, Raster %.2f, Ablagen %.1f und %.1f kHz (erwartet %.1f und %.1f), im Rahmen %.2f, erkannt %d\n", r.st.bursts,
           r.st.channels, r.st.rasterFit, r.st.rasterOffsetHz / 1000, r.st.rasterOffset2Hz / 1000, e1 / 1000, e2 / 1000, r.st.gridFit, r.st.recognised);
    CHECK(r.st.recognised && r.st.channels == 4, "zwei Satelliten: erkannt, vier Kanäle");
    CHECK(r.st.rasterFit > 0.95f && both, "zwei Ablagen");
}

// short bursts with the simplex preamble (64 symbols, 2.56 ms): the width comes from the body
static void shortBursts() {
    printf("Kurze Bursts mit langer Präambel (64 Symbole = 2,56 ms), 20 dB, je 60 Bursts\n");
    for (double len : {3.0, 4.0, 5.0, 6.5, 8.3, 20.3}) {
        Scene sc(0.05, 71);
        for (int k = 0; k < 60; k++) {
            Burst b;
            b.startS = 0.3 + k * 0.18;
            b.offHz = irtx::channelOff(247);
            b.lengthS = len / 1000;
            b.preSymbols = 64;
            b.snrDb = 20;
            b.seed = 100 + k;
            sc.add(b);
        }
        Run r = run(sc, 11.5);
        int ok = 0;
        double wMin = 1e9, wMax = 0;
        for (const Burst& tx : sc.bursts())
            if (const IridiumRx::Burst* b = found(r, tx)) { ok++; wMin = std::min(wMin, b->widthHz); wMax = std::max(wMax, b->widthHz); }
        printf("  %4.1f ms: %2d von 60 in Iridium-Form, Breite %.1f–%.1f kHz, erkannt %d\n", len, ok, ok ? wMin / 1000 : 0, ok ? wMax / 1000 : 0, r.st.recognised);
        if (len >= 3.0) CHECK(ok >= 57, "%.1f ms mit langer Präambel: %d/60", len, ok);
    }
}

// Traffic of the form measured on a stick (timing and shape only), satellite overhead: three of the
// simplex channels (1626.1458, 1626.3125, 1626.4792 MHz), each with a 20.32 ms burst at the start of
// every third frame now and then. Low satellites: one channel with a burst every 48 frames (4.32 s),
// two more alternating 23 and 25 frames apart, two of the three on a second satellite (frame 7.1 ms
// later), 3-6 dB (about two in three found), so a burst's next partner on the channel is 2-4 s
// away. All with the 64-symbol carrier preamble, one in seven 7.7 ms long, the body more peaked at
// the carrier than random data (3-bin share up to 0.7, as on the most peaked channel measured), the
// offset from -10 kHz on falling by 78 Hz/s (one satellite's Doppler and the stick's ppm).
static void measuredTraffic() {
    printf("Verkehr wie am Stick gemessen (Simplex-Kanäle, Ablage ab -10 kHz mit -78 Hz/s)\n");
    for (int strong = 0; strong < 2; strong++) {
        Scene sc(0.05, 81 + strong);
        uint32_t s = 900 + strong;
        const double secs = 90, t0 = 0.3;
        const int ch[3] = {244, 248, 252};
        const int first[3] = {0, 7, 30};  // low satellites: each channel's first frame
        for (int k = 0; t0 + (k + 1) * 0.09 < secs; k++) {
            const double t = t0 + k * 0.09;
            for (int c = 0; c < 3; c++) {
                if (strong && (k % 3 != c || (irtx::xs(s) % 1000) >= 150)) continue;
                if (!strong) {
                    const int j = k - first[c];
                    if (j < 0 || (c == 0 ? j % 48 != 0 : (j % 48 != 0 && j % 48 != 23))) continue;
                }
                // low satellites: channels 1626.1458 and 1626.4792 MHz on a second one, its frame 7.1 ms later
                const bool other = !strong && c != 1;
                Burst b;
                b.startS = t + (other ? 0.0071 : 0);
                b.offHz = irtx::channelOff(ch[c]) + (other ? -20000 : -10000 - 78 * t);
                b.lengthS = (irtx::xs(s) % 7) ? 0.02032 : 0.0077;
                b.preSymbols = 64;
                b.holdShare = 0.3;
                b.snrDb = strong ? 12 + (irtx::xs(s) % 900) / 100.0 : 3 + (irtx::xs(s) % 300) / 100.0;
                b.seed = irtx::xs(s);
                sc.add(b);
            }
        }
        IridiumRx rx;
        rx.keepBursts(true);
        std::vector<cf> x;
        std::vector<IridiumRx::Burst> got;
        int marks = 0, recognisedMarks = 0;
        for (long long i = 0, n = 0; i < (long long)(secs * irtx::kRate); i += 8192, n++) {
            sc.block(i, 8192, x);
            rx.process(x.data(), 8192);
            for (auto& v : rx.takeBursts()) got.push_back(v);
            // once a second after the first 30 s
            if (i >= 30 * irtx::kRate && n % 293 == 0) { marks++; if (rx.stats().recognised) recognisedMarks++; }
        }
        Run r;
        r.bursts = got;
        int tx = 0, ok = 0, lenOk = 0;
        double wMin = 1e9, wMax = 0;
        for (const Burst& b : sc.bursts()) {
            tx++;
            const IridiumRx::Burst* f = found(r, b);
            if (!f) continue;
            ok++;
            if (std::fabs(f->lengthMs - b.lengthS * 1000) <= 0.7) lenOk++;
            wMin = std::min(wMin, f->widthHz);
            wMax = std::max(wMax, f->widthHz);
        }
        const IridiumRx::Stats st = rx.stats();
        printf("  %s: %d von %d in Iridium-Form, Länge ±0,7 ms %d, Breite %.1f–%.1f kHz, %.2f/s, im Rahmen %lld von %lld, erkannt in %d von %d s\n",
               strong ? "Satellit hoch, 12–21 dB" : "Satelliten tief, 3–6 dB", ok, tx, lenOk, wMin / 1000, wMax / 1000, st.perSecond, st.onGrid, st.bursts, recognisedMarks, marks);
        if (strong) {
            CHECK(ok >= tx * 95 / 100 && lenOk >= ok * 95 / 100, "gemessene Form, stark: %d/%d", ok, tx);
            CHECK(recognisedMarks == marks, "stark immer erkannt");
        } else {
            CHECK(ok >= tx * 40 / 100, "gemessene Form, schwach: %d/%d", ok, tx);
            CHECK(recognisedMarks >= marks * 9 / 10, "schwach, dünn: erkannt in %d von %d s", recognisedMarks, marks);
            CHECK(st.onGrid >= st.bursts * 8 / 10, "schwach, dünn: im Rahmen %lld von %lld", st.onGrid, st.bursts);
        }
    }
}

static void sensitivity(bool full, bool quick) {
    printf("Empfindlichkeit (SNR in 41,667 kHz; Bursts gefunden; erkannt nach 30 s bei einem Burst je Sekunde im Raster)\n");
    printf("   SNR   Simplex 20,3 ms   Duplex 8,3 ms   SNR gemessen   erkannt\n");
    const double secs = full ? 60 : quick ? 10 : 20;
    for (int snr = 0; snr <= 14; snr += 2) {
        if (quick && snr != 8 && snr != 14) continue;
        Scene sc(0.05, 100 + snr);
        traffic(sc, secs, snr, 0.25, 0.25, 247, 204, 0, 0, 10 + snr);
        Run r = run(sc, secs);
        int ns = 0, os = 0, nd = 0, od = 0;
        double sm = 0;
        for (const Burst& tx : sc.bursts()) {
            const IridiumRx::Burst* b = found(r, tx);
            if (tx.lengthS > 0.01) { ns++; if (b) os++; } else { nd++; if (b) od++; }
            if (b) sm += b->snrDb;
        }
        // sparse: one simplex burst a second, at a whole number of frames
        Scene sp(0.05, 200 + snr);
        traffic(sp, 30, snr, 1.0 / 11, 0, 247, 204, 0, 0, 20 + snr);
        Run q = run(sp, 30);
        printf("  %3d dB     %3d %%          %3d %%         %5.1f dB        %s\n", snr, ns ? 100 * os / ns : 0, nd ? 100 * od / nd : 0,
               (os + od) ? sm / (os + od) : NAN, q.st.recognised ? "ja" : "nein");
        if (snr >= 8) CHECK(os >= ns * 95 / 100, "Simplex bei %d dB: %d/%d", snr, os, ns);
        if (snr >= 8) CHECK(od >= nd * 95 / 100, "Duplex bei %d dB: %d/%d", snr, od, nd);
        if (snr >= 4) CHECK(q.st.recognised, "dünner Verkehr bei %d dB erkannt", snr);
    }
}

static void timing() {
    printf("Zeittoleranz: Burstanfänge zufällig verschoben\n");
    for (double j : {0.3, 0.6, 2.0, 5.0}) {
        Scene sc(0.05, 31);
        traffic(sc, 30, 15, 0.3, 0.3, 247, 204, 0, j);
        Run r = run(sc, 30);
        printf("  ±%.1f ms: %lld Bursts, %lld im Rahmenraster (%.0f %%), erkannt %s\n", j, r.st.bursts, r.st.onGrid, 100.0 * r.st.onGrid / std::max(1LL, r.st.bursts),
               r.st.recognised ? "ja" : "nein");
        if (j <= 0.6) CHECK(r.st.onGrid >= r.st.bursts * 95 / 100 && r.st.recognised, "±%.1f ms im Raster", j);
        if (j >= 5) CHECK(r.st.onGrid < r.st.bursts * 85 / 100, "±%.1f ms weniger im Raster", j);
    }
    // the stick's clock 100 ppm off: the frame looks 90.009 ms long
    Scene sc(0.05, 32);
    traffic(sc, 30, 15, 0.3, 0.3, 247, 204, 0, 0, 5, 0.3, 90.009);
    Run r = run(sc, 30);
    printf("  Takt +100 ppm: %lld Bursts, %lld im Raster, erkannt %s\n", r.st.bursts, r.st.onGrid, r.st.recognised ? "ja" : "nein");
    CHECK(r.st.onGrid == r.st.bursts && r.st.recognised, "100 ppm");
}

// Iridium-shaped bursts at random times: shaped, but not on the frame grid
static void randomTimes() {
    printf("Bursts in Iridium-Form zu zufälligen Zeiten (2 je Sekunde, 120 s)\n");
    Scene sc(0.05, 41);
    uint32_t s = 77;
    double t = 0.2;
    while (t < 119.9) {
        Burst b;
        b.startS = t;
        b.offHz = irtx::channelOff(240 + (int)(irtx::xs(s) % 12));
        b.lengthS = (irtx::xs(s) & 1) ? 0.02032 : 0.00828;
        b.snrDb = 15;
        b.seed = irtx::xs(s);
        sc.add(b);
        t += 0.03 - 0.5 * std::log((irtx::xs(s) + 1.0) / 4294967297.0);  // exponential, mean 0.5 s
    }
    Run r = run(sc, 120);
    printf("  %zu gesendet, %lld gezählt, %lld zufällig im Raster (%.1f %%), Zeit erkannt %.1f s\n", sc.bursts().size(), r.st.bursts, r.st.onGrid,
           100.0 * r.st.onGrid / std::max(1LL, r.st.bursts), r.recognisedS);
    CHECK(r.st.onGrid * 10 < r.st.bursts, "selten zufällig im Raster");
}

static void others(double noiseSeconds, double each = 60) {
    printf("Keine Erkennung auf anderen Signalen (je %.0f s, 20 dB) und auf Rauschen (%.0f s)\n", each, noiseSeconds);
    struct Case { const char* name; std::vector<Burst> b; double secs; };
    std::vector<Case> cases;
    auto periodic = [](irtx::Kind k, double off, double len, double period, double secs, double snr, double phase = 0.1) {
        std::vector<Burst> v;
        for (double t = phase; t + len < secs; t += period) {
            Burst b;
            b.kind = k; b.startS = t; b.offHz = off; b.lengthS = len; b.snrDb = snr; b.preSymbols = 0; b.seed = (uint32_t)(t * 1000) + 1;
            v.push_back(b);
        }
        return v;
    };
    {   // TETRA uplink in one slot of two carriers (14.17 ms every 56.67 ms) and a continuous downlink
        auto v = periodic(irtx::TETRA, -300000, 0.01417, 0.17 / 3, each, 20);
        auto w = periodic(irtx::TETRA, 200000, 0.01417, 0.17 / 3, each, 20, 0.12);
        v.insert(v.end(), w.begin(), w.end());
        Burst d; d.kind = irtx::TETRA; d.startS = 0.05; d.lengthS = each - 0.1; d.offHz = 600000; d.snrDb = 20; d.preSymbols = 0;
        v.push_back(d);
        cases.push_back({"TETRA", v, each});
    }
    cases.push_back({"DMR (27,5 ms alle 60 ms)", periodic(irtx::DMR, 150000, 0.0275, 0.060, each, 25), each});
    cases.push_back({"GSM-artig (0,577 ms alle 4,615 ms, 200 kHz)", periodic(irtx::GSM, -500000, 0.000577, 0.004615, each, 20), each});
    cases.push_back({"Pager (FSK ±4,5 kHz, 1 s alle 3 s)", periodic(irtx::PAGER, 400000, 1.0, 3.0, each, 25), each});
    cases.push_back({"Träger 20 ms alle 90 ms", periodic(irtx::CARRIER, irtx::channelOff(247), 0.02032, 0.090, each, 25), each});
    {
        Burst c; c.kind = irtx::CARRIER; c.startS = 0.05; c.lengthS = each - 0.1; c.offHz = 333000; c.snrDb = 30; c.preSymbols = 0;
        cases.push_back({"Dauerträger", {c}, each});
    }
    cases.push_back({"Rauschen", {}, noiseSeconds});
    for (const Case& c : cases) {
        Scene sc(0.05, 51);
        for (const Burst& b : c.b) sc.add(b);
        Run r = run(sc, c.secs);
        printf("  %-45s %lld in Iridium-Form, %lld im Raster, %lld andere, erkannt %.1f s\n", c.name, r.st.bursts, r.st.onGrid, r.st.other, r.recognisedS);
        CHECK(r.recognisedS == 0, "%s nicht erkannt", c.name);
        if (!strcmp(c.name, "Rauschen")) {
            const double perHour = r.st.bursts * 3600.0 / c.secs;
            printf("    Rauschen: %.1f Bursts in Iridium-Form je Stunde; Fehlerkennung braucht %d davon im Rahmenraster in %d s\n", perHour,
                   IridiumRx::kMinOnGrid, IridiumRx::kRecentMs / 1000);
        }
    }
}

static void stallAndRecord() {
    printf("Ohne Abtastwerte nicht mehr erkannt; Datensatz für die App\n");
    Scene sc;
    traffic(sc, 10, 20, 0.5, 0, 247);
    IridiumRx rx;
    std::vector<cf> x;
    for (long long t = 0; t < (long long)(10 * irtx::kRate); t += 8192) { sc.block(t, 8192, x); rx.process(x.data(), 8192); }
    CHECK(rx.stats().recognised, "erkannt");
    const std::string rec = IridiumRx::record(rx.stats());
    int fields = 1;
    for (char c : rec) if (c == 0x1f) fields++;
    CHECK(fields == 15, "15 Felder (%d)", fields);
    std::this_thread::sleep_for(std::chrono::milliseconds(IridiumRx::kStallMs + 200));
    CHECK(!rx.stats().recognised, "nach 1 s ohne Abtastwerte nicht erkannt");
    const std::string empty = IridiumRx::record(IridiumRx::Stats());
    CHECK(empty == "0\x1f" "0\x1f" "0\x1f" "0\x1f" "0.000\x1f" "0\x1f-\x1f-\x1f-\x1f-\x1f-\x1f-\x1f-\x1f-\x1f-", "leerer Datensatz: %s", empty.c_str());
    rx.reset();
    CHECK(rx.stats().bursts == 0, "reset");
}

// The raster grouping against the plain form of its rule (every centre compared with every other),
// and its cost: with a good antenna it runs for well over a thousand bursts after nearly every block.
static void rasterReference(const std::vector<double>& hz, IridiumRx::Stats& st) {
    const double R = IridiumRx::kRasterHz, tol = IridiumRx::kRasterTolHz;
    const int n = (int)hz.size();
    std::vector<double> ph(n);
    for (int i = 0; i < n; i++) ph[i] = std::fmod(std::fmod(hz[i] - IridiumRx::kRasterBaseHz, R) + R, R);
    auto dist = [&](double a, double b) { const double d = std::fabs(a - b); return std::min(d, R - d); };
    std::vector<char> used(n, 0);
    double off[2] = {NAN, NAN};
    int groups = 0, grouped = 0;
    for (int g = 0; g < 2; g++) {
        int best = -1, bestN = 0;
        for (int i = 0; i < n; i++) {
            if (used[i]) continue;
            int c = 0;
            for (int j = 0; j < n; j++) if (!used[j] && dist(ph[i], ph[j]) <= tol) c++;
            if (c > bestN) { bestN = c; best = i; }
        }
        if (bestN < 2) break;
        std::complex<double> sum(0, 0);
        for (int j = 0; j < n; j++) if (!used[j] && dist(ph[best], ph[j]) <= tol) sum += std::polar(1.0, 2 * M_PI * ph[j] / R);
        const double o = std::arg(sum) / (2 * M_PI) * R, po = std::fmod(o + R, R);
        for (int j = 0; j < n; j++) if (!used[j] && dist(po, ph[j]) <= tol) { used[j] = 1; grouped++; }
        off[groups++] = o;
    }
    st.rasterFit = n >= 2 ? (float)grouped / (float)n : NAN;
    st.rasterOffsetHz = groups > 0 ? (float)off[0] : NAN;
    st.rasterOffset2Hz = groups > 1 ? (float)off[1] : NAN;
}

static void rasterGrouping() {
    printf("Kanalraster: Gruppen wie beim Vergleich aller Paare, Rechenzeit\n");
    std::mt19937 rng(11);
    auto scene = [&](int n, double off1, double off2, double share2, double sigma, double stray) {
        std::vector<double> hz(n);
        std::normal_distribution<double> nd(0, sigma);
        std::uniform_real_distribution<double> u(0, 1);
        for (auto& v : hz) {
            const int ch = (int)(u(rng) * 240);
            const double x = u(rng);
            v = IridiumRx::kRasterBaseHz + ch * IridiumRx::kRasterHz + (x < stray ? u(rng) * IridiumRx::kRasterHz : (x < stray + share2 ? off2 : off1) + nd(rng));
        }
        return hz;
    };
    auto same = [](float a, float b) { return (std::isnan(a) && std::isnan(b)) || a == b; };
    int cases = 0, equal = 0;
    for (int n : {0, 1, 2, 3, 10, 100, 700, 1800})
        for (double off1 : {0.0, 9000.0, -20000.0, 20700.0})        // 20.7 kHz: the group lies across the raster's wrap
            for (double share2 : {0.0, 0.4})
                for (double stray : {0.0, 0.3, 1.0}) {
                    const std::vector<double> hz = scene(n, off1, off1 + 14000, share2, 1200, stray);
                    IridiumRx::Stats a, b;
                    IridiumRx::rasterOf(hz, a);
                    rasterReference(hz, b);
                    cases++;
                    if (same(a.rasterFit, b.rasterFit) && same(a.rasterOffsetHz, b.rasterOffsetHz) && same(a.rasterOffset2Hz, b.rasterOffset2Hz)) equal++;
                }
    CHECK(equal == cases, "Gruppen gleich in %d von %d Fällen", equal, cases);
    // the cost grows about with the number of bursts, not with its square: 8 times the bursts take
    // far less than 64 times as long (best of several runs each)
    auto cost = [&](int n) {
        const std::vector<double> hz = scene(n, 9000, 23000, 0.4, 1200, 0.2);
        double best = 1e9;
        for (int k = 0; k < 20; k++) {
            IridiumRx::Stats s;
            const auto t0 = std::chrono::steady_clock::now();
            IridiumRx::rasterOf(hz, s);
            best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        }
        return best;
    };
    const double t1 = cost(2000), t8 = cost(16000);
    printf("  2000 Bursts %.3f ms, 16000 Bursts %.3f ms (Faktor %.1f)\n", t1 * 1e3, t8 * 1e3, t8 / t1);
    CHECK(t8 < 24 * t1, "Rechenzeit wächst nicht mit dem Quadrat: Faktor %.1f bei 8-facher Zahl", t8 / t1);
}

int main(int argc, char** argv) {
    const bool full = argc > 1 && !strcmp(argv[1], "full"), quick = argc > 1 && !strcmp(argv[1], "quick");
    cleanTraffic();
    dopplerAndU8();
    twoSatellites();
    shortBursts();
    measuredTraffic();
    if (!quick) { timing(); randomTimes(); }
    sensitivity(full, quick);
    if (quick) others(10, 5);
    else others(full ? 3600 : 120);
    stallAndRecord();
    rasterGrouping();
    printf(fails ? "iridium: %d FEHLER\n" : "iridium: alles gut\n", fails);
    return fails ? 1 : 0;
}
