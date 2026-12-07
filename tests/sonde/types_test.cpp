// Host test of the four sonde decoders inside the receiver: the test transmitters of RS41, DFM,
// M10 and M20 as I/Q at 240 kS/s on an offset channel -> AnalogRx NFM with all decoders on, as in
// the app. Checks that every type is reported with its type and serial by the one poll, that no
// decoder counts frame starts on another type or on noise, the direction of the discriminator
// (a DFM-09 must not come out as the model with the inverted signal), and measures frame starts
// and frames over the width of the channel filter: the search has to recognise all types on one
// width, afterwards each type gets its own.
//   types_test          all checks
//   types_test sweep    more levels and widths
// Recordings of real sondes go through the same path with sonde_file.cpp.
#include "analog_rx.h"
#include "dfm_tx.h"
#include "m10_tx.h"
#include "m20_tx.h"
#include "rs41_tx.h"
#include "sonde_tx.h"

static const double kRate = AnalogRx::kNarrowRate, kOffset = 40000;

struct Type {
    const char* name;      // type the decoder reports
    const char* serial;
    int counter;           // index in AnalogRx::sondeSyncs()
    double symRate, dev;
    Symbols sym;
    int frames;            // frame starts sent
    int reports;           // frames the decoder can report (DFM: one per second)
    bool invert = false;
    double bt = 0.5;       // Gaussian shaping of the frequency; large = hard keying
    // Between frames (symbol 2) the carrier stays on the centre. true: as real M10 and M20 do, it
    // sits on the upper tone, 10 dB weaker.
    bool idleTone = false;
};

// Complex baseband at 240 kS/s on the offset channel, carrier power 1 (frequency shaped as in
// sonde_tx.h: Gaussian, BT 0.5), plus white noise for the given C/N0, as the stick's bytes.
static std::vector<uint8_t> signal(const Type& t, double cn0, unsigned seed = 1) {
    const double sps = kRate / t.symRate, sig = std::sqrt(std::log(2.0)) / (2 * M_PI * t.bt) * std::sqrt(2.0);
    const size_t ns = (size_t)(t.sym.size() * sps);
    std::mt19937 rng(seed);
    // noise 0.25 of full scale per component; the carrier level follows from C/N0
    const double sigma = 0.25, amp = sigma * std::sqrt(2 * std::pow(10.0, cn0 / 10) / kRate);
    std::normal_distribution<double> nd(0, sigma);
    std::vector<uint8_t> out(2 * ns);
    double ph = 0;
    for (size_t i = 0; i < ns; i++) {
        const double x = i / sps;
        const long k0 = (long)x;
        double f = 0;
        for (long k = k0 - 3; k <= k0 + 3; k++) {
            if (k < 0 || k >= (long)t.sym.size() || t.sym[k] == 2) continue;
            f += (t.sym[k] ? 1 : -1) * 0.5 * (std::erf((x - k) / sig) - std::erf((x - k - 1) / sig));
        }
        const bool idle = t.idleTone && k0 < (long)t.sym.size() && t.sym[k0] == 2;
        if (idle) f = 1;
        const double a = idle ? amp * std::sqrt(0.1) : amp;
        ph += 2 * M_PI * (kOffset + (t.invert ? -f : f) * t.dev) / kRate;
        if (ph > M_PI) ph -= 2 * M_PI;
        out[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 127 * (a * std::cos(ph) + nd(rng))), 0, 255);
        out[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 127 * (a * std::sin(ph) + nd(rng))), 0, 255);
    }
    return out;
}

struct Heard {
    long syncs[AnalogRx::kSondeTypes] = {0, 0, 0, 0};
    std::vector<SondeFrame> frames;
    float afc = 0;  // where the fine tuning ended
    int good(const Type& t) const {  // frames of the right type (DFM: any model name) and, once known, serial
        int n = 0;
        // DFM has no checksum: its first position waits for the next second, the frame comes without
        for (size_t i = 0; i < frames.size(); i++) {
            const SondeFrame& f = frames[i];
            const bool dfm = f.type.rfind("DFM", 0) == 0;
            n += (f.hasPos || (dfm && i == 0)) && (f.type == t.name || (f.serial.empty() && f.type == "DFM")) && (f.serial.empty() || f.serial == t.serial);
        }
        return n;
    }
    // Frame starts counted by decoders of the other filter class (RS41 and DFM narrow, M10 and
    // M20 wide): they would set the wrong width. M10 and M20 share header and coding, so one of
    // them now and then counts a start in the other's frame; that does no harm.
    long others(const Type& t) const { return t.counter < 2 ? syncs[1 - t.counter] + syncs[2] + syncs[3] : syncs[0] + syncs[1]; }
    long sibling(const Type& t) const { return t.counter < 2 ? 0 : syncs[5 - t.counter]; }
};

