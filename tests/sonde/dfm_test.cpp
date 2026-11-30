// DFM host test: own Graw DFM transmitter (configuration and GPS packets, Hamming (8,4),
// interleaving, Manchester, 2-FSK 2500 symbols/s) -> channel filter and FM discriminator like
// the app's NFM path -> DfmDecoder. Checks the code, type and serial of DFM-09, DFM-17 and
// DFM-06 (serial only after the frames that carry it), position and velocity, frequency offset,
// both polarities, lost and damaged frames, the decode rate over noise, filter width and sample
// rate, and that noise alone gives no frames.
#include "dfm.h"
#include "sonde_tx.h"
#include "dfm_tx.h"

// ---------------------------------------------------------------- transmitter
using namespace dfm_tx;

// ---------------------------------------------------------------- checks
struct Result {
    std::vector<SondeFrame> got;
    long syncs = 0;
    int firstSerial = -1;  // index of the first frame with a serial
    bool valuesOk = true;  // every reported frame has the right values
    std::vector<int> secs;
};

static Result decode(const std::vector<float>& disc, int rate, const char* type, const char* serial) {
    DfmDecoder d(rate);
    for (size_t i = 0; i < disc.size(); i += 4096) d.feed(disc.data() + i, std::min<size_t>(4096, disc.size() - i));
    Result r;
    r.got = d.poll();
    r.syncs = d.syncs();
    for (size_t i = 0; i < r.got.size(); i++) {
        const SondeFrame& f = r.got[i];
        const int sec = f.frame;
        r.secs.push_back(sec);
        bool ok = f.hasPos && std::fabs(f.lat - latOf(sec)) < 1e-6 && std::fabs(f.lon + 11.5) < 1e-6 && std::fabs(f.alt - altOf(sec)) < 0.01;
        ok &= std::fabs(f.vU + 3.45) < 0.005 && std::fabs(f.vE - 12.34 * std::sin(210 * M_PI / 180)) < 0.005 && std::fabs(f.vN - 12.34 * std::cos(210 * M_PI / 180)) < 0.005;
        ok &= f.sats == 11;
        if (f.serial.empty()) ok &= f.type == "DFM";
        else {
            ok &= f.type == type && f.serial == serial;
            if (r.firstSerial < 0) r.firstSerial = (int)i;
        }
        r.valuesOk &= ok;
    }
    return r;
}

static std::string list(const std::vector<int>& v) {
    std::string s;
    for (int x : v) s += (s.empty() ? "" : ",") + std::to_string(x);
    return s;
}

static int hits(const Result& r, int seconds) {
    int n = 0;
    for (int s = 0; s < seconds; s++) n += std::count(r.secs.begin(), r.secs.end(), s) == 1;
    return r.valuesOk && (int)r.secs.size() == n ? n : -1;  // -1: a wrong or doubled frame
}

