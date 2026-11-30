// M10 host test: own Meteomodem M10 transmitter (frames with Trimble or Gtop GPS data, the
// Meteomodem checksum, sync pattern and bit coding, 2-FSK 9615 symbols/s) -> channel filter and
// FM discriminator like the app's NFM path -> M10Decoder. Checks the checksum and the coding
// against the tables in the reference notes, all decoded values, both polarities, frequency
// offset, clock error, frames with a wrong checksum, the decode rate over noise, filter width
// and sample rate, and that noise alone gives no frames.
#include "m10.h"
#include "sonde_tx.h"
#include "m10_tx.h"

// The checksum step as the 16 x 24 matrix printed in the reference decoder (rows = new checksum
// bits 0..15, columns = data byte bits 0..7, then old checksum bits 0..15).
static const char* kCheckMatrix[16] = {
    "010100001000000101000000", "001010000100000010100000", "000101000010000001010000", "000010100001000000101000",
    "000001010000100000010100", "100000100000010000001010", "000000011010100000000100", "100000000101010000000010",
    "000000001000000000000000", "000000000100000000000000", "000000000010000000000000", "000000000001000000000000",
    "000000000000100000000000", "000000000000010000000000", "000000000000001000000000", "000000000000000100000000"};

static uint16_t matrixStep(uint16_t c, uint8_t b) {
    const uint32_t x = b | (uint32_t)c << 8;
    uint16_t out = 0;
    for (int row = 0; row < 16; row++) {
        int bit = 0;
        for (int col = 0; col < 24; col++) bit ^= (kCheckMatrix[row][col] == '1') & (x >> col);
        out |= (uint16_t)((bit & 1) << row);
    }
    return out;
}

using namespace m10_tx;

struct Result {
    std::vector<SondeFrame> got;
    long syncs = 0;
    bool valuesOk = true;
    int hits = 0;  // frames with the right values, each number once; -1 = a wrong one
};

static Result decode(const std::vector<float>& disc, int rate, int n, const char* type = "M10") {
    M10Decoder d(rate);
    for (size_t i = 0; i < disc.size(); i += 4096) d.feed(disc.data() + i, std::min<size_t>(4096, disc.size() - i));
    Result r;
    r.got = d.poll();
    r.syncs = d.syncs();
    std::vector<int> seen(n, 0);
    const bool plus = !strcmp(type, "M10+");
    for (auto& f : r.got) {
        const int k = f.frame;
        bool ok = k >= 0 && k < n && f.type == type && f.serial == "901 2 12345" && f.hasPos;
        ok = ok && std::fabs(f.lat - latOf(k)) < 2e-6 && std::fabs(f.lon + 11.5) < 2e-6 && std::fabs(f.alt - (12000 + 5.25 * k)) < 0.01;
        ok = ok && std::fabs(f.vE - 3.5) < 0.005 && std::fabs(f.vN + 4.25) < 0.005 && std::fabs(f.vU - 5) < 0.005;
        ok = ok && std::fabs(f.batteryV - 5.49f) < 0.01f && f.sats == (plus ? -1 : 9);
        if (ok && !seen[k]++) r.hits++;
        else r.valuesOk = false;
    }
    if (!r.valuesOk) r.hits = -1;
    return r;
}

// Frames of real sondes as their bytes, published in issue 7 of github.com/rs1729/RS ("M10 serial
// number", files dec.txt and aire28_aux.txt): two frames in a row of an M10 on its way down
// (serial 803 2 12741), and one with extra sensor data (length 0x76, serial 307 2 10701, at 29 km).
static const char* kPublishedM10[3] = {
    "649f2000ff86f6d4fd421792ca401ebbe6b3038d0c1c0046490c000000000a1207f102050708090d0f151c1e0000fda9"
    "9ffda791095327090100a324000001eca5d60ad60a510211ce090100070013000000000000e30f1a008805ff00021d83"
    "b52ad887c0",
    "649f2000011ef73afd401792ce281ebbe1e6038d0c5700463b24000000000a1207f102050708090d0f151c1e0000fda9"
    "9ffda791091927090100a324000001eba5d60ad60a510212ce090100070012000000000000e20f19008605ff00021d83"
    "b52ad9538f",
    "769f209bf2a5fe6303760c84f4c01f19070a0097fbf901baf1ed000001180910073f0c18060e191f1a1d020000001a35"
    "1d673a6c09d761080104002000000100abd60ad60a2d030ffc0a0100070014000000000012e40f1b0099080300020737"
    "bd22ca43511901ff597408e5058b03f80152019d003c1c"};

static std::vector<uint8_t> unhex(const char* s) {
    std::vector<uint8_t> v;
    unsigned b;
    for (; s[0] && s[1] && sscanf(s, "%2x", &b) == 1; s += 2) v.push_back((uint8_t)b);
    return v;
}

