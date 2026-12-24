// UKW host test for 1.4: automatic filter width, stereo blend and the carrier offset estimate.
// Own FM stereo transmitter (1 kHz on the left channel, pilot) plus optional neighbour stations
// (FM with noise-like audio, full deviation) and receiver noise, as cu8 at 1.92 MS/s through AnalogRx.
// The checks run once more at 960 kS/s, UKW's input in "Fokus" (AnalogRx::kWfmFocusRate), with the
// same noise density (the stick's noise per Hz does not change with the rate).
//   wfm_test           all checks
//   wfm_test sweep     audio SNR for every fixed width and neighbour case (to tune the thresholds)
#include "analog_rx.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

struct Neighbour { double dfHz, amp; };
struct Scene {
    double amp = 0.3;        // wanted station amplitude (cu8 scale: 1.0 = full range)
    double offErr = 0;       // carrier error of the wanted station against the tuned frequency
    double noise = 0.004;    // receiver noise sigma per component
    bool pilot = true;
    bool leftOnly = false;   // tone only left (separation); otherwise L = R (SNR without stereo effects)
    std::vector<Neighbour> nb;
    double secs = 4;
    double level = 0.9;      // tone deviation share (0.9 = 67 kHz, worst case; music averages ~0.3)
};

struct Result {
    double snrL = 0, sepDb = 0;      // left: 1 kHz tone against everything else; L/R separation
    float share = 0, cnr = 0, adj = 0, near = 0, carrier = NAN, levelDb = 0;
    double peakLast = 0;             // loudest output sample of the last 2 s (squelch check)
    int width = 0, widthChanges = 0;
};

// input rate and the station's place in the band (as Engine::analogTune puts it: 300 kHz beside the
// centre at 1.92 MS/s, 200 kHz at 960 kS/s)
static double kFs = 1920000, kOff = 300000;

// band-limited noise audio for the neighbours (one-pole lowpass ~ 5 kHz, normalised); the same
// audio at every input rate: the step and the input noise follow kFs
struct NoiseAudio {
    std::mt19937 rng;
    std::normal_distribution<double> nd{0, 1};
    double y = 0;
    const double a = 0.016 * 1920000 / kFs, in = std::sqrt(kFs / 1920000);
    explicit NoiseAudio(int seed) : rng(seed) {}
    double next() { y += a * (in * nd(rng) - y); return std::clamp(y * 6.0, -1.0, 1.0); }
};

