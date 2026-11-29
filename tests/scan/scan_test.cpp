// Scanner automatic squelch, native part: SignalDetector inside AnalogRx must tell real
// transmissions from noise (NFM noise quieting, AM carrier coherence) and modulated calls from
// unmodulated carriers. Own test signals as cu8 at 1.92 MS/s with a defined carrier-to-noise ratio
// in the channel.
//   scan_test          all checks
//   scan_test sweep    metric over CNR (to set the thresholds)
#include "analog_rx.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

enum Sig { NOISE, CARRIER, VOICE };
struct Res { float presentShare, modShare, metric, quality, metric2; };

// voice-like modulation: three tones with a slow syllable envelope
static double voice(double t) {
    double env = 0.5 + 0.5 * std::sin(2 * M_PI * 3.0 * t);
    return env * (0.5 * std::sin(2 * M_PI * 420 * t) + 0.3 * std::sin(2 * M_PI * 1130 * t) + 0.2 * std::sin(2 * M_PI * 2300 * t));
}

static Res run(Demod d, int bw, Sig sig, double cnrDb, double secs = 2.0, int seed = 3) {
    const double fs = 1920000, off = -250000, sigma = 0.02;
    AudioOut ao;
    AnalogRx rx(ao);
    rx.setOffset(off);
    rx.setDemod(d, bw);
    rx.setSquelch(-200);
    // channel noise power = 2 sigma^2 * bw / fs  ->  amplitude for the wanted CNR
    double amp = std::sqrt(std::pow(10, cnrDb / 10) * 2 * sigma * sigma * bw / fs);
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd(0, (float)sigma);
    size_t n = (size_t)(secs * fs), chunk = 65536;
    std::vector<uint8_t> b(2 * chunk);
    double ph = 0;
    int last = rx.detector().seq(), total = 0, pres = 0, mod = 0;
    float metric = 0, q = 0, m2 = 0;
    for (size_t pos = 0; pos < n; pos += chunk) {
        size_t m = std::min(chunk, n - pos);
        for (size_t i = 0; i < m; i++) {
            double t = (pos + i) / fs;
            std::complex<double> c(0, 0);
            if (sig != NOISE) {
                if (d == Demod::NFM) {
                    // peak deviation 3 kHz, in narrow channels proportionally less (6.25 kHz: ~1.5 kHz)
                    double dev = sig == VOICE ? std::min(3000.0, bw * 0.24) * voice(t) / 0.6 : 0;
                    ph += 2 * M_PI * (off + dev) / fs;
                    c = amp * std::polar(1.0, ph);
                } else {
                    double e = sig == VOICE ? 1 + 0.8 * voice(t) : 1.0;
                    c = amp * e * std::polar(1.0, 2 * M_PI * off * t);
                }
            }
            b[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (c.real() + nd(rng))), 0, 255);
            b[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (c.imag() + nd(rng))), 0, 255);
        }
        rx.onSamples(b.data(), 2 * m);
        const auto& det = rx.detector();
        if (pos > fs / 2 && det.seq() != last) {  // after the first 0.5 s
            last = det.seq();
            total++;
            pres += det.present();
            mod += det.modulated();
            metric = det.lastMetric();
            q = det.quality();
            m2 = det.lastMetric2();
        }
    }
    return {total ? (float)pres / total : 0, total ? (float)mod / total : 0, metric, q, m2};
}

static const char* name(Sig s) { return s == NOISE ? "Rauschen" : s == CARRIER ? "Träger" : "Sprache"; }

int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "ratio")) {
        for (int bw : {6250, 8330, 12500, 20000, 25000, 40000}) {
            Res c = run(Demod::NFM, bw, CARRIER, 30), v = run(Demod::NFM, bw, VOICE, 15);
            printf("NFM %5d: Träger 30 dB Verhältnis %.3f, Sprache 15 dB %.3f, Rauschen Ruhe %.1f dB\n", bw, c.metric2, v.metric2, run(Demod::NFM, bw, NOISE, 0).metric);
        }
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "sweep")) {
        for (auto [d, bw, nm] : {std::tuple{Demod::NFM, 12500, "NFM 12,5"}, {Demod::NFM, 25000, "NFM 25"}, {Demod::AM, 8000, "AM 8"}})
            for (Sig s : {NOISE, CARRIER, VOICE})
                for (double c : {0.0, 4.0, 8.0, 12.0, 20.0, 35.0}) {
                    if (s == NOISE && c > 0) continue;
                    Res r = run(d, bw, s, c);
                    printf("%-8s %-8s CNR %4.0f dB: Messwert %6.2f Mod %7.4f Güte %.2f da %3.0f%% moduliert %3.0f%%\n", nm, name(s), c, r.metric, r.metric2, r.quality, r.presentShare * 100, r.modShare * 100);
                }
        return 0;
    }
    for (auto [d, bw, nm] : {std::tuple{Demod::NFM, 12500, "NFM 12,5 kHz"}, {Demod::NFM, 25000, "NFM 25 kHz"}, {Demod::NFM, 6250, "NFM 6,25 kHz"}, {Demod::AM, 8000, "AM 8 kHz"}, {Demod::SAM, 8000, "AM-Sync 8 kHz"}}) {
        printf("%s\n", nm);
        for (int seed : {3, 4, 5}) {
            Res r = run(d, bw, NOISE, 0, 2.0, seed);
            CHECK(r.presentShare < 0.05f, "Rauschen (Saat %d): %.0f %% als Signal erkannt", seed, r.presentShare * 100);
        }
        Res v = run(d, bw, VOICE, 6);
        CHECK(v.presentShare > 0.9f, "schwache Sprache 6 dB: als Signal erkannt %.0f %%", v.presentShare * 100);
        v = run(d, bw, VOICE, 20);
        CHECK(v.presentShare > 0.95f && v.modShare > 0.9f, "Sprache 20 dB: da %.0f %%, moduliert %.0f %%", v.presentShare * 100, v.modShare * 100);
        for (double cnr : {15.0, 30.0}) {
            Res c = run(d, bw, CARRIER, cnr);
            CHECK(c.presentShare > 0.95f && c.modShare < 0.05f, "Träger %.0f dB: da %.0f %%, moduliert %.0f %%", cnr, c.presentShare * 100, c.modShare * 100);
        }
    }
    {
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setDemod(Demod::USB, 2700);
        CHECK(rx.detector().quality() < 0, "USB: kein Detektor (Scanner nimmt den Pegel)");
    }
    printf(fails ? "SCAN FAIL (%d)\n" : "SCAN OK\n", fails);
    return fails ? 1 : 0;
}
