// SPDX-License-Identifier: GPL-2.0-or-later
// Host test of the Wireless M-Bus recogniser (app/src/main/cpp/wmbus.cpp) with the test transmitter
// wmbus_tx.h: counts, modes, CRC, level, sensitivity, timing and frequency tolerance, and no
// recognition on noise and on other signals. Usage: t [quick | full]: 40 telegrams per sensitivity
// cell and 2 min of noise (CI), quick 20 and 30 s, full 100 and 10 min
#include "wmbus.h"
#include "wmbus_tx.h"
#include "packet_tx.h"
#include "mpt1327_tx.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("   FEHLER %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

using wtx::cf;

enum Kind { T, CA, CB };

static wtx::Bytes telegram(Kind k, std::mt19937& rng, wtx::Meter* meter = nullptr) {
    const wtx::Meter m = wtx::randomMeter(rng);
    if (meter) *meter = m;
    const size_t n = 1 + rng() % 40;
    const wtx::Bytes d = wtx::randomData(rng, n);
    return k == CB ? wtx::formatB(m, d) : wtx::formatA(m, d);
}

static wtx::Chips chips(Kind k, const wtx::Bytes& t) { return k == T ? wtx::modeT(t) : wtx::modeC(t, k == CB); }

static void feed(WmbusRx& rx, const std::vector<cf>& x) {
    for (size_t i = 0; i < x.size(); i += 16384) rx.process(x.data() + i, std::min<size_t>(16384, x.size() - i));
}

// [n] telegrams of each kind in [kinds], random gaps of 30-300 ms, then 50 ms of noise
static WmbusRx::Stats run(const std::vector<Kind>& kinds, int n, const wtx::Air& air, unsigned seed, std::vector<wtx::Meter>* meters = nullptr) {
    std::mt19937 rng(seed);
    std::vector<cf> x;
    wtx::noise(x, air, 0.3, rng);  // the noise floor
    for (int i = 0; i < n; i++)
        for (Kind k : kinds) {
            wtx::Meter m;
            const wtx::Bytes t = telegram(k, rng, &m);
            if (meters) meters->push_back(m);
            wtx::transmit(x, chips(k, t), air, 0.03 + 0.27 * (rng() % 1000) / 1000.0, rng);
        }
    wtx::noise(x, air, 0.05, rng);
    WmbusRx rx;
    feed(rx, x);
    return rx.stats();
}

static void crcAndTable() {
    const char* s = "123456789";
    CHECK(wtx::crc((const uint8_t*)s, 9) == 0xC2B7, "CRC-Prüfwert 0x%04X", wtx::crc((const uint8_t*)s, 9));
}

static void clean() {
    wtx::Air air;
    wtx::setSnr(air, 30);
    std::vector<wtx::Meter> meters;
    const WmbusRx::Stats s = run({T, CA, CB}, 20, air, 1, &meters);
    printf("   30 dB: %lld synchron, %lld gut (T %lld, C %lld), SNR %.1f (%.1f…%.1f) dB, %.2f/s, erkannt %d\n", s.synced, s.good, s.modeT, s.modeC, s.snrDb,
           s.minSnrDb, s.maxSnrDb, s.perSecond, s.recognised);
    CHECK(s.synced == 60 && s.good == 60 && s.modeT == 20 && s.modeC == 40, "60 Telegramme erwartet");
    CHECK(s.recognised, "nicht erkannt");
    CHECK(std::fabs(s.snrDb - 30) < 2.5 && std::fabs(s.minSnrDb - 30) < 3 && std::fabs(s.maxSnrDb - 30) < 3, "SNR %.1f", s.snrDb);
    // nothing of a meter's header in what the app gets: the record has counts only
    const std::string rec = WmbusRx::record(s);
    int fields = 1;
    for (char c : rec) fields += c == '\x1f';
    CHECK(fields == 9, "Datensatz mit %d Feldern", fields);
    for (const auto& m : meters) {
        char id[16], idh[16], man[8];
        snprintf(id, sizeof id, "%02x%02x%02x%02x", m.id[3], m.id[2], m.id[1], m.id[0]);
        snprintf(idh, sizeof idh, "%u", (unsigned)(m.id[3] << 24 | m.id[2] << 16 | m.id[1] << 8 | m.id[0]));
        snprintf(man, sizeof man, "%u", (unsigned)(m.m[1] << 8 | m.m[0]));
        CHECK(rec.find(id) == std::string::npos && rec.find(idh) == std::string::npos && rec.find(man) == std::string::npos, "Kennung im Datensatz");
    }
    static_assert(sizeof(WmbusRx::Stats) <= 6 * sizeof(long long) + 4 * sizeof(float) + 8, "Stats: counts only");
}