int main() {
    // ---- checksum and coding against the tables of the reference
    {
        std::mt19937 rng(5);
        bool same = true;
        for (int i = 0; i < 200000 && same; i++) {
            const uint16_t c = (uint16_t)rng();
            const uint8_t b = (uint8_t)rng();
            same = meteomodemCheck(&b, 1, c) == matrixStep(c, b);
        }
        for (int bit = 0; bit < 24 && same; bit++) {  // every input bit alone
            const uint32_t x = 1u << bit;
            const uint8_t b = (uint8_t)x;
            same = meteomodemCheck(&b, 1, (uint16_t)(x >> 8)) == matrixStep((uint16_t)(x >> 8), b);
        }
        CHECK(same, "Prüfsumme: Schritt stimmt mit der Matrix aus der Referenz überein (200000 Zufallswerte, jedes Bit einzeln)");
        // documented start of an M10 frame: sync, then 64 9F 20 as symbols
        Symbols s;
        meteomodemFrame(s, {0x64, 0x9F, 0x20}, 0);
        std::string got, want = "11001100110011001010011001001100" "1101010011010011" "0100110101010101" "0011010011001100";
        for (uint8_t b : s) got += b ? '1' : '0';
        CHECK(got == want && got.substr(1, 32) == MeteomodemRx::kHeader, "Sync und Bitcodierung von 64 9F 20 wie in der Referenz notiert; Kopf des Decoders = dieselben Symbole ab dem zweiten");
    }

    const int rate = 48000;
    // ---- frame logic on a perfect discriminator signal
    {
        auto r = decode(ideal(transmit(8), 9615, rate), rate, 8);
        CHECK(r.hits == 8 && r.syncs == 8, "M10 (Trimble): %d von 8 Rahmen, Serie %s, %.2f V, %d Satelliten, Position/Geschwindigkeit %s", r.hits,
              r.got.empty() ? "-" : r.got[0].serial.c_str(), r.got.empty() ? 0 : r.got[0].batteryV, r.got.empty() ? 0 : r.got[0].sats, r.valuesOk ? "richtig" : "FALSCH");
        auto disc = ideal(transmit(8), 9615, rate);
        for (float& v : disc) v = -0.3f * v + 0.4f;
        r = decode(disc, rate, 8);
        CHECK(r.hits == 8, "umgekehrte Polarität mit Ablage: %d von 8", r.hits);
        r = decode(ideal(transmit(8, 0xAF), 9615, rate), rate, 8, "M10+");
        CHECK(r.hits == 8, "M10+ (Gtop): %d von 8", r.hits);
        r = decode(ideal(transmit(8, 0x9F, 0x76), 9615, rate), rate, 8);
        CHECK(r.hits == 8, "Rahmen mit Zusatzdaten (Länge 0x76): %d von 8", r.hits);
        r = decode(ideal(transmit(8, 0x49), 9615, rate), rate, 8);
        CHECK(r.got.empty() && r.syncs == 8, "Satellitenpegel-Rahmen (Typ 0x49): %zu gemeldet, %ld Rahmenanfänge", r.got.size(), r.syncs);
    }
    {
        // no valid fix (bit 0 of the fix byte), as a sonde on the ground sent it: latitude 90, longitude 0,
        // no satellites. The frame counts, a position is not reported.
        Symbols sym;
        idle(sym, 300);
        for (int k = 0; k < 8; k++) {
            auto f = frame(k);
            f[0x1D] = 0x05;
            put32(&f[0x0E], 0x3FFFFFF4);
            put32(&f[0x12], 0);
            f[0x1E] = 0;
            meteomodemSeal(f);
            meteomodemFrame(sym, f);
            idle(sym, 600);
        }
        M10Decoder d(rate);
        auto disc = ideal(sym, M10Decoder::kSymbolRate, rate);
        d.feed(disc.data(), disc.size());
        auto got = d.poll();
        int withPos = 0;
        for (auto& f : got) withPos += f.hasPos;
        CHECK(got.size() == 8 && withPos == 0 && got[0].serial == "901 2 12345", "ohne gültigen GPS-Fix: %zu von 8 Rahmen gemeldet, %d mit Position", got.size(), withPos);
    }
    {
        // one wrong bit somewhere behind the type byte
        int reported = 0;
        long syncs = 0;
        for (int bit : {16, 37, 200, 407, 640, 791, 800, 807}) {
            auto r = decode(ideal(transmit(3, 0x9F, 0x64, 600, bit), 9615, rate), rate, 3);
            reported += (int)r.got.size();
            syncs += r.syncs;
        }
        CHECK(reported == 0 && syncs == 24, "ein falsches Bit (8 Stellen, je 3 Rahmen): %d Rahmen gemeldet, %ld von 24 Rahmenanfängen gezählt", reported, syncs);
    }

    // ---- through the receiver: 2-FSK +-5.8 kHz (modulation index 1.2), nearly rectangular
    Link link;
    link.symRate = 9615;
    link.dev = 5800;
    link.bt = 1.8;
    const int n = 40;
    const Symbols tx = transmit(n);
    {
        link.ferr = 3000;
        auto r = decode(receive(noisy(modulate(tx, link), 80), rate, 25000, 0.2), rate, n);
        CHECK(r.hits == n, "Empfänger 48 kS/s, 25 kHz, C/N0 80 dBHz, Ablage 3 kHz: %d von %d", r.hits, n);
        link.invert = true;
        r = decode(receive(noisy(modulate(tx, link), 80), rate, 25000), rate, n);
        CHECK(r.hits == n, "dasselbe mit umgekehrtem Hub: %d von %d", r.hits, n);
        link.invert = false;
        link.ferr = 0;
        for (double sr : {9590.0, 9640.0}) {
            Link l2 = link;
            l2.symRate = sr;
            r = decode(receive(noisy(modulate(tx, l2), 80), rate, 25000), rate, n);
            CHECK(r.hits == n, "Takt %.0f statt 9615: %d von %d", sr, r.hits, n);
        }
    }
    // ---- noise: frames decoded of 40 over sample rate and filter width
    printf("   Rahmen von %d mit richtigen Werten (C/N0 in dBHz; SNR in 25 kHz = C/N0 - 44 dB)\n", n);
    printf("   %-22s", "C/N0");
    const double levels[] = {60, 58, 56, 54, 52, 50};
    for (double c : levels) printf("%6.0f", c);
    printf("\n");
    int ref = 0, narrow = 0, worst = 0;
    const auto clean = modulate(tx, link);
    const struct { int rate; double bw; } paths[] = {{48000, 12500}, {48000, 15000}, {48000, 20000}, {48000, 25000}, {48000, 40000}, {96000, 25000}, {192000, 25000}};
    for (auto& p : paths) {
        printf("   %3d kS/s, %4.1f kHz     ", p.rate / 1000, p.bw / 1000);
        for (double c : levels) {
            auto r = decode(receive(noisy(clean, c), p.rate, p.bw), p.rate, n);
            printf("%6d", r.hits);
            worst = std::min(worst, r.hits);
            if (c == 58 && p.rate == 48000 && p.bw == 25000) ref = r.hits;
            if (c == 60 && p.rate == 48000 && p.bw == 15000) narrow = r.hits;
        }
        printf("\n");
    }
    CHECK(ref >= n - 2 && worst >= 0, "48 kS/s, 25 kHz, C/N0 58 dBHz (SNR 14 dB): %d von %d, nirgends falsche Werte", ref, n);
    printf("   (15 kHz wie für die RS41: bei C/N0 60 dBHz %d von %d, aber rund 4 dB schlechter als 20-25 kHz)\n", narrow, n);

    // ---- frames of real sondes: checksum, serial, and position, height and velocity that fit each other
    {
        Symbols sym;
        idle(sym, 300);
        for (const char* hex : kPublishedM10) {
            auto f = unhex(hex);
            f.push_back(0);  // the coding runs on for a moment
            meteomodemFrame(sym, f);
            idle(sym, 600);
        }
        M10Decoder d(rate);
        auto disc = ideal(sym, M10Decoder::kSymbolRate, rate);
        d.feed(disc.data(), disc.size());
        auto got = d.poll();
        bool ok = got.size() == 3;
        double dN = 0, dU = 0;
        if (ok) {
            const SondeFrame &a = got[0], &b = got[1], &c = got[2];
            ok = a.serial == "803 2 12741" && b.serial == a.serial && a.frame == 216 && b.frame == 217 && a.hasPos && b.hasPos && a.sats == 10;
            ok = ok && std::fabs(a.lat - 43.21967) < 1e-5 && std::fabs(a.lon - 4.99355) < 1e-5 && std::fabs(a.alt - 4606.2) < 0.1 && std::fabs(a.batteryV - 3.9f) < 0.06f;
            // one second apart: the position moved by what the velocity says (north and up; east is near 0)
            dN = (b.lat - a.lat) * 111320 - (a.vN + b.vN) / 2;
            dU = (b.alt - a.alt) - (a.vU + b.vU) / 2;
            ok = ok && std::fabs(dN) < 1.5 && std::fabs(dU) < 1.5 && a.vN < -10 && a.vU < -3;
            ok = ok && c.serial == "307 2 10701" && c.frame == 202 && c.hasPos && std::fabs(c.lat - 43.73123) < 1e-5 && std::fabs(c.lon - 0.83487) < 1e-5 &&
                 std::fabs(c.alt - 29028.8) < 0.1 && std::fabs(c.vE + 17.09) < 0.01 && c.sats == 9;
        }
        CHECK(ok, "Rahmen echter Sonden (rs1729/RS, Issue 7): %zu von 3, Serie %s und %s, Weg je Sekunde minus Geschwindigkeit: Nord %+.2f m/s, hoch %+.2f m/s", got.size(),
              got.empty() ? "-" : got[0].serial.c_str(), got.size() < 3 ? "-" : got[2].serial.c_str(), dN, dU);
    }

    // ---- no signal: 10 minutes of discriminator noise
    {
        auto nz = noiseOnly(600, 25000, 7);
        M10Decoder d(rate);
        d.feed(nz.data(), nz.size());
        CHECK(d.frames() == 0 && d.syncs() <= 1, "10 min Rauschen: %ld Rahmen, %ld Rahmenanfänge", d.frames(), d.syncs());
    }
    printf(fails ? "M10 TEST FAILED (%d)\n" : "sonde_m10: all checks passed\n", fails);
    return fails ? 1 : 0;
}