static Result run(const Scene& sc, int bw, bool stereoOn = true, bool blend = true, float squelch = -200.f) {
    AudioOut ao;
    AnalogRx rx(ao);
    rx.setInputRate((int)kFs);
    rx.setSquelch(squelch);
    rx.setOffset(kOff);
    rx.setDemod(Demod::WFM, bw);
    rx.setStereo(stereoOn);
    rx.setStereoBlend(blend);
    size_t n = (size_t)(sc.secs * kFs);
    std::mt19937 rng(11);
    std::normal_distribution<float> nd(0, (float)(sc.noise * std::sqrt(kFs / 1920000)));  // same density at every rate
    std::vector<NoiseAudio> na;
    for (size_t k = 0; k < sc.nb.size(); k++) na.emplace_back(100 + (int)k);
    std::vector<double> nph(sc.nb.size(), 0.0);
    double ph = 0;
    const size_t chunk = 65536;
    std::vector<uint8_t> b(2 * chunk);
    Result r;
    int lastW = -1;
    size_t settled = 0;  // audio samples out when the width last changed
    for (size_t pos = 0; pos < n; pos += chunk) {
        size_t m = std::min(chunk, n - pos);
        for (size_t i = 0; i < m; i++) {
            double t = (pos + i) / kFs;
            double L = std::sin(2 * M_PI * 1000 * t), R = sc.leftOnly ? 0 : L;
            double p = 2 * M_PI * 19000 * t;
            double mpx = sc.level * ((L + R) / 2 + (L - R) / 2 * std::sin(2 * p)) + (sc.pilot ? 0.1 * std::sin(p) : 0);
            ph += 2 * M_PI * (kOff + sc.offErr + 75000 * mpx) / kFs;
            std::complex<double> c = sc.amp * std::polar(1.0, ph);
            for (size_t k = 0; k < sc.nb.size(); k++) {
                nph[k] += 2 * M_PI * (kOff + sc.nb[k].dfHz + 75000 * na[k].next()) / kFs;
                c += sc.nb[k].amp * std::polar(1.0, nph[k]);
            }
            b[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 127 * (c.real() + nd(rng))), 0, 255);
            b[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 127 * (c.imag() + nd(rng))), 0, 255);
        }
        rx.onSamples(b.data(), 2 * m);
        int w = rx.wfmBandwidth();
        if (lastW != -1 && w != lastW) {
            settled = ao.L.size();
            if (pos > kFs) r.widthChanges++;  // after the first second
        }
        lastW = w;
    }
    // audio: last 2 s, or from the last change of the width on if it came later (a station at the
    // FM threshold may take a few seconds to settle: the sound before it is not the setting's)
    size_t skip = std::max(ao.L.size() > 96000 ? ao.L.size() - 96000 : 0, settled);
    auto fit = [&](const std::vector<float>& x) {
        double re = 0, im = 0, tot = 0;
        size_t cnt = 0;
        for (size_t i = skip; i < x.size(); i++) {
            double w = 2 * M_PI * 1000 * i / 48000.0;
            re += x[i] * std::cos(w);
            im += x[i] * std::sin(w);
            tot += x[i] * x[i];
            cnt++;
        }
        double a = 2 * std::sqrt(re * re + im * im) / cnt;  // tone amplitude
        double tone = a * a / 2, total = tot / cnt;
        return std::pair<double, double>(tone, std::max(total - tone, 1e-12));
    };
    auto l = fit(ao.L), rr = fit(ao.R);
    r.snrL = 10 * std::log10(l.first / l.second);
    r.sepDb = 10 * std::log10(l.first / std::max(rr.first, 1e-12));
    r.share = rx.stereoShare();
    r.cnr = rx.wfmCnrDb();
    r.adj = rx.wfmAdjDb();
    r.near = rx.wfmNearDb();
    r.carrier = rx.wfmCarrierHz();
    r.width = rx.wfmBandwidth();
    r.levelDb = rx.signalDb();
    for (size_t i = skip; i < ao.L.size(); i++) r.peakLast = std::max(r.peakLast, (double)std::fabs(ao.L[i]));
    return r;
}

static void print(const char* name, const Result& r) {
    printf("   %-34s Breite=%3d kHz SNR=%5.1f dB Trennung=%5.1f dB Stereo=%3.0f%% CNR=%5.1f Nachbar=%6.1f/%6.1f Träger=%7.1f Hz Wechsel=%d\n",
           name, r.width / 1000, r.snrL, r.sepDb, r.share * 100, r.cnr, r.near, r.adj, r.carrier, r.widthChanges);
}

