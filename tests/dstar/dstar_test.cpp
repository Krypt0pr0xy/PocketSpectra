// D-STAR host test: own transmitter (dstar_tx.h) as u8 I/Q -> AnalogRx NFM -> DstarDecoder behind
// the receiver's signalling sink, as in the app. Checks the constants against the references'
// tables, the header with all fields, slow data (text, header for late entry, GPS lines), the
// end of a transmission, frequency offset, both polarities, clock error, noise (table), bit
// errors in the header (never a wrong callsign), noise alone, and that DMR and dPMR signals do
// not start it and its signal does not start their decoders. The voice: every frame's 72 bits reach
// the codec callback in mbelib's frame as dsd-fme lays them out, with the header and on late entry;
// fast data and a header marked as data hand over nothing.
// Usage: dstar_test [DMR recordings]     (.wav / .f32 written by tests/dmr/dmr_test --samples <dir>)
//        dstar_test --filters [Hz [n]]   header success by channel filter width and noise
//        dstar_test --noise <minutes>    syncs and events in noise alone
#include "dv_signal.h"
#include "dstar_tx.h"
#include <array>

static std::mt19937 rng(11);
constexpr int kBw = 8000;  // the app's "Auto" for D-STAR (Radio.kt voiceFilter)

struct Heard {
    std::vector<DstarDecoder::Event> ev;
    long syncs = 0;
    float dcHz = 0;  // syncDc() in Hz: the carrier's offset at the last sync
    Others others;
    const DstarDecoder::Event* last(DstarDecoder::Event::Kind k) const {
        for (size_t i = ev.size(); i-- > 0;) if (ev[i].kind == k) return &ev[i];
        return nullptr;
    }
};

static Heard hear(const std::vector<uint8_t>& cu8, int bw = kBw, bool others = false) {
    DstarDecoder dec;
    Heard h;
    receive(cu8, bw, [&](const float* x, size_t n) { dec.feed(x, n); }, [&] { for (auto& e : dec.poll()) h.ev.push_back(e); }, others ? &h.others : nullptr);
    h.syncs = dec.syncs();
    h.dcHz = dec.syncDc() * 10000.f;
    return h;
}

// A whole transmission as bits: [bit sync, frame sync, header,] superframes with slow data, [end];
// the voice bits of its frames into *voice
static std::vector<uint8_t> transmission(const std::vector<uint8_t>& hdr, const std::vector<uint8_t>& blocks, int superframes, bool withHeader = true,
                                         bool withEnd = true, std::vector<std::array<uint8_t, 72>>* voice = nullptr) {
    DstarTx tx;
    tx.rng.seed(rng());
    if (withHeader) { tx.bitSync(); tx.frameSync(); tx.sendHeader(hdr); }
    size_t at = 0;
    tx.superframes(superframes, blocks, &at);
    if (withEnd) tx.end();
    if (voice) *voice = tx.voice;
    return tx.bits;
}

// dsd-fme / dsd dstar_const.h: voice bit i as sent goes to mbelib's ambe_fr[dW[i]][dX[i]]
static const int kDW[72] = {0, 0, 3, 2, 1, 1, 0, 0, 1, 1, 0, 0, 3, 2, 1, 1, 3, 2, 1, 1, 0, 0, 3, 2, 0, 0, 3, 2, 1, 1, 0, 0, 1, 1, 0, 0,
                            3, 2, 1, 1, 3, 2, 1, 1, 0, 0, 3, 2, 0, 0, 3, 2, 1, 1, 0, 0, 1, 1, 0, 0, 3, 2, 1, 1, 3, 3, 2, 1, 0, 0, 3, 3};
static const int kDX[72] = {10, 22, 11, 9, 10, 22, 11, 23, 8, 20, 9, 21, 10, 8, 9, 21, 8, 6, 7, 19, 8, 20, 9, 7, 6, 18, 7, 5, 6, 18, 7, 19, 4, 16, 5, 17,
                            6, 4, 5, 17, 4, 2, 3, 15, 4, 16, 5, 3, 2, 14, 3, 1, 2, 14, 3, 15, 0, 12, 1, 13, 2, 0, 1, 13, 0, 12, 10, 11, 0, 12, 1, 13};
using Frame = std::array<char, 96>;
static Frame refFrame(const std::array<uint8_t, 72>& v) {
    Frame f{};
    for (int i = 0; i < 72; i++) f[(size_t)(24 * kDW[i] + kDX[i])] = (char)v[(size_t)i];
    return f;
}
struct Spoken { std::vector<Frame> frames; int firsts = 0; bool firstAtStart = false; };
// the frames the decoder hands to the codec for a signal
static Spoken speak(const std::vector<uint8_t>& cu8) {
    DstarDecoder dec;
    Spoken out;
    dec.setVoiceSink([&](const char f[4][24], bool first) {
        Frame x;
        memcpy(x.data(), f, 96);
        if (first) { out.firsts++; out.firstAtStart = out.frames.empty(); }
        out.frames.push_back(x);
    });
    receive(cu8, kBw, [&](const float* x, size_t n) { dec.feed(x, n); }, [&] { dec.poll(); });
    return out;
}
// the frames handed over are sent[from..] (each as dsd-fme lays it out), in order, nothing else
static bool sameFrames(const Spoken& s, const std::vector<std::array<uint8_t, 72>>& sent, size_t from) {
    if (from + s.frames.size() > sent.size()) return false;
    for (size_t i = 0; i < s.frames.size(); i++) if (s.frames[i] != refFrame(sent[from + i])) return false;
    return true;
}

