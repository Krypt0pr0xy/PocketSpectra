// SPDX-License-Identifier: GPL-2.0-or-later
// Host test of the LoRa receiver (app/src/main/cpp/lora.cpp) with the test transmitter lora_tx.h:
// every spreading factor, bandwidth and coding rate, lengths, sync words, crystal errors, several
// networks at once, u8 input, wrong CRC, sensitivity, noise and other signals.
// Usage: t [quick | full]: 20 packets per sensitivity cell and 60 s of noise, quick 5 and 10 s, full 100 and 10 min
#include "lora.h"
#include "lora_tx.h"
#include <chrono>
#include <cstdio>
#include <cstring>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("   FEHLER %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

using ltx::cf;
using ltx::Bytes;
using ltx::Tx;

static Bytes randomData(size_t n, std::mt19937& r) { Bytes b(n); for (uint8_t& v : b) v = (uint8_t)r(); return b; }
static LoraRx::Setting setting(const Tx& t) { LoraRx::Setting s; s.hz = (int64_t)t.hz; s.bw = t.bw; s.sf = t.sf; return s; }

static std::vector<LoraRx::Packet> run(LoraRx& rx, const std::vector<cf>& x, double centre, const std::vector<LoraRx::Setting>& s) {
    rx.setCenter((int64_t)centre);
    rx.configure(s);
    for (size_t i = 0; i < x.size(); i += 8192) rx.process(x.data() + i, std::min<size_t>(8192, x.size() - i));
    return rx.take();
}

// one packet in [snr] dB noise, received right?
static bool one(const Tx& t, const Bytes& d, double snr, std::mt19937& rng, LoraRx::Packet* got = nullptr) {
    std::vector<cf> x;
    const double at = 0.02 + (rng() % 10000) * 1e-6;
    ltx::transmit(x, at, t, d);
    x.resize(x.size() + (size_t)(0.03 * t.fs) + (size_t)(3 * std::ldexp(1.0, t.sf) / t.bw * t.fs));
    ltx::addNoise(x, ltx::sigmaFor(t.amp, snr, t.bw), rng);
    LoraRx rx;
    const std::vector<LoraRx::Packet> p = run(rx, x, t.centre, {setting(t)});
    if (got && !p.empty()) *got = p[0];
    return p.size() == 1 && p[0].crc != 0 && p[0].data == d && p[0].sync == t.sync && p[0].cr == t.cr;
}

static void formats(std::mt19937& rng) {
    printf("   jede Kombination aus SF, Bandbreite und Coderate bei 12 dB, je 1 Paket mit +-10 ppm: ");
    int n = 0, ok = 0;
    for (int bw : {62500, 125000, 250000, 500000}) for (int sf = 7; sf <= 12; sf++) for (int cr = 1; cr <= 4; cr++) {
        Tx t;
        t.bw = bw; t.sf = sf; t.cr = cr;
        t.preamble = 8 + rng() % 25;
        t.sync = (int[]){0x2B, 0x12, 0x34, 0xF8}[rng() % 4];
        t.signedSync = rng() % 4 != 0;
        t.ppm = (int)(rng() % 21) - 10;
        t.phase = rng() % 6;
        const Bytes d = randomData(1 + rng() % (sf > 10 ? 40 : 255), rng);
        LoraRx::Packet g;
        const bool good = one(t, d, 12, rng, &g);
        CHECK(good, "SF%d BW %d CR 4/%d, %zu Bytes, %.0f ppm, Vorlauf %d: %zu Bytes, CRC %d", sf, bw, cr + 4, d.size(), t.ppm, t.preamble, g.data.size(), g.crc);
        CHECK(std::fabs(g.offsetHz - t.ppm * t.hz * 1e-6) < 0.6 * bw / (1 << sf) + 20, "Ablage %.0f statt %.0f Hz", g.offsetHz, t.ppm * t.hz * 1e-6);
        n++; ok += good;
    }
    printf("%d von %d\n", ok, n);
    printf("   Längen 1 bis 255 bei SF7: ");
    ok = 0;
    for (int l = 1; l <= 255; l++) { Tx t; t.sf = 7; t.cr = 1 + l % 4; t.crc = l % 5 != 0; ok += one(t, randomData(l, rng), 10, rng); }
    printf("%d von 255\n", ok);
    CHECK(ok >= 254, "Längen: %d", ok);
}