int main() {
    // ---- the code itself
    {
        int minDist = 8;
        bool systematic = true;
        for (int a = 0; a < 16; a++) {
            systematic &= DfmDecoder::codeword(a) >> 4 == a;
            for (int b = a + 1; b < 16; b++) minDist = std::min(minDist, __builtin_popcount(DfmDecoder::codeword(a) ^ DfmDecoder::codeword(b)));
        }
        // parity rows of the generator matrix in the reference: p0 = d1^d2^d3 ... -> code word of 0001 is 0001 1110
        CHECK(minDist == 4 && systematic && DfmDecoder::codeword(1) == 0x1E && DfmDecoder::codeword(8) == 0x87,
              "Hamming (8,4): Abstand %d, Datenbits zuerst, 1 -> %02X, 8 -> %02X", minDist, DfmDecoder::codeword(1), DfmDecoder::codeword(8));
        Symbols h;
        manchester(h, {0, 1, 0, 0, 0, 1, 0, 1, 1, 1, 0, 0, 1, 1, 1, 1});
        std::string hs;
        for (uint8_t b : h) hs += b ? '1' : '0';
        CHECK(hs == DfmDecoder::kHeader, "Kopf 0x45CF in Manchester = %s", hs.c_str());
    }

    const int rate = 48000;
    const Sonde dfm09;
    // ---- frame logic on a perfect discriminator signal
    {
        // 45 frames = 10 s. The serial halves come in frames 10 and 21: known from second 4 on.
        auto r = decode(ideal(transmit(dfm09, 45), 2500, rate), rate, "DFM09", "514835");
        CHECK(hits(r, 10) == 10 && r.firstSerial == 4 && r.syncs == 45 && r.got.back().batteryV > 5.29f && r.got.back().batteryV < 5.31f,
              "DFM-09: %d von 10 Sekunden, Position/Geschwindigkeit %s, Serie %s ab Sekunde %d (erwartet 4), %.2f V, %ld von 45 Rahmenanfängen",
              hits(r, 10), r.valuesOk ? "richtig" : "FALSCH", r.got.empty() ? "-" : r.got.back().serial.c_str(), r.firstSerial, r.got.empty() ? 0 : r.got.back().batteryV, r.syncs);
    }
    {
        auto disc = ideal(transmit(dfm09, 45), 2500, rate);
        for (float& v : disc) v = -0.3f * v + 0.4f;  // other polarity, level and a frequency offset
        auto r = decode(disc, rate, "DFM09", "514835");
        CHECK(hits(r, 10) == 10 && r.firstSerial == 4, "umgekehrte Polarität mit Ablage: %d von 10, Serie ab Sekunde %d", hits(r, 10), r.firstSerial);
    }
    {
        // DFM-17: serial channel B, 12 channels (halves in frames 11 and 23 -> second 5), packed packets
        Sonde s;
        s.channels = 12;
        s.serial = 23012345;
        s.mode = 3;
        auto r = decode(ideal(transmit(s, 45), 2500, rate), rate, "DFM17", "23012345");
        CHECK(hits(r, 10) == 10 && r.firstSerial == 5, "DFM-17 (Kanal B, gepackte Pakete): %d von 10, Serie %s ab Sekunde %d (erwartet 5)", hits(r, 10),
              r.got.empty() ? "-" : r.got.back().serial.c_str(), r.firstSerial);
        // early DFM-17: channel A like the DFM-09, told apart by the serial and the polarity
        s.channels = 11;
        auto disc = ideal(transmit(s, 45), 2500, rate);
        auto r1 = decode(disc, rate, "DFM09", "23012345");
        for (float& v : disc) v = -v;
        auto r2 = decode(disc, rate, "DFM17", "23012345");
        CHECK(hits(r1, 10) == 10 && hits(r2, 10) == 10 && r1.firstSerial == 4 && r2.firstSerial == 4,
              "Kanal A mit Serie 23...: %s, mit umgekehrter Polarität %s", r1.got.back().type.c_str(), r2.got.back().type.c_str());
    }
    {
        // DFM-06: 7 channels, serial 324695 as digits in channel 6 (reference notes: 6324695), twice
        Sonde s;
        s.channels = 7;
        s.kind = 6;
        s.serial = 0x324695;
        auto r = decode(ideal(transmit(s, 45), 2500, rate), rate, "DFM06", "324695");
        // frames 6 and 13 carry it; second 2 ends in frame 13
        CHECK(hits(r, 10) == 10 && r.firstSerial == 2, "DFM-06: %d von 10, Serie %s ab Sekunde %d (erwartet 2)", hits(r, 10), r.got.empty() ? "-" : r.got.back().serial.c_str(), r.firstSerial);
    }
    {
        // as real sondes send (recordings of DFM-06 and DFM-09): every fifth second has no packet 8
        Sonde s;
        s.no8 = 5;
        auto r = decode(ideal(transmit(s, 45), 2500, rate), rate, "DFM09", "514835");
        CHECK(hits(r, 10) == 10, "jede fünfte Sekunde ohne Paket 8: %d von 10 Sekunden gemeldet (Sekunden %s)", hits(r, 10), list(r.secs).c_str());
    }
    {
        // a DFM-06 sends 0 as the number of satellites in packet 8; packet 1 has one bit per satellite used (13 here)
        Sonde s;
        s.channels = 7;
        s.kind = 6;
        s.serial = 0x324695;
        s.sats8 = 0;
        DfmDecoder d(rate);
        auto disc = ideal(transmit(s, 45), 2500, rate);
        d.feed(disc.data(), disc.size());
        auto got = d.poll();
        bool nine = got.size() == 10;
        for (auto& f : got) nine &= f.sats == 13;
        CHECK(nine, "DFM-06 ohne Satellitenzahl in Paket 8: %zu Sekunden, Satelliten aus Paket 1: %d (erwartet 13)", got.size(), got.empty() ? -1 : got.back().sats);
    }
    {
        // lost frames: 5 carries packets 1 and 2 of second 1; 21 the lower half of the serial
        // (and packets 6, 7 that are not needed); the next lower half comes in frame 43
        auto r = decode(ideal(transmit(dfm09, 54, [](int f, std::vector<uint8_t>&, bool& drop) { drop = f == 5 || f == 21; }), 2500, rate), rate, "DFM09", "514835");
        CHECK(hits(r, 12) == 11 && list(r.secs) == "0,2,3,4,5,6,7,8,9,10,11" && r.firstSerial == 8,
              "zwei Rahmen verloren: Sekunden %s (ohne 1), Werte %s, Serie erst ab Sekunde %d (erwartet 9 = Eintrag 8)", list(r.secs).c_str(), r.valuesOk ? "richtig" : "FALSCH",
              r.firstSerial + 1);
    }
    {
        // one wrong bit in four code words of both packets of frame 4 (packets 8 and 0): corrected.
        // two wrong bits in one code word of the latitude packet (frame 10, second 2): no frame for that second
        auto r = decode(ideal(transmit(dfm09, 45, [](int f, std::vector<uint8_t>& bits, bool&) {
            if (f == 4) for (int i = 0; i < 4; i++) { bits[72 + 13 * (i % 8) + i] ^= 1; bits[176 + 13 * ((i + 3) % 8) + i] ^= 1; }
            if (f == 10) { bits[72 + 13 * 0 + 2] ^= 1; bits[72 + 13 * 5 + 2] ^= 1; }
        }), 2500, rate), rate, "DFM09", "514835");
        CHECK(hits(r, 10) == 9 && list(r.secs) == "0,1,3,4,5,6,7,8,9", "Bitfehler: 1 je Codewort korrigiert, 2 in einem Codewort verworfen: Sekunden %s (ohne 2), Werte %s",
              list(r.secs).c_str(), r.valuesOk ? "richtig" : "FALSCH");
    }

    // ---- through the receiver: 2-FSK +-3 kHz, channel filter 15 kHz (the NFM setting of the RS41), 48 kS/s
    Link link;
    link.symRate = 2500;
    link.dev = 3000;
    link.bt = 0.5;
    const Symbols tx = transmit(dfm09, 90);  // 20 s
    {
        link.ferr = 2500;
        auto r = decode(receive(noisy(modulate(tx, link), 70), rate, 15000, 0.2), rate, "DFM09", "514835");
        CHECK(hits(r, 20) == 20 && r.firstSerial == 4, "Empfänger 48 kS/s, 15 kHz, C/N0 70 dBHz, Ablage 2,5 kHz: %d von 20, Serie ab Sekunde %d", hits(r, 20), r.firstSerial);
        link.invert = true;
        r = decode(receive(noisy(modulate(tx, link), 70), rate, 15000), rate, "DFM09", "514835");
        CHECK(hits(r, 20) == 20, "dasselbe mit umgekehrtem Hub: %d von 20", hits(r, 20));
        link.invert = false;
        link.ferr = 0;
    }
    {
        // clock of the sonde 0.2 % fast
        Link l2 = link;
        l2.symRate = 2505;
        auto r = decode(receive(noisy(modulate(tx, l2), 70), rate, 15000), rate, "DFM09", "514835");
        CHECK(hits(r, 20) == 20, "Takt 2505 statt 2500: %d von 20", hits(r, 20));
    }
    // ---- noise: seconds decoded of 20 (wrong values would show as -1)
    printf("   Sekunden von 20 mit richtiger Position (C/N0 in dBHz; SNR in 15 kHz = C/N0 - 41,8 dB)\n");
    printf("   %-22s", "C/N0");
    const double levels[] = {50, 48, 46, 45, 44, 43};
    for (double c : levels) printf("%6.0f", c);
    printf("\n");
    int at50 = 0, worst = 0;
    const auto clean = modulate(tx, link);
    const struct { int rate; double bw; } paths[] = {{48000, 8000}, {48000, 12000}, {48000, 15000}, {48000, 25000}, {96000, 15000}};
    for (auto& p : paths) {
        printf("   %3d kS/s, %4.0f kHz     ", p.rate / 1000, p.bw / 1000);
        for (double c : levels) {
            auto r = decode(receive(noisy(clean, c), p.rate, p.bw), p.rate, "DFM09", "514835");
            const int n = hits(r, 20);
            printf("%6d", n);
            worst = std::min(worst, n);
            if (c == 50 && p.rate == 48000 && p.bw == 15000) at50 = n;
        }
        printf("\n");
    }
    CHECK(at50 >= 18 && worst >= 0, "48 kS/s, 15 kHz, C/N0 50 dBHz (SNR 8 dB): %d von 20, nirgends falsche Werte", at50);

    // ---- no signal: 10 minutes of discriminator noise
    {
        auto nz = noiseOnly(600, 15000, 7);
        DfmDecoder d(rate);
        d.feed(nz.data(), nz.size());
        CHECK(d.frames() == 0 && d.syncs() == 0, "10 min Rauschen: %ld Rahmen, %ld Rahmenanfänge", d.frames(), d.syncs());
    }
    printf(fails ? "DFM TEST FAILED (%d)\n" : "sonde_dfm: all checks passed\n", fails);
    return fails ? 1 : 0;
}
