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
        // the first position of a run waits for the next second to confirm it (the format has no checksum)
        bool ok = f.hasPos ? std::fabs(f.lat - latOf(sec)) < 1e-6 && std::fabs(f.lon + 11.5) < 1e-6 && std::fabs(f.alt - altOf(sec)) < 0.01 : i == 0;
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

// Half-bit symbols of a real DFM-09 in flight, 8 per byte, first symbol in the highest bit: the
// stretch from symbol 21280 on of https://rfhead.net/sondes/samples/dfm_unknown.bin, the sample
// of issue 16 of github.com/rs1729/RS, where its serial is named as 17008907.
static const int kPublishedDfmSymbols = 19240;
static const char* kPublishedDfm =
    "ad2accb34acb2d54d4b334b4d4d52b35554b54d55334ad5555354ab52d52b4cab4acd3352aacd3554b54acd4d4cab535"
    "4b554d4d352b2cd2cacad532b2ccb4acaccd5354cd4cad2aaacd355354d532acd32d2b3534b533332b5553352d2aab33"
    "55553352b32b4d33352b32ab32d355333332b35555554b32d553352d54ab335533552cd2b2cb35552acd4d4cad2acacd"
    "55352d32cb4cb34ccd4ad354cd334d2b34d552acd554cad53534ab4d5552d54d3555532cb534d553555554b53554acd5"
    "554d55554b4cd552b355552d4d552d334d4cad2acd4b4ad4b2ab4ab4b4ad2b2d553554b34b4b554ad4d4d554cd54b4d3"
    "4d532aaaccccab34d2d2acd54ad4ccd34cb4d5532ccab4b353352ccb2cb2b52aacacb54b534ccd4cad2accb54ab32cb4"
    "ccb354b534d2ab34d32b55532b53354d52cb4cd4cacb4d52d532d2d4cb32b32d4cd4d54d535553352d54d54d4ab53352"
    "acccb4ab52d52accb355334ccd4cad2acd552aab2d4d2d4ccb2cd334ad4aacd4d4cab5352b554d55352b2ad2cacb5532"
    "b2ccb4acaccd5354d4d54cccccaccccd54cad4cacb4ad54d4b4cacad2d54d2accacd4d4cad2acacb54d52cd2cb4cd54c"
    "ad4d334cccd4d54aaacccd4d5552aad554d4cb332cad3554ccab34caaacd4d334d2b34d552acd554cad53534ab4d5552"
    "d54d3555532cb534cd4cad2acd4d4ab4b34b4d34acad332d55355553555554b53554acd5554b55554accd552d3555535"
    "4d552d3354b352cb554d54d4d334cd5534d34d4b2aaacb2cab32aad2ad534d4cad2accad4aab2b54d4b34cb52cd54b2c"
    "cacb4d534d555552ccaab54b4b354b4d2cad554aaaccad4b4b4ad33353532ad2b54b33334d34aacb5553553352b4cd53"
    "332cacaacd4cad2acacad33552d32aad4b4d332acacad552d35555552d534d4d4b4b2b52b34ab4ad33552d54d354cd4c"
    "acd5554ab5352b552d35333334d34acad552d2ccacd4cccd4d4acd4cad2acacb54cd2d52d54cb34d2d4ad34b33332b55"
    "53352d2aab3355555352b3334d33332b32aab2d355333332b35555554b32d553352d54ab335533552cd2b2cb35552acd"
    "4d4cad2acd4b4aacb32b4cb4aaad2b2d3534d552d55554d53554b4d5554d55554b4cd552b355552d4d552b3354b3534b"
    "554b54d4d354cd552cd34d532aaacb4cab3352d2ad2d4d4cad2accab4acb2ad4cab334b4b4d32b2d4ad2ccd34d34d552"
    "accab52d5335554b2cacd52aaad4b54b334cd32d55532ab3354ad2d34d34cccb4ad2d53352d4ccaaab2caad2cd4cad2a"
    "d54cd335554ccd52acccb52b4d355555535555552d52d5554b4b3552aaccb4aab2d52d2cab54b54aacd4d4cab5354b54"
    "d4d5334b4cd34b4b5552d2acad2d2ccd3532cd4cad2acacb54b52b32cb4cb34d554cb35554d54cccccaccccd54cad4ca"
    "cb4ad54d4b4cacad2d54d2accacd4cd4d54aaacccd4d5552aad554d4cb332cad3554ccab34caaacd4d4cad2acd4d4aac"
    "b32b4b34b4ad4b2cb5354d334d2b34d552acd554cad53534ab4d5552d54d3555532cb534d555553555554d5555535555"
    "54d555553555554d555553555554cd4cad2accd34b4b2cb4b2b2d2b34cccab32d552d55554d53554b4d5554b55554acc"
    "d552d35555354d552b3354b34ccb554cd4d4d334cd552cd34d4b2aaacd2cab334ad2ad334d4cad2ad4accab334d55554"
    "b4cad33555534acb4cd34ad535552caab4d54b354cccacab352aad54ad4acb4ad32ad2d32d32d54b2b334cd4b4cb3355"
    "552b5334cab34b2cb2aacd4cad2acaab54cd2ab2d4cccb4d4d4cb34cd553535555554d52cd554b2b2d52b34b34ad5355"
    "2cccd354ab4cacd2d2cab4d4cb553535332b2cd34acb5552d2acacb4accd4b4acd4cad2acd4b4aacb32b4ab4b2ad4b2c"
    "b534b3332b5553352d2aab335355535333334d53332b2aaab2d355333333335553554ab33553555354ab2ad533552cd3"
    "32ab353534cd4d4cad2acccb4b4b2cd4b332d2b32ccd4b355552d55554d53554acd5554d55554accd552d355552d4d55"
    "2d3354b34d4b554ad4d4d334cd5534d34d552aaaccccab32b2d2ad554d4cad2ad4b4d333534d35352d55554ad5534ad5"
    "4cd34b355554ccb2b4cb4d3552cd2caad52aacb4ad4ad54ad35553533532d54cb3334b54accacad35552d2d4d54b332d"
    "2aaccd4cad2acab555552b32aacd4d4ab554b354d555535553552d534d554b333552b54cb4ab52d52d4cab54b34aacd5"
    "554ab5554b552d2d332b2cd34d4cd553532cacacb4cd4b4acd4cad2acd4d4aacb2ab4d34b4ad4b2d353354d54cccccac"
    "cccd54cad4cacb4ad54d4b4cacad2d54d2accacd4cd4d54aaacccd4d5552aad554d4cb332cad3554ccab34caaacd4d4c"
    "ad2acccb4b532b54b332acb2cccd2b2acd334d2b34d552acd554cad53534ab4d5552d54d3555532cb534d55555355555"
    "4d555553555554d555553555554d555553555554cd4cad2ab53554b52ad52d5334ccb34accad5552d55554d53554acd5"
    "554b55554b4cd552b35555354d552d3354b354cb554cd4d4d354cd54b4d34d2b2aaad32cab34aad2ad4b4d4cad2acad3"
    "53553352d54cb54acd55334ccaccccd34b34d554acaab53555352b4cacb2d4caaad4ad4aab54d34ad2d33532b54cab2b"
    "4b32b2cad2d4d5533334d52b4b2d52aacd4cad2acd4d4ab4b2cb4ab4aaad2b2cb5335552d2d553354d52cd554b4d2b52"
    "b34ab4ab53552cd4d354cb4aacd4d4cab5352b54b4ad335554d34acb5552b2ccad5554cd2d2acd4cad2accd54ab32d54"
    "b4b2aab34ccaab2b33332b5553352d2aab3353553353332b4d53352b2aab32d3553332b2b35533354b534d532b4d54ab"
    "2b5533554cd2cad3354d2acd4d4cad2ab4ad52d52cccd5352d54d534ccb55552d55554b53554b4d5554d55554accd552"
    "b35555354d552d3354b3554b554b54d4d334cd54acd34d352aaad34cab3532d2ad2d4d4cad2acab3532d3552d34cd34a"
    "ad53534b4acd4ad34d35555534d2b5534b35334aacb2b54aaad4d54aab4ad355555332b2b54d4ad34aacd2cab553554a"
    "b334d34ab32d2ccacd4cad2acd4b4ab4b2cb4ab4aaad332cd532d54d54d55554cd53552d4b4b3352b2cd34aab2b52cac"
    "b354b554acd5554ab5354b54b4b5334b4cd34d4d5553334cad3534cd2b2ccd4cad2accd34ab32ad4b2b2cab2d4cb4b34"
    "d4d54cccccaccccd54cad4cacb4ad54d4b4cacad2d54d2accacd4cd4d54aaacccd4d5552aad554d4cb332cad3554ccab"
    "34caaacd4d4cad2aad55355354d5332cd533534cd5534d334d2b34d552acd554cad53534ab4d5552d54d3555532cb534"
    "d552d55554b53554b4d5554b55554b4cd552d355552d4d552d334d4cad2acab5534d32d2cccccd4aad555352d4b34ccb"
    "554d54d4d3";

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

    {
        // three wrong bits in the code word of the second-highest latitude nibble (frame 10, second 2):
        // Hamming (8,4) takes it as another nibble, 1.7 degrees off. That position is never reported.
        auto r = decode(ideal(transmit(dfm09, 45, [](int f, std::vector<uint8_t>& bits, bool&) {
            if (f == 10) for (int j = 0; j < 3; j++) bits[72 + 13 * j + 1] ^= 1;
        }), 2500, rate), rate, "DFM09", "514835");
        int far = 0, withPos = 0;
        for (auto& f : r.got) { withPos += f.hasPos; far += f.hasPos && std::fabs(f.lat - latOf(f.frame)) > 0.01; }
        CHECK(far == 0 && withPos >= 7, "drei Bitfehler in einem Codewort der Breite: falsche Position nie gemeldet (%d falsch, %d mit Position)", far, withPos);
    }

    {
        // after the burst: the sonde falls at 60 m/s and only one second in ten is heard. Each fix lies
        // 600 m below the one before, which fits the time between them: positions are still reported.
        altRate = -60;
        auto r = decode(ideal(transmit(dfm09, 540, [](int f, std::vector<uint8_t>&, bool& drop) {
            int id, sec, id2, sec2;
            packetAt(Sonde(), 2 * f, id, sec);
            packetAt(Sonde(), 2 * f + 1, id2, sec2);
            drop = sec % 10 != 0 || sec2 != sec;
        }), 2500, rate), rate, "DFM09", "514835");
        altRate = 5.25;
        int withPos = 0, wrong = 0;  // packet 8 (satellites) is lost with the frames around it
        for (auto& f : r.got) {
            withPos += f.hasPos;
            wrong += f.hasPos && (std::fabs(f.lat - latOf(f.frame)) > 1e-6 || std::fabs(f.alt - (12000 - 60.0 * f.frame)) > 0.01);
        }
        CHECK(wrong == 0 && r.got.size() >= 10 && withPos == (int)r.got.size() - 1,
              "Fall nach dem Platzen, 60 m/s, nur jede zehnte Sekunde gehört: %d von %zu Sekunden mit Position (die erste wartet)", withPos, r.got.size());
    }

    {
        // ten minutes without reception, then a single second whose latitude has three wrong bits in
        // the code word of its third nibble (Hamming takes another nibble, tens of km off). The window
        // grows for one minute at most, so this fix is not reported; the next ones are again once
        // they confirm each other.
        auto r = decode(ideal(transmit(dfm09, 2750, [](int f, std::vector<uint8_t>& bits, bool& drop) {
            int id, sec, id2, sec2;
            packetAt(Sonde(), 2 * f, id, sec);
            packetAt(Sonde(), 2 * f + 1, id2, sec2);
            auto heard = [](int t) { return t < 10 || (t >= 600 && t <= 610); };
            drop = !heard(sec) || !heard(sec2);
            if (!drop && sec == 600 && id == 2) for (int j = 0; j < 3; j++) bits[72 + 13 * j + 2] ^= 1;
        }), 2500, rate), rate, "DFM09", "514835");
        int far = 0, after = 0;
        for (auto& f : r.got) {
            const int sec = f.frame < 10 ? f.frame : f.frame + 512;  // the frame counter has 8 bits
            far += f.hasPos && std::fabs(f.lat - latOf(sec)) > 0.001;
            after += f.hasPos && sec > 601;
        }
        CHECK(far == 0 && after >= 8, "zehn Minuten ohne Empfang, dann eine falsche Breite: nicht gemeldet (%d falsch), danach %d Sekunden mit Position", far, after);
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

    // ---- a real sonde: 34 frames; the serial comes in two halves with the last channel of the configuration
    {
        Symbols sym;
        unsigned b;
        for (const char* s = kPublishedDfm; s[0] && s[1] && sscanf(s, "%2x", &b) == 1; s += 2)
            for (int i = 7; i >= 0; i--) sym.push_back((b >> i) & 1);
        sym.resize(kPublishedDfmSymbols);
        DfmDecoder d(rate);
        auto disc = ideal(sym, 2500, rate);
        d.feed(disc.data(), disc.size());
        auto got = d.poll();
        bool ok = got.size() == 7;
        int unnamed = 0;
        double worst = 0;
        for (size_t i = 0; ok && i < got.size(); i++) {
            unnamed += got[i].serial.empty();
            // the first position waits for the second that confirms it
            ok = got[i].hasPos == (i > 0) && got[i].frame == 246 + (int)i && got[i].sats == 9 && (got[i].serial.empty() ? got[i].type == "DFM" : i == 6);
            // one second apart: the height grows by the climb rate
            if (i) worst = std::max(worst, std::fabs(got[i].alt - got[i - 1].alt - (got[i].vU + got[i - 1].vU) / 2));
        }
        ok = ok && unnamed == 6 && got[6].type == "DFM09" && got[6].serial == "17008907" && std::fabs(got[6].lat - 49.54706) < 1e-5 && std::fabs(got[6].lon - 7.70103) < 1e-5 &&
             std::fabs(got[6].alt - 11243.7) < 0.1 && worst < 0.5;
        CHECK(ok, "echte DFM-09 (rs1729/RS, Issue 16): %zu von 7 Sekunden, %d davon ohne Serie, dann %s %s, Höhe gegen Steigrate höchstens %.2f m daneben, %ld Rahmenanfänge",
              got.size(), unnamed, got.empty() ? "-" : got.back().type.c_str(), got.empty() ? "-" : got.back().serial.c_str(), worst, d.syncs());
    }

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