static void networks(std::mt19937& rng) {
    // Meshtastic LongFast, MeshCore and LoRaWAN-like packets overlapping in time, u8 samples
    Tx a, b, c;
    b.hz = 869618000; b.bw = 62500; b.sf = 8; b.sync = 0x12; b.cr = 4; b.ppm = 5; b.preamble = 32;
    c.sf = 9; c.sync = 0x34; c.ppm = -4;
    std::vector<cf> x;
    std::vector<Bytes> da, db, dc;
    double end = 0;
    auto put = [&](const Tx& t, std::vector<Bytes>& l, int n) {
        double at = 0.05;
        for (int i = 0; i < n; i++) { l.push_back(randomData(20 + rng() % 60, rng)); at += ltx::transmit(x, at, t, l.back()) + 0.02 + (rng() % 100) * 1e-3; }
        end = std::max(end, at);
    };
    put(a, da, 4); put(b, db, 6); put(c, dc, 10);
    x.resize((size_t)((end + 0.1) * 2e6));
    ltx::addNoise(x, 0.02, rng);
    std::vector<uint8_t> u(2 * x.size());
    for (size_t i = 0; i < x.size(); i++) { u[2 * i] = (uint8_t)std::lround(127.5 + 127.5 * x[i].real()); u[2 * i + 1] = (uint8_t)std::lround(127.5 + 127.5 * x[i].imag()); }
    LoraRx rx;
    rx.setCenter((int64_t)a.centre);
    std::vector<LoraRx::Setting> s;
    for (int sf = 7; sf <= 11; sf++) { Tx t; t.sf = sf; s.push_back(setting(t)); }
    s.push_back(setting(b));
    rx.configure(s);
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < u.size(); i += 16384) rx.onSamples(u.data() + i, std::min<size_t>(16384, u.size() - i));
    const double cpu = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::vector<Bytes> ga, gb, gc;
    for (const LoraRx::Packet& p : rx.take()) (p.sync == 0x2B ? ga : p.sync == 0x12 ? gb : gc).push_back(p.data);
    CHECK(ga == da, "Meshtastic: %zu von %zu", ga.size(), da.size());
    CHECK(gb == db, "MeshCore: %zu von %zu", gb.size(), db.size());
    CHECK(gc == dc, "LoRaWAN-ähnlich: %zu von %zu", gc.size(), dc.size());
    const LoraRx::Stats st = rx.stats();
    CHECK(st.good == 20 && st.bad == 0, "Zähler: gut %lld, falsch %lld", st.good, st.bad);
    printf("   drei Netze gleichzeitig (6 Einstellungen, u8): %zu/%zu/%zu Pakete, %.1f s Signal in %.2f s gerechnet\n", ga.size(), gb.size(), gc.size(), x.size() / 2e6, cpu);
}

static void broken(std::mt19937& rng) {
    std::vector<cf> x;
    Tx t; t.sf = 8;
    double at = 0.05;
    t.breakCrc = true; at += ltx::transmit(x, at, t, randomData(30, rng)) + 0.03;
    t.breakCrc = false; t.breakHeader = true; at += ltx::transmit(x, at, t, randomData(30, rng)) + 0.03;
    t.breakHeader = false; at += ltx::transmit(x, at, t, randomData(30, rng)) + 0.03;
    x.resize((size_t)((at + 0.05) * 2e6));
    ltx::addNoise(x, 0.02, rng);
    LoraRx rx;
    const std::vector<LoraRx::Packet> p = run(rx, x, t.centre, {setting(t)});
    const LoraRx::Stats s = rx.stats();
    CHECK(p.size() == 2 && p[0].crc == 0 && p[1].crc == 1, "falsche Prüfsumme: %zu Pakete", p.size());
    CHECK(s.preambles == 3 && s.headers == 2 && s.good == 1 && s.bad == 1, "Zähler %lld %lld %lld %lld", s.preambles, s.headers, s.good, s.bad);
    const std::string note = rx.poll();
    CHECK(note.find("header wrong") != std::string::npos, "Notiz zum falschen Kopf: %s", note.c_str());
    const std::string r = [&] { LoraRx q; run(q, {}, 0, {}); return q.poll(); }();
    CHECK(r == "0\x1f" "0\x1f" "0\x1f" "0\x1f", "leerer Datensatz");
    // the record for the app
    LoraRx q;
    std::vector<cf> y;
    Tx v; v.sf = 7;
    ltx::transmit(y, 0.03, v, {1, 2, 0xAB});
    y.resize(y.size() + 60000);
    ltx::addNoise(y, 0.01, rng);
    q.setCenter((int64_t)v.centre);
    q.configure(LoraRx::parse("869525000,250000,7;869525000,250000,7;1,2,3;x"));
    q.process(y.data(), y.size());
    const std::string w = q.poll();
    CHECK(w.rfind("1\x1f" "1\x1f" "1\x1f" "0\x1f" "\x1e" "869525000\x1f" "250000\x1f" "7\x1f" "1\x1f" "43\x1f" "1\x1f", 0) == 0 && w.substr(w.size() - 7) == "\x1f" "0102ab", "Datensatz '%s'", w.c_str());
    // reset in the middle of a packet: nothing comes out, the next one does
    q.process(y.data(), y.size() / 2);
    q.reset();
    CHECK(q.take().empty(), "nach dem Zurücksetzen");
    q.process(y.data(), y.size());
    CHECK(q.take().size() == 1, "nach dem Zurücksetzen: das nächste Paket");
}