static void cu8Path() {
    // the stick's u8 samples through onSamples
    wtx::Air air;
    air.amp = 0.4;
    wtx::setSnr(air, 25);
    std::mt19937 rng(7);
    std::vector<cf> x;
    wtx::noise(x, air, 0.3, rng);
    for (int i = 0; i < 10; i++) wtx::transmit(x, chips(i % 2 ? T : CA, telegram(i % 2 ? T : CA, rng)), air, 0.05, rng);
    wtx::noise(x, air, 0.05, rng);
    std::vector<uint8_t> u(2 * x.size());
    for (size_t i = 0; i < x.size(); i++) {
        u[2 * i] = (uint8_t)std::clamp(std::lround(127.5 + 127.5 * x[i].real()), 0L, 255L);
        u[2 * i + 1] = (uint8_t)std::clamp(std::lround(127.5 + 127.5 * x[i].imag()), 0L, 255L);
    }
    WmbusRx rx;
    for (size_t i = 0; i < u.size(); i += 16384) rx.onSamples(u.data() + i, std::min<size_t>(16384, u.size() - i));
    printf("   u8 25 dB: %lld gut von 10\n", rx.stats().good);
    CHECK(rx.stats().good == 10, "u8: %lld", rx.stats().good);
}

static void badCrc() {
    wtx::Air air;
    wtx::setSnr(air, 30);
    std::mt19937 rng(3);
    std::vector<cf> x;
    wtx::noise(x, air, 0.3, rng);
    for (int i = 0; i < 12; i++) {
        const Kind k = (Kind)(i % 3);
        wtx::Bytes t = telegram(k, rng);
        t[5] ^= 0x01;  // one bit of the address wrong after the CRC was made
        wtx::transmit(x, chips(k, t), air, 0.05, rng);
    }
    wtx::noise(x, air, 0.05, rng);
    WmbusRx rx;
    feed(rx, x);
    const auto s = rx.stats();
    printf("   falsche CRC: %lld synchron, %lld gut\n", s.synced, s.good);
    CHECK(s.synced == 12 && s.good == 0 && !s.recognised, "falsche CRC gezählt");
}

// frame format B over 127 octets (block 3 with its own CRC): the first CRC still counts it
static void longFormatB() {
    wtx::Air air;
    wtx::setSnr(air, 30);
    std::mt19937 rng(21);
    std::vector<cf> x;
    wtx::noise(x, air, 0.3, rng);
    int minL = 255, maxL = 0;
    for (int i = 0; i < 12; i++) {
        const wtx::Bytes t = wtx::formatB(wtx::randomMeter(rng), wtx::randomData(rng, 120 + rng() % 120));
        minL = std::min(minL, (int)t[0]);
        maxL = std::max(maxL, (int)t[0]);
        CHECK(t.size() == (size_t)t[0] + 1, "Länge %zu bei L %d", t.size(), t[0]);
        wtx::transmit(x, wtx::modeC(t, true), air, 0.05, rng);
    }
    wtx::noise(x, air, 0.05, rng);
    WmbusRx rx;
    feed(rx, x);
    const auto s = rx.stats();
    printf("   Format B mit L %d…%d: %lld synchron, %lld gut\n", minL, maxL, s.synced, s.good);
    CHECK(minL >= 128 && s.synced == 12 && s.good == 12 && s.modeC == 12, "lange Format-B-Telegramme");
}

// a stop in the middle of a telegram: after reset() (the engine calls it on leaving the mode)
// nothing of the telegram is left in the frame readers
static void stopMidTelegram() {
    wtx::Air air;
    wtx::setSnr(air, 30);
    std::mt19937 rng(23);
    std::vector<cf> x;
    wtx::noise(x, air, 0.3, rng);
    const size_t start = x.size();
    const wtx::Bytes t = wtx::formatB(wtx::randomMeter(rng), wtx::randomData(rng, 200));
    wtx::transmit(x, wtx::modeC(t, true), air, 0, rng);
    // up to the 60th octet: preamble 32, sync words 32 chips, 12 samples per chip
    const size_t cut = start + (size_t)(32 + 32 + 60 * 8) * 12;
    WmbusRx rx;
    feed(rx, std::vector<cf>(x.begin(), x.begin() + (long)cut));
    const bool during = rx.readersClear();
    rx.reset();
    printf("   Stopp mitten im Telegramm: Leser vorher %s, nach reset() %s\n", during ? "leer" : "mit Oktetten", rx.readersClear() ? "leer" : "NICHT leer");
    CHECK(!during, "der Test schneidet nicht mitten in ein Telegramm");
    CHECK(rx.readersClear(), "nach reset() noch Oktette im Leser");
    CHECK(rx.stats().synced == 0 && rx.stats().good == 0, "Zählerstand nach reset()");
}