// beside: where the receiver listens, relative to the signal; afc: fine tuning on, as in the sonde function
static Heard receive(const std::vector<uint8_t>& iq, int width, double beside = 0, bool afc = false) {
    AudioOut ao;
    AnalogRx rx(ao);
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(kOffset + beside);
    rx.setDemod(Demod::NFM, width);
    rx.setSquelch(-200);
    rx.setSondeDecoder(true);
    rx.setAfc(afc);
    Heard h;
    for (size_t i = 0; i < iq.size(); i += 32768) {
        rx.onSamples(iq.data() + i, std::min<size_t>(32768, iq.size() - i));
        for (auto& f : rx.sondePoll()) h.frames.push_back(f);
    }
    rx.sondeSyncs(h.syncs);
    h.afc = rx.afcHz();
    return h;
}

int main(int argc, char** argv) {
    const bool sweep = argc > 1 && !strcmp(argv[1], "sweep");
    std::vector<Type> types;
    {
        // RS41: 10 frames, one per second, bits LSB first as symbols
        Type t{"RS41", "T1234567", 0, 4800, 2400, {}, 10, 10};
        for (int k = 0; k < 10; k++) {
            for (int i = 0; i < 320; i++) t.sym.push_back(i & 1);
            for (uint8_t b : rs41_tx::flight(k)) for (int i = 0; i < 8; i++) t.sym.push_back((b >> i) & 1);
            idle(t.sym, 4800 - 320 - 2560);
        }
        types.push_back(t);
        // DFM-09: 45 frames without a gap = 10 seconds of data
        types.push_back({"DFM09", "514835", 1, 2500, 3000, dfm_tx::transmit(dfm_tx::Sonde(), 45), 45, 10});
        // DFM-17: the same signal the other way round, serial in channel B, packed packets
        dfm_tx::Sonde s17;
        s17.channels = 12;
        s17.serial = 23012345;
        s17.mode = 3;
        types.push_back({"DFM17", "23012345", 1, 2500, 3000, dfm_tx::transmit(s17, 45), 45, 10, true});
        // M10 and M20 key the frequency hard: with the Gaussian shaping of the other types the
        // generated signals lost 0.5 dB on a 15 kHz filter, recordings of real sondes and these
        // signals lose about 4 dB
        types.push_back({"M10", "901 2 12345", 2, 9615, 5800, m10_tx::transmit(50), 50, 50, false, 1.0});
        types.push_back({"M10+", "901 2 12345", 2, 9615, 5800, m10_tx::transmit(50, 0xAF), 50, 50, false, 1.0});
        types.push_back({"M20", "305-2-12345", 3, 9600, 5800, m20_tx::transmit(50), 50, 50, false, 1.0});
    }

    // ---- strong signal on the width of the search (15 kHz, see the table below): every type through the one poll, nothing else counts
    const int kSearchWidth = 15000;
    for (auto& t : types) {
        auto h = receive(signal(t, 70), kSearchWidth);
        const std::string last = h.frames.empty() ? "-" : h.frames.back().type + " " + h.frames.back().serial;
        CHECK(h.good(t) == t.reports && (int)h.frames.size() == t.reports && h.syncs[t.counter] == t.frames && h.others(t) == 0 && h.sibling(t) <= t.frames / 20 &&
                  h.frames.back().type == t.name && h.frames.back().serial == t.serial,
              "%-5s bei 15 kHz: %d von %d Rahmen, zuletzt „%s“, %ld von %d Rahmenanfängen (RS41 %ld, DFM %ld, M10 %ld, M20 %ld)", t.name, h.good(t), t.reports, last.c_str(),
              h.syncs[t.counter], t.frames, h.syncs[0], h.syncs[1], h.syncs[2], h.syncs[3]);
    }
    // what "not sent" looks like: M20 without satellites, RS41 with both
    {
        auto m20 = receive(signal(types[5], 70), 25000).frames;
        auto rs = receive(signal(types[0], 70), 15000).frames;
        CHECK(!m20.empty() && !rs.empty() && m20[0].sats == -1 && m20[0].batteryV > 2.5f && rs[0].sats == 9 && rs[0].batteryV > 2.8f,
              "nicht gesendete Werte: M20 Satelliten %d, RS41 Satelliten %d", m20.empty() ? 0 : m20[0].sats, rs.empty() ? 0 : rs[0].sats);
    }

    // ---- noise alone: 2 minutes, no frame start in any decoder
    {
        Type none{"", "", 0, 4800, 0, Symbols(4800 * 120, 2), 0, 0};
        auto h = receive(signal(none, -100), kSearchWidth);
        CHECK(h.syncs[0] + h.syncs[1] + h.syncs[2] + h.syncs[3] == 0 && h.frames.empty(), "2 min Rauschen bei 15 kHz: Rahmenanfänge RS41 %ld, DFM %ld, M10 %ld, M20 %ld",
              h.syncs[0], h.syncs[1], h.syncs[2], h.syncs[3]);
    }

    // ---- fine tuning: the receiver 5 kHz beside the sonde (the worst case on a 10 kHz raster). M10
    //      and M20 as real ones send, idling on one tone between the frames: the mean frequency of
    //      everything would be that tone, 6 kHz beside the centre.
    {
        bool ok = true;
        char line[480] = "";
        for (int i : {1, 3, 5}) {
            Type t = types[i];
            if (t.counter >= 2) {
                // one frame per second as on air (the other checks send them close together)
                t.idleTone = true;
                t.frames = t.reports = 12;
                t.sym.clear();
                idle(t.sym, 2000);
                for (int k = 0; k < 12; k++) {
                    auto f = t.counter == 2 ? m10_tx::frame(k) : m20_tx::frame(k);
                    f.push_back(0);  // the coding runs on for a moment: the last bit is read against what follows it
                    meteomodemFrame(t.sym, f);
                    idle(t.sym, 7600);
                }
            }
            const auto iq = signal(t, 60);
            for (double beside : {-5000.0, 5000.0}) {
                // on the width of the search: the frame starts; on the width of the type: the frames
                auto search = receive(iq, kSearchWidth, beside, true);
                auto own = receive(iq, t.counter < 2 ? 15000 : 20000, beside, true);
                auto plain = receive(iq, t.counter < 2 ? 15000 : 20000, beside, false);
                // The M20 frame is short (0.12 s, two blocks of the fine tuning): most blocks hold a
                // piece of the idle tone and the centre comes out up to 1.1 kHz towards it.
                const double tol = t.counter == 3 ? 1200 : 300;
                ok &= search.syncs[t.counter] >= t.frames * 8 / 10 && own.good(t) >= t.reports * 8 / 10 && std::fabs(own.afc + beside) < tol && std::fabs(search.afc + beside) < tol;
                snprintf(line + strlen(line), sizeof line - strlen(line), " %s %+.0f kHz: %ld/%d (%+.0f Hz), %d/%d (%+.0f Hz; ohne: %d)", t.name, beside / 1000, search.syncs[t.counter], t.frames,
                         search.afc, own.good(t), t.reports, own.afc, plain.good(t));
            }
        }
        CHECK(ok, "Feinabstimmung, Empfänger 5 kHz neben der Sonde: Rahmenanfänge auf 15 kHz, Rahmen auf der Breite des Typs (Ablage; Rahmen ohne Feinabstimmung):%s", line);
        // noise alone on both filter widths: the value does not move
        Type none{"", "", 0, 4800, 0, Symbols(4800 * 120, 2), 0, 0};
        const auto nz = signal(none, -100);
        auto n15 = receive(nz, 15000, 0, true), n20 = receive(nz, 20000, 0, true);
        CHECK(n15.afc == 0 && n20.afc == 0, "Feinabstimmung, 2 min Rauschen: %+.0f Hz auf 15 kHz, %+.0f Hz auf 20 kHz", n15.afc, n20.afc);
    }

    // ---- frame starts (what the search sees) and frames over the filter width
    const std::vector<int> widths = sweep ? std::vector<int>{12500, 15000, 20000, 25000} : std::vector<int>{15000, 20000, 25000};
    const std::vector<double> levels = sweep ? std::vector<double>{57, 55, 54, 53, 52, 51, 50, 49, 47} : std::vector<double>{57, 53, 50};
    printf("   Rahmenanfänge / Rahmen in %% der gesendeten, je Filterbreite (C/N0 in dBHz)\n   %-16s", "C/N0");
    for (double c : levels) printf("%10.0f", c);
    printf("\n");
    bool noForeign = true;
    long foreign = 0, siblings = 0;
    // on the search width: frame starts of every type at the middle level, and frames at the highest
    bool searchOk = true;
    for (auto& t : types) {
        if (!strcmp(t.name, "DFM17") || !strcmp(t.name, "M10+")) continue;  // same signal as DFM09 / M10
        for (int w : widths) {
            printf("   %-5s %4.1f kHz  ", t.name, w / 1000.0);
            for (size_t i = 0; i < levels.size(); i++) {
                auto h = receive(signal(t, levels[i], 3), w);
                const int sy = (int)lrint(100.0 * h.syncs[t.counter] / t.frames), fr = (int)lrint(100.0 * h.good(t) / t.reports);
                printf("  %3d /%3d", sy, fr);
                foreign += h.others(t);
                siblings += h.sibling(t);
                noForeign &= h.good(t) == (int)h.frames.size();
                // the search listens on 15 kHz; afterwards M10 and M20 get 20 kHz
                if (!sweep && w == kSearchWidth && i == 1) searchOk &= sy >= 75;
                if (!sweep && w == (t.counter < 2 ? 15000 : 20000) && i == 0) searchOk &= fr >= 90;
            }
            printf("\n");
        }
    }
    CHECK(noForeign && foreign == 0, "Rauschreihe: kein Rahmen mit falschem Typ oder falscher Serie, %ld Rahmenanfänge in einem Decoder der anderen Filterklasse (M10/M20 untereinander: %ld)", foreign, siblings);
    if (!sweep) CHECK(searchOk, "bei 53 dBHz auf der Suchbreite 15 kHz mindestens 75 %% der Rahmenanfänge jedes Typs; bei 57 dBHz mindestens 90 %% der Rahmen auf der Breite des Typs (M10/M20: 20 kHz)");
    printf(fails ? "SONDE TYPES TEST FAILED (%d)\n" : "sonde_types: all checks passed\n", fails);
    return fails ? 1 : 0;
}
