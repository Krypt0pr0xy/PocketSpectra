// M20 host test: own Meteomodem M20 transmitter (frame with GPS data and the Meteomodem
// checksum, sync pattern and bit coding as for the M10, 2-FSK 9600 symbols/s) -> channel filter
// and FM discriminator like the app's NFM path -> M20Decoder. Checks all decoded values, both
// polarities, frequency offset, clock error, frames with a wrong checksum, that M10 and M20 do
// not take each other's frames, the decode rate over noise, and that noise alone gives no frames.
// (The checksum and the bit coding are checked against the reference tables in m10_test.cpp.)
#include "m10.h"
#include "m20.h"
#include "sonde_tx.h"
#include "m20_tx.h"

using namespace m20_tx;

struct Result {
    std::vector<SondeFrame> got;
    long syncs = 0;
    int hits = 0;  // frames with the right values, each number once; -1 = a wrong one
};

static Result decode(const std::vector<float>& disc, int rate, int n) {
    M20Decoder d(rate);
    for (size_t i = 0; i < disc.size(); i += 4096) d.feed(disc.data() + i, std::min<size_t>(4096, disc.size() - i));
    Result r;
    r.got = d.poll();
    r.syncs = d.syncs();
    std::vector<int> seen(n, 0);
    bool allOk = true;
    for (auto& f : r.got) {
        const int k = f.frame;
        bool ok = k >= 0 && k < n && f.type == "M20" && f.serial == "305-2-12345" && f.hasPos && f.sats == -1;
        ok = ok && std::fabs(f.lat - latOf(k)) < 1e-6 && std::fabs(f.lon - 151.2) < 1e-6 && std::fabs(f.alt - (28000 + 5.25 * k)) < 0.01;
        ok = ok && std::fabs(f.vE - 3.5) < 0.005 && std::fabs(f.vN + 4.25) < 0.005 && std::fabs(f.vU + 5) < 0.005 && std::fabs(f.batteryV - 2.588f) < 0.01f;
        if (ok && !seen[k]++) r.hits++;
        else allOk = false;
    }
    if (!allOk) r.hits = -1;
    return r;
}

// Two frames in a row of a real sonde (serial 310-3-01971) as their bytes, with the values another
// decoder gave for them: issue 1005 of github.com/projecthorus/radiosonde_auto_rx, the files
// ..._M20_401467000.raw.txt and ..._M20-310-3-01971_M20_401467_sonde.log.
static const char* kPublishedM20[2] = {
    "452080bba6016101017277015e029d04ecea2dcd1e7b00000150093e016b4044056332a90000cc5f0000000000000021"
    "4c000024c7912c4b5e753a000030001000000007b26c",
    "452080bba601600101739f01c0041f04eceb2dcd1e7c0000011d093e016b4093056332d00000cc5e0000000000000021"
    "4c00002d4992234960053a000030001000000007bbfd"};
// from the log: latitude, longitude, height, climb, speed over ground, heading, battery
static const double kPublishedM20Values[2][7] = {{23.80602, 90.38711, 948.4, 3.4, 7.6, 27.6, 2.6}, {23.80610, 90.38715, 951.4, 2.9, 11.5, 23.0, 2.6}};

static std::vector<uint8_t> unhex(const char* s) {
    std::vector<uint8_t> v;
    unsigned b;
    for (; s[0] && s[1] && sscanf(s, "%2x", &b) == 1; s += 2) v.push_back((uint8_t)b);
    return v;
}