static void tolerance() {
    // min: telegrams of the 30 that must be good; the chip clock is followed up to 12 %, at 10 %
    // only part of them come through (shown, not checked)
    struct Case { const char* name; double ferr, dev, rate; int min; };
    const Case cs[] = {
        {"Ablage +30 kHz", 30000, 50000, 100000, 30}, {"Ablage -30 kHz", -30000, 50000, 100000, 30},
        {"Hub 40 kHz", 0, 40000, 100000, 30}, {"Hub 80 kHz", 0, 80000, 100000, 30}, {"Hub invertiert", 0, -50000, 100000, 30},
        {"Chiprate +2 %", 0, 50000, 102000, 30}, {"Chiprate -2 %", 0, 50000, 98000, 30},
        {"Chiprate +5 %", 10000, 50000, 105000, 25}, {"Chiprate -5 %", -10000, 50000, 95000, 28},
        {"Chiprate +10 %", 0, 50000, 110000, 0}, {"Chiprate -10 %", 0, 50000, 90000, 0},
    };
    for (const auto& c : cs) {
        wtx::Air air;
        air.ferr = c.ferr;
        air.dev = c.dev;
        air.chipRate = c.rate;
        wtx::setSnr(air, 20);
        const auto s = run({T, CA, CB}, 10, air, 11, nullptr);
        printf("   %-16s %2lld/30 gut, %lld synchron (T %lld, C %lld)\n", c.name, s.good, s.synced, s.modeT, s.modeC);
        CHECK(s.good >= c.min && s.synced <= 30 && s.good <= s.synced, "%s", c.name);
    }
}

// share of telegrams recognised against the SNR in 200 kHz
static void sensitivity(int n) {
    printf("   Empfindlichkeit (SNR in 200 kHz, je %d Telegramme):\n", n);
    for (Kind k : {T, CA, CB}) {
        printf("     %s:", k == T ? "T1  " : k == CA ? "C1 A" : "C1 B");
        for (int db = 4; db <= 16; db += 2) {
            wtx::Air air;
            wtx::setSnr(air, db);
            const auto s = run({k}, n, air, 100 + db, nullptr);
            printf(" %d dB %3.0f %%", db, 100.0 * s.good / n);
            if (db >= 12) CHECK(s.good >= n * 9 / 10, "%d dB: %lld von %d", db, s.good, n);
            CHECK(s.good <= s.synced && s.synced <= n, "mehr als gesendet");
        }
        printf("\n");
    }
}

// FM of a baseband signal at [dev] Hz per unit on the channel
static void fm(std::vector<cf>& x, const std::vector<double>& base, double fsBase, double dev, wtx::Air air, std::mt19937& rng) {
    std::normal_distribution<double> nd(0, 1);
    double ph = 0;
    const size_t n = (size_t)(base.size() * air.fs / fsBase);
    for (size_t i = 0; i < n; i++) {
        const double v = base[std::min(base.size() - 1, (size_t)(i * fsBase / air.fs))];
        ph = std::fmod(ph + 2 * M_PI * (air.offset + dev * v) / air.fs, 2 * M_PI);
        x.push_back(cf((float)(air.amp * std::cos(ph) + air.noise * nd(rng)), (float)(air.amp * std::sin(ph) + air.noise * nd(rng))));
    }
}