static std::string nmea(const std::string& body) {
    int sum = 0;
    for (char c : body) sum ^= (uint8_t)c;
    char t[8];
    snprintf(t, sizeof t, "*%02X", sum);
    return "$" + body + t;
}
static std::string dprs(const std::string& packet) {
    std::string p = packet + "\r";
    char t[16];
    snprintf(t, sizeof t, "$$CRC%04X,", DstarDecoder::crc(reinterpret_cast<const uint8_t*>(p.data()), p.size()));
    return t + packet;
}

static const std::vector<uint8_t> kHdr = DstarTx::header("DB0XYZ G", "DB0XYZ B", "CQCQCQ  ", "N0CALL  ", "ID51", 0x40);
static bool isHdr(const DstarDecoder::Event& e) {
    return e.header && e.rpt2 == "DB0XYZ G" && e.rpt1 == "DB0XYZ B" && e.ur == "CQCQCQ  " && e.my == "N0CALL  " && e.suffix == "ID51" && e.flag[0] == 0x40;
}

// header success by filter width and noise: how "Auto" was chosen
static int filters(double ferr, int count) {
    printf("Kopf gelesen von %d, Ablage %.0f Hz (Rauschen je I/Q-Komponente bei Träger 0,5 und 240 kS/s)\n   Filter     0.10  0.20  0.30  0.40  0.50  0.60\n", count, ferr);
    for (int bw : {6250, 8000, 10000, 12500}) {
        printf("   %5d Hz ", bw);
        for (float noise : {0.10f, 0.20f, 0.30f, 0.40f, 0.50f, 0.60f}) {
            int ok = 0;
            for (int i = 0; i < count; i++) {
                Heard h = hear(fmIq(gmsk(transmission(kHdr, {}, 1), kFs), ferr, noise, rng), bw);
                ok += !h.ev.empty() && isHdr(h.ev[0]);
            }
            printf(" %4d ", ok);
        }
        printf("\n");
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 2 && std::string(argv[1]) == "--filters") return filters(argc > 2 ? atof(argv[2]) : 0, argc > 3 ? atoi(argv[3]) : 40);
    if (argc == 3 && std::string(argv[1]) == "--noise") {
        // minutes of noise alone (not part of the test run: for the numbers in the documentation)
        DstarDecoder dec;
        size_t events = 0;
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(kOff);
        rx.setDemod(Demod::NFM, kBw);
        rx.setSquelch(-200.f);
        rx.setSignallingSink([&](const float* x, size_t n) { dec.feed(x, n); });
        std::normal_distribution<float> nd(0, 0.3f);
        std::vector<uint8_t> cu8(65536);
        for (long left = (long)(atof(argv[2]) * 60 * AnalogRx::kNarrowRate * 2); left > 0; left -= (long)cu8.size()) {
            for (auto& v : cu8) v = (uint8_t)std::clamp((int)lrint(127.4 + 100 * nd(rng)), 0, 255);
            rx.onSamples(cu8.data(), cu8.size());
            events += dec.poll().size();
            ao.L.clear(); ao.R.clear();
        }
        printf("%s Minuten Rauschen: %zu Ereignisse, %ld Syncs\n", argv[2], events, dec.syncs());
        return 0;
    }

    // ---- constants against the references' tables
    {
        uint8_t seq[88];
        DstarDecoder::scrambler(seq, 88);
        // MMDVM DStarRX.cpp SCRAMBLE_TABLE_RX (octets, low bit first)
        static const uint8_t ref[11] = {0x70, 0x4F, 0x93, 0x40, 0x64, 0x74, 0x6D, 0x30, 0x2B, 0xE7, 0x2D};
        bool ok = true;
        for (int i = 0; i < 88; i++) ok = ok && seq[i] == ((ref[i >> 3] >> (i & 7)) & 1);
        CHECK(ok && !memcmp(DstarDecoder::kSlowScramble, ref, 3), "Scrambler x^7+x^4+1: die ersten 11 Oktette wie MMDVM SCRAMBLE_TABLE_RX (70 4F 93 40 64 74 6D 30 2B E7 2D)");
        // MMDVM DStarRX.cpp INTERLEAVE_TABLE_RX, entry i = (octet, bit from the top): place 8 x octet + bit
        static const int pairs[][2] = {{0, 0}, {1, 24}, {2, 48}, {27, 648}, {28, 1}, {29, 25}, {224, 8}, {225, 32}, {336, 12}, {337, 36}, {362, 636}, {363, 13}, {659, 647}};
        ok = true;
        std::array<bool, 660> seen{};
        for (auto& p : pairs) ok = ok && DstarDecoder::interleave(p[0]) == p[1];
        for (int i = 0; i < 660; i++) seen[(size_t)DstarDecoder::interleave(i)] = true;
        for (bool s : seen) ok = ok && s;
        CHECK(ok, "Verschachtelung: 13 Stichproben wie MMDVM INTERLEAVE_TABLE_RX, alle 660 Plätze genau einmal");
        // CRC-16/X-25 (check value of the catalogue) = MMDVM CCITT_TABLE with 0xFFFF and inversion
        CHECK(DstarDecoder::crc(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0x906E, "CRC: Prüfwert 0x906E für \"123456789\" (CRC-16/X-25)");
        // dsd-fme sync strings, '1' = positive, '3' = negative deviation
        auto word = [](const char* s) { uint32_t w = 0; for (; *s; s++) w = w << 1 | (*s == '3'); return w; };
        CHECK(word("131313131333133113131111") == DstarDecoder::kFrameSync && word("313131313133131113313111") == DstarDecoder::kDataSync,
              "Sync-Wörter wie dsd-fme (Kopf 131313131333133113131111, Daten 313131313133131113313111) und MMDVM (0x557650, 0xAAB468)");
        // MMDVMHost DStarDefines.h: filler 66 66 66 goes out as 16 29 F5; end pattern 55 55 55 55 C8 7A low bit first
        uint64_t e = 0;
        static const uint8_t endBytes[6] = {0x55, 0x55, 0x55, 0x55, 0xC8, 0x7A};
        for (int i = 0; i < 48; i++) e = e << 1 | ((endBytes[i >> 3] >> (i & 7)) & 1);
        CHECK((0x66 ^ DstarDecoder::kSlowScramble[0]) == 0x16 && (0x66 ^ DstarDecoder::kSlowScramble[1]) == 0x29 && (0x66 ^ DstarDecoder::kSlowScramble[2]) == 0xF5 && e == DstarDecoder::kEndSync,
              "Slow-Data-Scrambler (Füllung 66 66 66 -> 16 29 F5) und Endmuster (55 55 55 55 C8 7A) wie MMDVMHost");
    }

    // ---- GPS lines
    {
        double la = 0, lo = 0;
        bool gga = DstarDecoder::gpsLine(nmea("GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,"), &la, &lo);
        bool ok = gga && std::fabs(la - 48.1173) < 1e-4 && std::fabs(lo - 11.516667) < 1e-4;
        bool rmc = DstarDecoder::gpsLine(nmea("GPRMC,123519,A,3351.650,S,15112.550,W,022.4,084.4,230394,003.1,W"), &la, &lo);
        ok = ok && rmc && std::fabs(la + 33.860833) < 1e-4 && std::fabs(lo + 151.209167) < 1e-4;
        // the two sentences everybody quotes, with the checksums as published
        ok = ok && DstarDecoder::gpsLine("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47", &la, &lo);
        ok = ok && DstarDecoder::gpsLine("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A", &la, &lo);
        CHECK(ok, "NMEA: $GPGGA und $GPRMC mit Prüfsumme -> Position (48,1173 N 11,5167 E; 33,8608 S 151,2092 W)");
        bool bad = DstarDecoder::gpsLine("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*46", &la, &lo)
                || DstarDecoder::gpsLine("$GPGGA,123519,4907.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47", &la, &lo)
                || DstarDecoder::gpsLine(nmea("GPGGA,123519,4807.038,N,01131.000,E,0,00,,,M,,M,,"), &la, &lo)
                || DstarDecoder::gpsLine(nmea("GPRMC,123519,V,4807.038,N,01131.000,E,,,230394,,"), &la, &lo)
                || DstarDecoder::gpsLine(nmea("GPGGA,123519,9907.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,"), &la, &lo)
                || DstarDecoder::gpsLine(nmea("GPGGA,123519,,,,,1,08,,,M,,M,,"), &la, &lo) || DstarDecoder::gpsLine("", &la, &lo) || DstarDecoder::gpsLine("$", &la, &lo)
                || DstarDecoder::gpsLine("$*", &la, &lo) || DstarDecoder::gpsLine("$$CRC", &la, &lo) || DstarDecoder::gpsLine("$$CRC0000,", &la, &lo);
        CHECK(!bad, "NMEA: falsche Prüfsumme, veränderte Ziffer, kein Fix, Breite 99°, leere Felder, Bruchstücke -> keine Position");
        bool d1 = DstarDecoder::gpsLine(dprs("N0CALL-7>API51,DSTAR*:!4903.50N/07201.75W>D-STAR test"), &la, &lo);
        ok = d1 && std::fabs(la - 49.058333) < 1e-4 && std::fabs(lo + 72.029167) < 1e-4;
        bool d2 = DstarDecoder::gpsLine(dprs("N0CALL-7>API51,DSTAR*:/092345z3351.65S/15112.55E-"), &la, &lo);
        ok = ok && d2 && std::fabs(la + 33.860833) < 1e-4 && std::fabs(lo - 151.209167) < 1e-4;
        std::string broken = dprs("N0CALL-7>API51,DSTAR*:!4903.50N/07201.75W>D-STAR test");
        broken[30] ^= 1;
        bad = DstarDecoder::gpsLine(broken, &la, &lo) || DstarDecoder::gpsLine(dprs("N0CALL-7>API51,DSTAR*:>status text"), &la, &lo)
           || DstarDecoder::gpsLine(dprs("N0CALL-7>API51,DSTAR*:!49  .  N/072  .  W>"), &la, &lo) || DstarDecoder::gpsLine(dprs("N0CALL>API51:!"), &la, &lo);
        CHECK(ok && !bad, "D-PRS: \"$$CRC\"-Zeile mit und ohne Zeitstempel -> Position; CRC falsch, Statustext, Leerstellen statt Ziffern -> keine");
    }

    // ---- a whole transmission: header, text, GPS, header again in the slow data, end pattern
    const std::string kText = "Pocket Spectra Test ";
    std::vector<uint8_t> blocks;
    DstarTx::text(blocks, kText);
    DstarTx::pad(blocks);
    DstarTx::headerBlocks(blocks, kHdr);
    // a radio sends GGA and RMC together: the second sentence confirms the first
    DstarTx::gps(blocks, nmea("GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,") + "\r\n" +
                             nmea("GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W") + "\r\n" + "N0CALL  ,D-STAR GPS-A   \r\n");
    DstarTx::pad(blocks);
    DstarTx::headerBlocks(blocks, kHdr);
    {
        Heard h = hear(fmIq(gmsk(transmission(kHdr, blocks, 8), kFs), 0, 0.02f, rng), kBw, true);
        const auto* end = h.last(DstarDecoder::Event::End);
        bool ok = h.ev.size() >= 3 && h.ev[0].kind == DstarDecoder::Event::Start && isHdr(h.ev[0]) && h.ev[0].text.empty() && !h.ev[0].position;
        ok = ok && end && end == &h.ev.back() && isHdr(*end) && end->text == kText && end->position && std::fabs(end->latitude - 48.1173) < 1e-4 && std::fabs(end->longitude - 11.516667) < 1e-4;
        CHECK(ok && h.ev.size() == 4, "Gespräch: Kopf (RPT2 DB0XYZ G, RPT1 DB0XYZ B, UR CQCQCQ, MY N0CALL /ID51, Flag 40), Text \"%s\", Position %.4f %.4f, Ende am Endmuster; %zu Ereignisse",
              end ? end->text.c_str() : "", end ? end->latitude : 0, end ? end->longitude : 0, h.ev.size());
        CHECK(h.syncs == 9, "Sync-Zähler für die Kanalsuche: %ld (1 Kopf-Sync + 8 Daten-Syncs)", h.syncs);
        CHECK(h.others.dmrSyncs == 0 && h.others.dmrEvents == 0, "DMR-Decoder bleibt bei D-STAR still: %ld Syncs, %zu Ereignisse", h.others.dmrSyncs, h.others.dmrEvents);
        // The dPMR decoder looks at 12 symbols of 2400 Bd, i.e. every second bit of this signal, and
        // finds its FS2 in the voice bits by chance; the frame's own checks must turn it down
        CHECK(h.others.dpmrSyncs == 0 && h.others.dpmrEvents == 0, "dPMR-Decoder bleibt bei D-STAR still: %ld geprüfte Rahmen, %zu Ereignisse", h.others.dpmrSyncs, h.others.dpmrEvents);
    }
    // NMEA has only an 8-bit XOR: two errors in the same bit of two characters pass it. A position
    // from NMEA is shown once a second sentence of the transmission confirms it (within 2 km)
    {
        const std::string good = nmea("GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,");
        std::string bad = good;  // '4' -> '5' and '8' -> '9' in the latitude: XOR unchanged, 11 degrees off
        bad[14] ^= 1; bad[15] ^= 1;
        double la, lo;
        const bool passes = DstarDecoder::gpsLine(bad, &la, &lo) && std::fabs(la - 59.1173) < 0.01;
        std::vector<uint8_t> one, mixed;
        DstarTx::gps(one, good + "\r\n");
        DstarTx::pad(one);
        DstarTx::gps(mixed, bad + "\r\n" + good + "\r\n" + nmea("GPRMC,123520,A,4807.040,N,01131.002,E,022.4,084.4,230394,003.1,W") + "\r\n");
        DstarTx::pad(mixed);
        Heard h1 = hear(fmIq(gmsk(transmission(kHdr, one, 4), kFs), 0, 0.02f, rng));
        Heard h2 = hear(fmIq(gmsk(transmission(kHdr, mixed, 6), kFs), 0, 0.02f, rng));
        bool anyPos1 = false, wrong = false;
        for (auto& e : h1.ev) anyPos1 |= e.position;
        for (auto& e : h2.ev) wrong |= e.position && std::fabs(e.latitude - 48.1173) > 0.01;
        const auto* end = h2.last(DstarDecoder::Event::End);
        CHECK(passes && !anyPos1 && !wrong && end && end->position && std::fabs(end->latitude - 48.1173) < 0.001,
              "NMEA: Satz mit zwei sich aufhebenden Fehlern besteht die Prüfsumme (%s), wird aber nie gezeigt; ein einzelner Satz noch nicht; zwei passende: %.4f %.4f",
              passes ? "ja" : "nein", end ? end->latitude : 0, end ? end->longitude : 0);
    }
    // A radio that sends one NMEA sentence per over: the next over of the same callsign (header with
    // a correct CRC) confirms it; another callsign's sentence and a far-off sentence do not
    {
        const std::string good = nmea("GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,");
        std::string bad = good;  // XOR unchanged, 11 degrees off
        bad[14] ^= 1; bad[15] ^= 1;
        const auto other = DstarTx::header("DB0XYZ G", "DB0XYZ B", "CQCQCQ  ", "DL1ABC  ", "    ", 0x40);
        auto over = [](const std::vector<uint8_t>& hdr, const std::string& line) {
            std::vector<uint8_t> b;
            DstarTx::gps(b, line + "\r\n");
            DstarTx::pad(b);
            return transmission(hdr, b, 4);
        };
        std::vector<uint8_t> bits;
        auto add = [&](const std::vector<uint8_t>& t) { bits.insert(bits.end(), t.begin(), t.end()); };
        add(over(other, bad));   // 1: DL1ABC, a damaged sentence
        add(over(other, good));  // 2: DL1ABC, the right place: does not fit the damaged one
        add(over(kHdr, good));   // 3: N0CALL, first sentence
        add(over(kHdr, good));   // 4: N0CALL, the next over confirms it
        Heard h = hear(fmIq(gmsk(bits, kFs), 0, 0.02f, rng));
        std::vector<const DstarDecoder::Event*> ends;
        for (auto& e : h.ev) if (e.kind == DstarDecoder::Event::End) ends.push_back(&e);
        bool ok = ends.size() == 4 && !ends[0]->position && !ends[1]->position && !ends[2]->position && ends[3]->position &&
                  std::fabs(ends[3]->latitude - 48.1173) < 0.001 && ends[3]->my == "N0CALL  ";
        CHECK(ok, "NMEA, ein Satz pro Durchgang: der nächste Durchgang desselben Rufzeichens bestätigt ihn (%zu Durchgänge, Positionen %d%d%d%d)",
              ends.size(), ends.size() > 0 && ends[0]->position, ends.size() > 1 && ends[1]->position, ends.size() > 2 && ends[2]->position, ends.size() > 3 && ends[3]->position);
    }
    // D-PRS position on the air
    {
        std::vector<uint8_t> b;
        DstarTx::gps(b, dprs("N0CALL-7>API51,DSTAR*:!4903.50N/07201.75W>D-STAR test") + "\r");
        Heard h = hear(fmIq(gmsk(transmission(kHdr, b, 3), kFs), 0, 0.02f, rng));
        const auto* end = h.last(DstarDecoder::Event::End);
        CHECK(end && end->position && std::fabs(end->latitude - 49.058333) < 1e-4 && std::fabs(end->longitude + 72.029167) < 1e-4, "D-PRS-Zeile im Slow Data -> Position 49,0583 N 72,0292 W");
    }
    // late entry: the receiver comes in after the header
    {
        Heard h = hear(fmIq(gmsk(transmission(kHdr, blocks, 8, false), kFs), 0, 0.02f, rng));
        bool ok = h.ev.size() >= 2 && h.ev[0].kind == DstarDecoder::Event::Start && !h.ev[0].header && h.ev[0].my.empty();
        const auto* end = h.last(DstarDecoder::Event::End);
        ok = ok && end && isHdr(*end) && end->position;
        size_t firstHdr = 0;
        while (firstHdr < h.ev.size() && !h.ev[firstHdr].header) firstHdr++;
        CHECK(ok && firstHdr == 1, "Späteinstieg (ohne Kopf): Beginn nach dem zweiten Daten-Sync ohne Rufzeichen, Rufzeichen aus dem Kopf im Slow Data, Position");
        // only header blocks: the first complete one starts the call at once
        std::vector<uint8_t> b;
        DstarTx::headerBlocks(b, kHdr);
        h = hear(fmIq(gmsk(transmission(kHdr, b, 3, false), kFs), 0, 0.02f, rng));
        CHECK(!h.ev.empty() && h.ev[0].kind == DstarDecoder::Event::Start && isHdr(h.ev[0]), "Späteinstieg: der Kopf im ersten Superframe beginnt das Gespräch mit Rufzeichen");
        // a slow data header with a wrong CRC is not shown
        std::vector<uint8_t> wrong = kHdr;
        wrong[28] ^= 0x04;
        b.clear();
        DstarTx::headerBlocks(b, wrong);
        b.insert(b.end(), b.begin(), b.begin() + 60);
        b.insert(b.end(), b.begin(), b.begin() + 60);
        h = hear(fmIq(gmsk(transmission(kHdr, b, 3, false), kFs), 0, 0.02f, rng));
        bool none = !h.ev.empty();
        for (auto& e : h.ev) none = none && !e.header;
        CHECK(none, "Kopf im Slow Data mit falschem CRC: Gespräch ohne Rufzeichen");
    }
    // ---- the voice: known bits in, the same bits out to the codec callback
    {
        bool ok = true;
        for (int i = 0; i < 72; i++) {  // one bit at a time: it lands where dsd-fme puts it and nowhere else
            std::array<uint8_t, 72> one{};
            one[(size_t)i] = 1;
            char f[4][24];
            memset(f, 0, sizeof f);
            DstarDecoder::voiceFrame(one.data(), f);
            Frame got;
            memcpy(got.data(), f, 96);
            ok = ok && got == refFrame(one);
        }
        CHECK(ok, "Sprachrahmen: jedes der 72 Bits an seinem Platz in mbelibs Rahmen wie dsd-fme dW/dX (und wie MMDVMHost AMBEFEC: A, B, C abwechselnd)");
        std::vector<std::array<uint8_t, 72>> sent;
        Spoken s = speak(fmIq(gmsk(transmission(kHdr, blocks, 4, true, true, &sent), kFs), 0, 0.02f, rng));
        CHECK(s.frames.size() == 84 && sent.size() == 84 && sameFrames(s, sent, 0) && s.firsts == 1 && s.firstAtStart,
              "Sprache mit Kopf: %zu von 84 Rahmen an den Codec, Bit für Bit wie gesendet, der erste als Beginn markiert", s.frames.size());
        s = speak(fmIq(gmsk(transmission(kHdr, blocks, 4, false, true, &sent), kFs), 0, 0.02f, rng));
        CHECK(s.frames.size() == 63 && sameFrames(s, sent, 21) && s.firsts == 1 && s.firstAtStart,
              "Sprache bei Späteinstieg: ab dem zweiten Daten-Sync, %zu von 63 Rahmen Bit für Bit wie gesendet", s.frames.size());
        // fast data (Icom): blocks of type 0x80-0x9C make the voice bits of their frames data
        std::vector<uint8_t> fast(60, 0x66);
        for (int b = 0; b < 10; b++) {
            fast.push_back((uint8_t)(0x85));
            for (int i = 0; i < 5; i++) fast.push_back((uint8_t)(0x30 + b + i));
        }
        s = speak(fmIq(gmsk(transmission(kHdr, fast, 3, true, true, &sent), kFs), 0, 0.02f, rng));
        bool fastOk = s.frames.size() == 42 && sent.size() == 63;
        for (size_t i = 0; fastOk && i < 22; i++) fastOk = s.frames[i] == refFrame(sent[i]);           // superframe 1 and the sync frame of 2
        for (size_t i = 22; fastOk && i < 42; i++) fastOk = s.frames[i] == refFrame(sent[i + 21]);     // superframe 3 after its sync frame
        CHECK(fastOk && DstarDecoder::fastData(0x80) && DstarDecoder::fastData(0x9C) && !DstarDecoder::fastData(0x9D) && !DstarDecoder::fastData(0x66),
              "Fast Data (Blocktyp 0x80-0x9C): die Rahmen dieser Blöcke gehen nicht an den Codec (%zu von 63 Rahmen gespielt, 42 erwartet)", s.frames.size());
        // a header marked as data (flag 1, bit 7)
        s = speak(fmIq(gmsk(transmission(DstarTx::header("DB0XYZ G", "DB0XYZ B", "CQCQCQ  ", "N0CALL  ", "ID51", 0xC0), {}, 2), kFs), 0, 0.02f, rng));
        CHECK(s.frames.empty(), "Kopf als Daten markiert (Flag 1 Bit 7): %zu Rahmen an den Codec", s.frames.size());
        // noise alone and a header whose CRC fails before one data sync: nothing
        std::vector<uint8_t> t = transmission(kHdr, {}, 1, true, true, &sent);
        for (size_t i = 64 + 15 + 100; i < 64 + 15 + 400; i++) t[i] ^= (uint8_t)(i % 2);  // the header destroyed
        s = speak(fmIq(gmsk(t, kFs), 0, 0.02f, rng));
        CHECK(s.frames.empty(), "Kopf mit falschem CRC und nur ein Daten-Sync: %zu Rahmen an den Codec", s.frames.size());
    }
    // the transmitter just stops (no end pattern): the call ends when two data syncs are missing
    {
        std::vector<double> dev = gmsk(transmission(kHdr, {}, 3, true, false), kFs, 0.5, false, 0, 0.05, 1.5);
        Heard h = hear(fmIq(dev, 0, 0.02f, rng));
        CHECK(h.ev.size() == 2 && h.ev[1].kind == DstarDecoder::Event::End && isHdr(h.ev[1]), "Sender ohne Endmuster (nur Träger danach): Ende nach zwei fehlenden Daten-Syncs");
    }
    // a retune in a call onto a channel where another transmission runs (bit clock and superframes
    // in step: the worst case, nothing is missing). Another channel (half the 12.5 kHz spacing or
    // more): the call ends there, what follows is a call of its own without the old header. Fine
    // tuning: it goes on.
    for (int move : {12500, -6250, 6249, -300}) {
        const bool far = std::abs(move) >= 6250;
        std::vector<uint8_t> bits = transmission(kHdr, {}, 2, true, false), b = transmission(kHdr, {}, 4, false, true);
        bits.insert(bits.end(), b.begin(), b.end());
        const size_t at = 2400 + (64 + 15 + 660 + 2 * 2016 + 1000) * 10;  // discriminator samples: lead, the first call, 1000 bits of the second
        DstarDecoder dec;
        dec.retuned(433000000);
        std::vector<DstarDecoder::Event> ev;
        size_t fed = 0, evBefore = 0, evAt = 0;
        bool done = false;
        receive(fmIq(gmsk(bits, kFs), 0, 0.02f, rng), kBw, [&](const float* x, size_t n) {
            for (size_t i = 0; i < n; i++, fed++) {
                if (fed == at) {
                    for (auto& e : dec.poll()) ev.push_back(e);
                    evBefore = ev.size();
                    dec.retuned(433000000 + move);
                    for (auto& e : dec.poll()) ev.push_back(e);
                    evAt = ev.size() - evBefore;
                    done = true;
                }
                dec.feed(x + i, 1);
            }
        }, [&] { for (auto& e : dec.poll()) ev.push_back(e); });
        int starts = 0, ends = 0;
        bool oldAfter = false;
        for (size_t i = 0; i < ev.size(); i++) {
            starts += ev[i].kind == DstarDecoder::Event::Start;
            ends += ev[i].kind == DstarDecoder::Event::End;
            if (i > evBefore) oldAfter |= ev[i].header;
        }
        const bool before = evBefore == 1 && ev[0].kind == DstarDecoder::Event::Start && isHdr(ev[0]);
        const bool last = !ev.empty() && ev.back().kind == DstarDecoder::Event::End;
        if (far)
            CHECK(done && before && evAt == 1 && ev[evBefore].kind == DstarDecoder::Event::End && isHdr(ev[evBefore]) && starts == 2 && ends == 2 && !oldAfter && last,
                  "Kanalwechsel im Gespräch (%d Hz): Ende beim Umstimmen (%zu Ereignis), danach ein eigenes Gespräch ohne den alten Kopf (%d Beginn, %d Ende)", move, evAt, starts, ends);
        else
            CHECK(done && before && evAt == 0 && starts == 1 && ends == 1 && last && isHdr(ev.back()),
                  "Feinabstimmung im Gespräch (%d Hz): kein Ereignis beim Umstimmen (%zu), das Gespräch läuft weiter (%d Beginn, %d Ende)", move, evAt, starts, ends);
    }
    // frequency offset, inverted polarity, the Gaussian filter of MMDVM's transmitter, clock error
    for (double ferr : {-1000.0, -500.0, 500.0, 1000.0}) {
        Heard h = hear(fmIq(gmsk(transmission(kHdr, blocks, 8), kFs), ferr, 0.05f, rng));
        const auto* end = h.last(DstarDecoder::Event::End);
        CHECK(!h.ev.empty() && isHdr(h.ev[0]) && end && end->text == kText && end->position, "Ablage %+.0f Hz: Kopf, Text, Position", ferr);
        CHECK(std::fabs(h.dcHz - ferr) <= 150, "Ablage %+.0f Hz: der Decoder misst %+.0f Hz (freie Kanalsuche)", ferr, h.dcHz);
    }
    {
        Heard h = hear(fmIq(gmsk(transmission(kHdr, blocks, 8), kFs, 0.5, true), 0, 0.05f, rng));
        const auto* end = h.last(DstarDecoder::Event::End);
        CHECK(!h.ev.empty() && isHdr(h.ev[0]) && end && end->text == kText && end->position, "umgekehrte Polarität: Kopf, Text, Position");
        h = hear(fmIq(gmsk(transmission(kHdr, blocks, 8), kFs, 0.35), 0, 0.05f, rng));
        end = h.last(DstarDecoder::Event::End);
        CHECK(!h.ev.empty() && isHdr(h.ev[0]) && end && end->text == kText && end->position, "Sendefilter BT 0,35 (wie MMDVM) statt 0,5: Kopf, Text, Position");
    }
    for (double clock : {-150e-6, 150e-6}) {
        // 30 s: every text block (repeated each second superframe) must still be read at the end
        std::vector<uint8_t> b;
        for (int i = 0; i < 36; i++) {
            char t[32];
            snprintf(t, sizeof t, "Takt %+4.0f ppm %03d   ", clock * 1e6, i);
            DstarTx::text(b, t);
            DstarTx::pad(b);
            DstarTx::headerBlocks(b, kHdr);
        }
        Heard h = hear(fmIq(gmsk(transmission(kHdr, b, 72), kFs, 0.5, false, clock), 300, 0.05f, rng));
        int texts = 0;
        std::string lastText;
        for (auto& e : h.ev) if (e.text != lastText) { lastText = e.text; texts++; }
        const auto* end = h.last(DstarDecoder::Event::End);
        CHECK(texts == 36 && end && isHdr(*end) && h.syncs == 73, "Bittakt %+.0f ppm, 30 s: %d von 36 Texten, %ld von 73 Syncs, Ende erkannt", clock * 1e6, texts, h.syncs);
    }

    // ---- bit errors in the header: within the code's ability it is read, beyond it nothing
    // wrong may be shown (the CRC decides)
    {
        std::vector<uint8_t> sent = DstarTx::headerBits(kHdr);
        std::mt19937 rng(99);  // its own generator: the same trials with every compiler
        printf("   Bitfehler im Kopf (660 Bits, zufällig verteilt, je 400 Versuche): gelesen / falsch angezeigt\n     ");
        int wrong = 0;
        bool few = true;
        for (int errors : {0, 2, 5, 10, 20, 30, 40, 60, 80, 120, 200, 330}) {
            int ok = 0;
            for (int trial = 0; trial < 400; trial++) {
                float soft[660];
                for (int i = 0; i < 660; i++) soft[i] = sent[(size_t)i] ? 1.f : -1.f;
                for (int k = 0; k < errors;) { size_t at = rng() % 660; if ((soft[at] > 0) == (sent[at] != 0)) { soft[at] = -soft[at]; k++; } }
                uint8_t out[41];
                if (DstarDecoder::decodeHeader(soft, out)) { if (!memcmp(out, kHdr.data(), 41)) ok++; else wrong++; }
            }
            printf("%d: %d  ", errors, ok);
            if (errors <= 2 && ok != 400) few = false;  // the code's free distance is 5: two errors anywhere are corrected
        }
        printf("\n");
        // a burst of 20 wrong bits in a row on the air is spread by the interleaver
        int burstOk = 0;
        for (int trial = 0; trial < 400; trial++) {
            float soft[660];
            for (int i = 0; i < 660; i++) soft[i] = sent[(size_t)i] ? 1.f : -1.f;
            size_t at = rng() % 640;
            for (size_t i = at; i < at + 20; i++) soft[i] = -soft[i];
            uint8_t out[41];
            if (DstarDecoder::decodeHeader(soft, out)) { if (!memcmp(out, kHdr.data(), 41)) burstOk++; else wrong++; }
        }
        CHECK(few && wrong == 0 && burstOk == 400, "Kopf: 2 Bitfehler immer gelesen (mehr, wenn sie verstreut sind), 20 Fehler am Stück %d von 400, in 5200 Versuchen %d falsche Köpfe angezeigt", burstOk, wrong);
        // random bits never make a header
        int accepted = 0;
        for (int trial = 0; trial < 20000; trial++) {
            float soft[660];
            for (auto& v : soft) v = rng() & 1 ? 1.f : -1.f;
            uint8_t out[41];
            accepted += DstarDecoder::decodeHeader(soft, out);
        }
        CHECK(accepted <= 1, "20000 Köpfe aus Zufallsbits: %d angenommen (CRC-16: im Mittel 0,3)", accepted);
    }

    // ---- noise: short transmissions (header, one superframe with the header again, end)
    {
        std::vector<uint8_t> b;
        DstarTx::headerBlocks(b, kHdr);
        printf("   Rauschen (I/Q, Träger 0,5; S/N im 8-kHz-Kanal), je 50 Sendungen: Kopf gelesen / Rufzeichen aus Kopf oder Slow Data bei 0,9 s Sendung\n");
        int wrong = 0, clean = 0, first = 0;
        for (float noise : {0.05f, 0.15f, 0.25f, 0.35f, 0.45f, 0.55f, 0.65f, 0.75f}) {
            int hdr = 0, call = 0;
            for (int i = 0; i < 50; i++) {
                Heard h = hear(fmIq(gmsk(transmission(kHdr, {}, 1), kFs), 0, noise, rng));
                for (auto& e : h.ev) if (e.header && !isHdr(e)) wrong++;
                hdr += !h.ev.empty() && h.ev[0].header;
                h = hear(fmIq(gmsk(transmission(kHdr, b, 2), kFs), 0, noise, rng));
                bool any = false;
                for (auto& e : h.ev) if (e.header) { any = true; if (!isHdr(e)) wrong++; }
                call += any;
            }
            printf("     %.2f (%4.1f dB): %2d / %2d\n", noise, 10 * std::log10(0.25 / (2 * noise * noise * kBw / kFs)), hdr, call);
            if (noise <= 0.151f) clean += hdr;
            if (noise == 0.05f) first = hdr;
        }
        // the noise differs from compiler to compiler (std::normal_distribution): one miss is allowed
        CHECK(first == 50 && clean >= 99 && wrong == 0, "Rauschen bis 0,15: %d von 100 Köpfen gelesen; über die ganze Reihe %d falsche Rufzeichen", clean, wrong);
    }

    // ---- noise alone, and signals of the other modes
    {
        DstarDecoder dec;
        size_t events = 0;
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(kOff);
        rx.setDemod(Demod::NFM, kBw);
        rx.setSquelch(-200.f);
        rx.setSignallingSink([&](const float* x, size_t n) { dec.feed(x, n); });
        std::normal_distribution<float> nd(0, 0.3f);
        std::vector<uint8_t> cu8(65536);
        for (long left = 180L * AnalogRx::kNarrowRate * 2; left > 0; left -= (long)cu8.size()) {
            for (auto& v : cu8) v = (uint8_t)std::clamp((int)lrint(127.4 + 100 * nd(rng)), 0, 255);
            rx.onSamples(cu8.data(), cu8.size());
            events += dec.poll().size();
            ao.L.clear(); ao.R.clear();
        }
        CHECK(events == 0 && dec.syncs() == 0, "3 Minuten Rauschen: %zu Ereignisse, %ld Syncs", events, dec.syncs());
    }
    {
        Heard h = hear(fmIq(dpmrDeviation(40, rng), 0, 0.03f, rng), kBw, true);
        CHECK(h.ev.empty() && h.syncs == 0 && h.others.dpmrSyncs >= 38, "dPMR-Signal (6,4 s, vom dPMR-Decoder mit %ld Syncs gelesen): D-STAR %zu Ereignisse, %ld Syncs", h.others.dpmrSyncs, h.ev.size(), h.syncs);
    }
    for (int a = 1; a < argc; a++) {
        std::vector<float> x = readAudio(argv[a]);
        DstarDecoder dec;
        DmrDecoder dmr;
        for (size_t i = 0; i < x.size(); i += 4096) { size_t n = std::min<size_t>(4096, x.size() - i); dec.feed(&x[i], n); dmr.feed(&x[i], n); }
        const char* name = strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a];
        CHECK(x.size() > 48000 && dmr.syncs() > 10 && dec.poll().empty() && dec.syncs() == 0,
              "DMR-Testsender %s (%.1f s, vom DMR-Decoder mit %ld Syncs gelesen): D-STAR 0 Ereignisse, %ld Syncs", name, (double)x.size() / 48000, dmr.syncs(), dec.syncs());
    }
    if (argc < 2) printf("   (ohne DMR-Aufnahmen: dstar_test <Dateien aus dmr_test --samples> prüft auch DMR-Signale)\n");
    printf(fails ? "DSTAR TEST FAILED (%d)\n" : "dstar: all checks passed\n", fails);
    return fails ? 1 : 0;
}