static void sensitivity(std::mt19937& rng, int n) {
    printf("   richtig empfangene Pakete (%%, je %d, 30 Bytes, +-10 ppm) nach SNR in der Bandbreite; Grenze des SX1262 laut Datenblatt\n", n);
    struct Row { int bw, sf, cr; double limit; const char* name; };
    const Row rows[] = {{250000, 7, 1, -7.5, "ShortFast"}, {250000, 9, 1, -12.5, "MediumFast"}, {250000, 11, 1, -17.5, "LongFast"}, {125000, 12, 4, -20, "LongSlow"}, {62500, 8, 4, -10, "MeshCore"}};
    for (const Row& r : rows) {
        printf("   %-10s SF%-2d BW %3d, Grenze %5.1f dB:", r.name, r.sf, r.bw / 1000, r.limit);
        for (int k = 3; k >= -1; k--) {
            int ok = 0;
            const int m = r.sf == 12 ? std::max(3, n / 4) : n;
            for (int i = 0; i < m; i++) {
                Tx t;
                t.bw = r.bw; t.sf = r.sf; t.cr = r.cr; t.ppm = (int)(rng() % 21) - 10;
                ok += one(t, randomData(30, rng), r.limit + k, rng);
            }
            printf("  %+.1f: %3d", r.limit + k, 100 * ok / m);
            if (k == 3) CHECK(ok >= 0.9 * m, "%s 3 dB über der Grenze: %d von %d", r.name, ok, m);
        }
        printf("\n");
    }
}

static void nothing(std::mt19937& rng, double seconds) {
    LoraRx rx;
    rx.setCenter(869200000);
    std::vector<LoraRx::Setting> s;
    for (int sf = 7; sf <= 12; sf++) for (int64_t hz : {869525000, 869618000}) { LoraRx::Setting v; v.hz = hz; v.bw = hz == 869525000 ? 250000 : 62500; v.sf = sf; s.push_back(v); }
    rx.configure(s);
    std::normal_distribution<float> g(0, 0.1f);
    std::vector<cf> x(200000);
    double ph = 0;
    for (double t = 0; t < seconds; t += 0.1) {
        const int kind = (int)(t / seconds * 3);  // noise, a carrier in the channel, FSK bursts
        for (size_t i = 0; i < x.size(); i++) {
            x[i] = cf(g(rng), g(rng));
            if (kind == 1) { ph += 2 * M_PI * 350e3 / 2e6; x[i] += std::polar(0.5f, (float)ph); }
            if (kind == 2 && i % 100000 < 40000) { ph += 2 * M_PI * (325e3 + ((i / 40 * 2654435761u >> 13 & 1) ? 40e3 : -40e3)) / 2e6; x[i] += std::polar(0.8f, (float)ph); }
            if (ph > 1e4) ph = std::fmod(ph, 2 * M_PI);
        }
        rx.process(x.data(), x.size());
    }
    const LoraRx::Stats st = rx.stats();
    printf("   %.0f s Rauschen, Träger und FSK bei 12 Einstellungen: %lld Anfänge, %lld Köpfe, %lld Pakete\n", seconds, st.preambles, st.headers, st.good + st.bad);
    CHECK(st.preambles == 0, "aus Rauschen begonnen: %lld", st.preambles);
    CHECK(st.good == 0, "Paket aus Rauschen");
}

int main(int argc, char** argv) {
    const bool quick = argc > 1 && !strcmp(argv[1], "quick"), full = argc > 1 && !strcmp(argv[1], "full");
    std::mt19937 rng(7);
    formats(rng);
    networks(rng);
    broken(rng);
    sensitivity(rng, quick ? 5 : full ? 100 : 20);
    nothing(rng, quick ? 9 : full ? 600 : 60);
    printf(fails ? "%d FEHLER\n" : "alles in Ordnung\n", fails);
    return fails ? 1 : 0;
}