int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "sweep")) {
        struct { const char* n; Scene s; } cases[] = {
            {"sauber", Scene{}},
            {"Nachbar +200 kHz gleich stark", Scene{0.3, 0, 0.004, true, false, {{200000, 0.3}}}},
            {"Nachbar +100 kHz -30 dB", Scene{0.3, 0, 0.004, true, false, {{100000, 0.0095}}}},
            {"Nachbar +200 kHz +10 dB", Scene{0.2, 0, 0.004, true, false, {{200000, 0.63}}}},
            {"Nachbar +100 kHz gleich stark", Scene{0.3, 0, 0.004, true, false, {{100000, 0.3}}}},
            {"Nachbar +100 kHz -10 dB", Scene{0.3, 0, 0.004, true, false, {{100000, 0.095}}}},
            {"Nachbar +100 kHz -20 dB", Scene{0.3, 0, 0.004, true, false, {{100000, 0.03}}}},
            {"Nachbar -100 kHz +6 dB", Scene{0.2, 0, 0.004, true, false, {{-100000, 0.4}}}},
            {"schwach", Scene{0.02, 0, 0.004}},
            {"sehr schwach", Scene{0.01, 0, 0.004}},
            {"an der Schwelle", Scene{0.005, 0, 0.004}},
            {"unter der Schwelle", Scene{0.003, 0, 0.004}},
        };
        double lev = argc > 2 ? atof(argv[2]) : 0.9;
        for (auto& c : cases) {
            c.s.level = lev;
            printf("%s\n", c.n);
            for (int bw : {200000, 150000, 110000, 80000, 0}) {
                char nm[32];
                snprintf(nm, sizeof nm, bw ? "fest %d kHz" : "Auto", bw / 1000);
                print(nm, run(c.s, bw, !(argc > 3 && !strcmp(argv[3], "mono"))));
            }
        }
        return 0;
    }

  for (double rate : {1920000.0, 960000.0}) {
    kFs = rate;
    kOff = rate > 1e6 ? 300000 : 200000;
    if (rate < 1e6) printf("   --- 960 kS/s (UKW in Fokus)\n");
    // 1. clean strong station at full deviation: stays wide, full stereo, separation intact,
    //    carrier offset measured to a few Hz
    {
        Scene s;
        s.offErr = 2500;
        s.leftOnly = true;
        Result r = run(s, 0);
        print("sauber, voller Hub, 2,5 kHz Ablage", r);
        CHECK(r.width == 200000 && r.widthChanges == 0, "bleibt breit (%d kHz, %d Wechsel)", r.width / 1000, r.widthChanges);
        CHECK(r.share > 0.95f, "volles Stereo (%.0f %%)", r.share * 100);
        CHECK(r.sepDb > 30, "Kanaltrennung %.1f dB", r.sepDb);
        CHECK(std::fabs(r.carrier - 2500) < 60, "Trägerablage %.1f Hz (soll 2500)", r.carrier);
        s.offErr = -4100;
        s.level = 0.35;
        r = run(s, 0);
        CHECK(std::fabs(r.carrier + 4100) < 60, "Trägerablage %.1f Hz (soll -4100)", r.carrier);
    }
    // 2. equally strong station 100 kHz away: narrow filter + mono, far better than wide stereo
    {
        Scene s{0.3, 0, 0.004, true, false, {{100000, 0.3}}};
        s.level = 0.35;
        Result old = run(s, 200000, true, false), aut = run(s, 0);
        print("Nachbar +100 kHz gleich, breit Stereo", old);
        print("Nachbar +100 kHz gleich, Auto", aut);
        CHECK(aut.width <= 110000 && aut.share < 0.05f, "Auto schmal und Mono (%d kHz, %.0f %%)", aut.width / 1000, aut.share * 100);
        CHECK(aut.snrL > old.snrL + 10, "Auto %.1f dB statt %.1f dB", aut.snrL, old.snrL);
        CHECK(std::isnan(aut.carrier), "keine Kalibrierung mit starkem Nachbarn");
    }
    // 3. stronger station 100 kHz below
    {
        Scene s{0.2, 0, 0.004, true, false, {{-100000, 0.4}}};
        s.level = 0.35;
        Result old = run(s, 200000, true, false), aut = run(s, 0);
        print("Nachbar -100 kHz +6 dB, breit Stereo", old);
        print("Nachbar -100 kHz +6 dB, Auto", aut);
        CHECK(aut.width == 80000 && aut.snrL > old.snrL + 10, "Auto %d kHz: %.1f dB statt %.1f dB", aut.width / 1000, aut.snrL, old.snrL);
    }
    // 4. strong station 200 kHz away: no narrow filter (would only distort), mono instead
    {
        Scene s{0.2, 0, 0.004, true, false, {{200000, 0.63}}};
        s.level = 0.35;
        Result old = run(s, 200000, true, false), aut = run(s, 0);
        print("Nachbar +200 kHz +10 dB, breit Stereo", old);
        print("Nachbar +200 kHz +10 dB, Auto", aut);
        CHECK(aut.width == 200000, "bleibt breit (%d kHz)", aut.width / 1000);
        CHECK(aut.snrL > old.snrL + 10, "Überblendung %.1f dB statt %.1f dB", aut.snrL, old.snrL);
    }
    // 5. neighbour 100 kHz away at -10 dB: filter stays wide, blend takes the hiss away
    {
        Scene s{0.3, 0, 0.004, true, false, {{100000, 0.095}}};
        s.level = 0.35;
        Result old = run(s, 200000, true, false), aut = run(s, 0);
        print("Nachbar +100 kHz -10 dB, breit Stereo", old);
        print("Nachbar +100 kHz -10 dB, Auto", aut);
        CHECK(aut.width == 200000 && aut.snrL > old.snrL + 10, "Auto %d kHz: %.1f dB statt %.1f dB", aut.width / 1000, aut.snrL, old.snrL);
    }
    // 6. weak neighbour: nothing changes
    {
        Scene s{0.3, 0, 0.004, true, false, {{100000, 0.0095}}};
        Result aut = run(s, 0);
        print("Nachbar +100 kHz -30 dB, Auto", aut);
        CHECK(aut.width == 200000 && aut.share > 0.8f, "breit und Stereo (%d kHz, %.0f %%)", aut.width / 1000, aut.share * 100);
    }
    // 7. weak station: blend goes to mono, as good as forced mono
    {
        Scene s{0.02, 0, 0.004};
        s.level = 0.35;
        Result aut = run(s, 0), mono = run(s, 0, false), old = run(s, 200000, true, false);
        print("schwach, Auto", aut);
        print("schwach, Stereo ohne Überblendung", old);
        CHECK(aut.share < 0.3f, "Stereoanteil %.0f %%", aut.share * 100);
        CHECK(aut.snrL > mono.snrL - 2 && aut.snrL > old.snrL + 6, "SNR %.1f dB (Mono %.1f, Stereo %.1f)", aut.snrL, mono.snrL, old.snrL);
    }
    // 8. station below the FM threshold: narrower filter, fewer clicks
    {
        Scene s{0.003, 0, 0.004};
        s.level = 0.35;
        Result wide = run(s, 200000), aut = run(s, 0);
        print("unter der Schwelle, Auto", aut);
        CHECK(aut.width < 200000 && aut.snrL > wide.snrL + 3, "Auto %d kHz: %.1f dB statt %.1f dB", aut.width / 1000, aut.snrL, wide.snrL);
    }
    // 9. on the border (neighbour 100 kHz away at about the switching level): no pumping
    {
        Scene s{0.3, 0, 0.004, true, false, {{100000, 0.2}}};
        s.level = 0.35;
        s.secs = 8;
        Result aut = run(s, 0);
        print("Grenzfall, 8 s", aut);
        CHECK(aut.widthChanges <= 1, "%d Wechsel der Bandbreite", aut.widthChanges);
    }
    // 10. noise only: no carrier estimate
    {
        Scene s{0.0, 0, 0.01};
        s.pilot = false;
        Result r = run(s, 0);
        print("nur Rauschen", r);
        CHECK(std::isnan(r.carrier), "keine Trägerablage aus Rauschen");
    }
    // squelch: below the station's level the sound is unchanged, above it silent
    {
        Scene s;
        s.secs = 2.5;
        Result open = run(s, 0, true, true, -200.f);
        Result below = run(s, 0, true, true, open.levelDb - 10.f);
        Result above = run(s, 0, true, true, open.levelDb + 10.f);
        CHECK(below.peakLast > 0.5 * open.peakLast && std::fabs(below.snrL - open.snrL) < 1,
              "Squelch 10 dB unter dem Pegel (%.1f dB): Ton unverändert (SNR %.1f/%.1f dB)", open.levelDb, below.snrL, open.snrL);
        CHECK(above.peakLast == 0.0, "Squelch 10 dB über dem Pegel: stumm (Spitze %.4f)", above.peakLast);
    }
  }
    printf(fails ? "WFM FAIL (%d)\n" : "WFM OK\n", fails);
    return fails ? 1 : 0;
}