static void falseRecognition(double noiseSeconds) {
    struct Other { const char* name; std::vector<cf> x; };
    std::vector<Other> others;
    std::mt19937 rng(42);
    wtx::Air air;
    wtx::setSnr(air, 25);
    const double sec = 20;
    {   // random 2-FSK at the same rate and shift: no preamble, no sync word
        Other o{"2-FSK 100 kbit/s zufällig", {}};
        wtx::Chips c;
        for (size_t i = 0; i < (size_t)(sec * 100000); i++) c.push_back((int)(rng() & 1));
        wtx::transmit(o.x, c, air, 0.3, rng);
        others.push_back(std::move(o));
    }
    {   // the preamble alone, sent on and on
        Other o{"nur Präambel 0101…", {}};
        wtx::Chips c;
        for (size_t i = 0; i < (size_t)(sec * 50000); i++) { c.push_back(0); c.push_back(1); }
        wtx::transmit(o.x, c, air, 0.3, rng);
        others.push_back(std::move(o));
    }
    {   // sensors of the SRD band: 2-FSK 38.4 and 50 kbit/s
        for (double rate : {38400.0, 50000.0}) {
            Other o{rate < 40000 ? "2-FSK 38,4 kbit/s ±20 kHz" : "2-FSK 50 kbit/s ±25 kHz", {}};
            wtx::Air a = air;
            a.chipRate = rate;
            a.dev = rate / 2;
            wtx::Chips c;
            for (size_t i = 0; i < (size_t)(sec * rate); i++) c.push_back((int)(rng() & 1));
            wtx::transmit(o.x, c, a, 0.3, rng);
            others.push_back(std::move(o));
        }
    }
    {   // carrier
        Other o{"Träger", {}};
        fm(o.x, std::vector<double>(1000, 0.0), 1000.0 / sec, 0, air, rng);
        others.push_back(std::move(o));
    }
    {   // G3RUH packet radio of the packet test, FM +-3 kHz
        Other o{"Packet 9600 Bd (G3RUH)", {}};
        std::vector<ptx::Bytes> frames;
        for (int i = 0; i < 400; i++) frames.push_back(ptx::ax25({{"HB9XYZ", 0, false}, {"HB9ABC", 1, true}}, 0x03, 0xF0, ptx::text("test frame of the packet test transmitter")));
        const std::vector<int> l = ptx::line(ptx::hdlcBits(frames, 20));
        std::vector<double> base(l.begin(), l.end());
        for (auto& v : base) v = 2 * v - 1;
        fm(o.x, base, 9600, 3000, air, rng);
        others.push_back(std::move(o));
    }
    {   // MPT1327 control channel of its test, FFSK 1200 bit/s, FM +-1.5 kHz
        Other o{"MPT1327 FFSK", {}};
        mpttx::Sent sent;
        std::mt19937 r2(5);
        const auto bits = mpttx::controlChannel(100, 200, sent, r2);
        fm(o.x, mpttx::ffsk(bits, 48000), 48000, 1500, air, rng);
        others.push_back(std::move(o));
    }
    for (auto& o : others) {
        WmbusRx rx;
        feed(rx, o.x);
        const auto s = rx.stats();
        printf("   %-26s %5.1f s: %lld Synchronwörter, %lld synchron, %lld gut\n", o.name, o.x.size() / air.fs, rx.huntHits(), s.synced, s.good);
        CHECK(s.good == 0, "%s erkannt", o.name);
    }
    // noise: syncs, telegrams and the extrapolation per hour
    wtx::Air n0;
    WmbusRx rx;
    std::mt19937 r3(9);
    const auto t0 = std::chrono::steady_clock::now();
    for (double t = 0; t < noiseSeconds; t += 1) {
        std::vector<cf> x;
        wtx::noise(x, n0, 1, r3);
        feed(rx, x);
    }
    const double cpu = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const auto s = rx.stats();
    const double hits = (double)rx.huntHits() * 3600 / noiseSeconds;
    printf("   Rauschen %.0f s (%.1f s Rechenzeit): %lld Synchronwörter vor der Pegelprüfung, %lld synchron, %lld gut\n", noiseSeconds, cpu, rx.huntHits(), s.synced, s.good);
    // without the level check every sync would be read: about 3 % (T: two valid 3-of-6 words of
    // 64, C: one more 16-chip word of 65536) have a plausible length, 1 in 65536 of them the right CRC
    printf("   Falscherkennung auf Rauschen, ohne die Pegelprüfung gerechnet: %.0f Synchronwörter/h -> höchstens %.2g Telegramme/h\n", hits,
           hits * (20.0 / 64) * (20.0 / 64) / 65536);
    CHECK(s.good == 0, "Rauschen erkannt");
}

int main(int argc, char** argv) {
    const bool quick = argc > 1 && !strcmp(argv[1], "quick"), full = argc > 1 && !strcmp(argv[1], "full");
    printf("== CRC\n"); crcAndTable();
    printf("== sauberer Empfang, Datensatz\n"); clean();
    printf("== u8-Eingang\n"); cu8Path();
    printf("== falsche CRC\n"); badCrc();
    printf("== langes Format B, Stopp mitten im Telegramm\n"); longFormatB(); stopMidTelegram();
    printf("== Toleranzen bei 20 dB\n"); tolerance();
    printf("== Empfindlichkeit\n"); sensitivity(quick ? 20 : full ? 100 : 40);
    printf("== keine Falscherkennung\n"); falseRecognition(quick ? 30 : full ? 600 : 120);
    printf(fails ? "%d FEHLER\n" : "OK\n", fails);
    return fails ? 1 : 0;
}