int main() {
    const int rate = 48000;
    // ---- frame logic on a perfect discriminator signal
    {
        auto r = decode(ideal(transmit(8), 9600, rate), rate, 8);
        CHECK(r.hits == 8 && r.syncs == 8, "M20: %d von 8 Rahmen, Serie %s, %.2f V, Position/Geschwindigkeit %s", r.hits, r.got.empty() ? "-" : r.got[0].serial.c_str(),
              r.got.empty() ? 0 : r.got[0].batteryV, r.hits == 8 ? "richtig" : "FALSCH");
        auto disc = ideal(transmit(8), 9600, rate);
        for (float& v : disc) v = -0.3f * v + 0.4f;
        r = decode(disc, rate, 8);
        CHECK(r.hits == 8, "umgekehrte Polarität mit Ablage: %d von 8", r.hits);
        r = decode(ideal(transmit(8, 0x43), 9600, rate), rate, 8);
        CHECK(r.hits == 8, "kurzer Rahmen älterer Firmware (Länge 0x43): %d von 8", r.hits);
        int reported = 0;
        long syncs = 0;
        for (int bit : {16, 37, 200, 407, 543, 544, 559}) {
            auto rb = decode(ideal(transmit(3, 0x45, bit), 9600, rate), rate, 3);
            reported += (int)rb.got.size();
            syncs += rb.syncs;
        }
        CHECK(reported == 0 && syncs == 21, "ein falsches Bit (7 Stellen, je 3 Rahmen): %d Rahmen gemeldet, %ld von 21 Rahmenanfängen gezählt", reported, syncs);
    }
    {
        // each decoder ignores the other type (same header and coding)
        auto m20 = ideal(transmit(8), 9600, rate);
        M10Decoder d10(rate);
        d10.feed(m20.data(), m20.size());
        std::vector<uint8_t> f(0x65, 0);
        f[0] = 0x64;
        f[1] = 0x9F;
        meteomodemSeal(f);
        Symbols s;
        idle(s, 300);
        for (int k = 0; k < 8; k++) { meteomodemFrame(s, f); idle(s, 600); }
        auto m10 = ideal(s, 9615, rate);
        M20Decoder d20(rate);
        d20.feed(m10.data(), m10.size());
        M10Decoder d10b(rate);
        d10b.feed(m10.data(), m10.size());
        CHECK(d10.syncs() == 0 && d10.frames() == 0 && d20.syncs() == 0 && d20.frames() == 0 && d10b.frames() == 8,
              "M10-Decoder an M20: %ld Rahmenanfänge; M20-Decoder an M10: %ld (M10-Decoder dort: %ld Rahmen)", d10.syncs(), d20.syncs(), d10b.frames());
    }

    // ---- through the receiver: 2-FSK +-5.8 kHz, 48 kS/s, channel filter 25 kHz
    Link link;
    link.symRate = 9600;
    link.dev = 5800;
    link.bt = 1.8;
    const int n = 40;
    const Symbols tx = transmit(n);
    {
        link.ferr = -3000;
        auto r = decode(receive(noisy(modulate(tx, link), 80), rate, 25000, -0.2), rate, n);
        CHECK(r.hits == n, "Empfänger 48 kS/s, 25 kHz, C/N0 80 dBHz, Ablage -3 kHz: %d von %d", r.hits, n);
        link.ferr = 0;
        Link l2 = link;
        l2.symRate = 9625;
        l2.invert = true;
        r = decode(receive(noisy(modulate(tx, l2), 80), rate, 25000), rate, n);
        CHECK(r.hits == n, "Takt 9625 statt 9600, umgekehrter Hub: %d von %d", r.hits, n);
    }
    printf("   Rahmen von %d mit richtigen Werten, 48 kS/s (C/N0 in dBHz; SNR in 25 kHz = C/N0 - 44 dB)\n", n);
    printf("   %-22s", "C/N0");
    const double levels[] = {60, 58, 56, 54, 52, 50};
    for (double c : levels) printf("%6.0f", c);
    printf("\n");
    int ref = 0, worst = 0;
    const auto clean = modulate(tx, link);
    for (double bw : {15000.0, 20000.0, 25000.0}) {
        printf("   %4.1f kHz               ", bw / 1000);
        for (double c : levels) {
            auto r = decode(receive(noisy(clean, c), rate, bw), rate, n);
            printf("%6d", r.hits);
            worst = std::min(worst, r.hits);
            if (c == 58 && bw == 25000) ref = r.hits;
        }
        printf("\n");
    }
    CHECK(ref >= n - 2 && worst >= 0, "25 kHz, C/N0 58 dBHz (SNR 14 dB): %d von %d, nirgends falsche Werte", ref, n);
    // ---- frames of a real sonde against the values of the log published with them
    {
        Symbols sym;
        idle(sym, 300);
        for (const char* hex : kPublishedM20) {
            auto f = unhex(hex);
            f.push_back(0);  // the coding runs on for a moment
            meteomodemFrame(sym, f);
            idle(sym, 600);
        }
        M20Decoder d(rate);
        auto disc = ideal(sym, M20Decoder::kSymbolRate, rate);
        d.feed(disc.data(), disc.size());
        auto got = d.poll();
        bool ok = got.size() == 2;
        for (size_t n = 0; ok && n < 2; n++) {
            const SondeFrame& f = got[n];
            const double* v = kPublishedM20Values[n];
            const double speed = std::hypot(f.vE, f.vN), heading = std::atan2(f.vE, f.vN) * 180 / M_PI;
            ok = f.serial == "310-3-01971" && f.hasPos && std::fabs(f.lat - v[0]) < 6e-6 && std::fabs(f.lon - v[1]) < 6e-6 && std::fabs(f.alt - v[2]) < 0.06 &&
                 std::fabs(f.vU - v[3]) < 0.06 && std::fabs(speed - v[4]) < 0.06 && std::fabs(heading - v[5]) < 0.06 && std::fabs(f.batteryV - v[6]) < 0.06;
        }
        CHECK(ok && got[1].frame == got[0].frame + 1, "Rahmen einer echten Sonde (radiosonde_auto_rx, Issue 1005): %zu von 2, Serie %s, Position, Höhe, Steigen, Tempo, Kurs und Batterie wie im Log",
              got.size(), got.empty() ? "-" : got[0].serial.c_str());
    }

    {
        auto nz = noiseOnly(600, 25000, 9);
        M20Decoder d(rate);
        d.feed(nz.data(), nz.size());
        CHECK(d.frames() == 0 && d.syncs() <= 1, "10 min Rauschen: %ld Rahmen, %ld Rahmenanfänge", d.frames(), d.syncs());
    }
    printf(fails ? "M20 TEST FAILED (%d)\n" : "sonde_m20: all checks passed\n", fails);
    return fails ? 1 : 0;
}
