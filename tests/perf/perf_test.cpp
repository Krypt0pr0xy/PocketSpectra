// Computing load and long run (1.6, D21/D22): every signal path processes recorded-like test signals
// much faster than real time on the PC; the time per second of signal is printed. The long run feeds
// 10 minutes of UKW through AnalogRx (automatic width, blend, RDS, carrier estimate) and checks that
// memory does not grow and the audio stays valid and complete.
#include "analog_rx.h"
#include "ais_rx.h"
#include "acars_rx.h"
#include "spectrum.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <random>
#include <unistd.h>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

static double cpuSec() { timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static long rssKb() { long pages = 0, rss = 0; FILE* f = fopen("/proc/self/statm", "r"); if (f) { if (fscanf(f, "%ld %ld", &pages, &rss) != 2) rss = 0; fclose(f); } return rss * (sysconf(_SC_PAGESIZE) / 1024); }

// 2 s of cu8: FM station (wideband or narrow) at +off with music-like modulation, plus noise
static std::vector<uint8_t> makeSignal(double fs, double off, double dev, double secs = 2.0) {
    size_t n = (size_t)(secs * fs);
    std::vector<uint8_t> b(2 * n);
    std::mt19937 rng(5);
    std::normal_distribution<float> nd(0, 0.01f);
    double ph = 0;
    for (size_t i = 0; i < n; i++) {
        double t = i / fs;
        double m = 0.5 * std::sin(2 * M_PI * 440 * t) + 0.3 * std::sin(2 * M_PI * 1700 * t) + 0.1 * std::sin(2 * M_PI * 19000 * t);
        ph += 2 * M_PI * (off + dev * m) / fs;
        b[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (0.5 * std::cos(ph) + nd(rng))), 0, 255);
        b[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (0.5 * std::sin(ph) + nd(rng))), 0, 255);
    }
    return b;
}

// feeds the buffer repeatedly for secs seconds of signal in 64 KiB blocks; returns CPU s per signal s
template <class F>
static double load(const std::vector<uint8_t>& sig, double fs, double secs, F feed) {
    const size_t chunk = 65536;
    size_t total = (size_t)(secs * fs) * 2, done = 0, pos = 0;
    double t0 = cpuSec();
    while (done < total) {
        size_t m = std::min(chunk, sig.size() - pos);
        feed(sig.data() + pos, m);
        pos = (pos + m) % sig.size();
        done += m;
    }
    return (cpuSec() - t0) / secs;
}

int main(int argc, char** argv) {
    const double longSecs = argc > 1 ? atof(argv[1]) : 600;
    printf("Rechenlast pro Sekunde Signal (1 Kern dieses PCs):\n");
    {
        auto s = makeSignal(1920000, 300000, 75000);
        AudioOut ao; AnalogRx rx(ao); rx.setOffset(300000); rx.setDemod(Demod::WFM, 0);
        double l = load(s, 1920000, 20, [&](const uint8_t* p, size_t n) { rx.onSamples(p, n); });
        printf("   UKW (Auto-Bandbreite, Stereo, RDS)   %5.1f %%\n", l * 100);
        CHECK(l < 0.30, "UKW unter 30 %% eines Kerns");
    }
    {
        auto s = makeSignal(1920000, -250000, 3000);
        AudioOut ao; AnalogRx rx(ao); rx.setOffset(-250000); rx.setDemod(Demod::NFM, 12500);
        rx.setNoiseReduction(2); rx.setAfc(true);
        double l = load(s, 1920000, 20, [&](const uint8_t* p, size_t n) { rx.onSamples(p, n); });
        printf("   NFM (Rauschunterdrückung, AFC)       %5.1f %%\n", l * 100);
        CHECK(l < 0.30, "NFM unter 30 %% eines Kerns");
    }
    {
        // digital voice (DMR decoder on), full input against the reduced one of a fixed channel.
        // The fixed channel measures at 0.50 of the full input on every runner (the decoder behind the
        // input costs the same in both), so "under half" failed on timing noise alone. The limit is
        // 0.70: a fixed channel that works at the full rate again gives about 1.0. Each side is the
        // least of three runs: a pause of the runner makes a run longer, never shorter.
        double wide = 1e9, nar = 1e9;
        for (int narrow = 0; narrow < 2; narrow++) {
            double fs = narrow ? AnalogRx::kNarrowRate : 1920000, off = narrow ? -50000 : -250000;
            auto s = makeSignal(fs, off, 2000);
            for (int run = 0; run < 3; run++) {
                AudioOut ao; AnalogRx rx(ao);
                if (narrow) rx.setInputRate(AnalogRx::kNarrowRate);
                rx.setOffset(off); rx.setDemod(Demod::NFM, 12500); rx.setDmrDecoder(true);
                double l = load(s, fs, 20, [&](const uint8_t* p, size_t n) { rx.onSamples(p, n); });
                (narrow ? nar : wide) = std::min(narrow ? nar : wide, l);
            }
        }
        printf("   DMR, 1,92 MS/s (Suchlauf)            %5.1f %%\n", wide * 100);
        printf("   DMR, 240 kS/s (fester Kanal)         %5.1f %%\n", nar * 100);
        CHECK(nar < 0.70 * wide, "fester Kanal braucht deutlich weniger (%.2f der Last am vollen Eingang, Grenze 0,70; dazu 1/8 der USB-Daten)", nar / std::max(wide, 1e-9));
    }
    {
        // NXDN48 on a fixed channel: the longest receive filter of the voice decoders (121 taps at 48 kHz)
        auto s = makeSignal(AnalogRx::kNarrowRate, -50000, 2000);
        AudioOut ao; AnalogRx rx(ao);
        rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(-50000); rx.setDemod(Demod::NFM, 8000); rx.setNxdnDecoder(2400);
        double l = load(s, AnalogRx::kNarrowRate, 20, [&](const uint8_t* p, size_t n) { rx.onSamples(p, n); });
        printf("   NXDN48, 240 kS/s (fester Kanal)      %5.1f %%\n", l * 100);
        CHECK(l < 0.30, "NXDN48 unter 30 %% eines Kerns");
    }
    {
        auto s = makeSignal(1920000, 100000, 0);
        AudioOut ao; AnalogRx rx(ao); rx.setOffset(100000); rx.setDemod(Demod::AM, 8000);
        double l = load(s, 1920000, 20, [&](const uint8_t* p, size_t n) { rx.onSamples(p, n); });
        printf("   AM                                   %5.1f %%\n", l * 100);
        CHECK(l < 0.30, "AM unter 30 %% eines Kerns");
    }
    {
        auto s = makeSignal(1920000, 100000, 75000);
        Spectrum sp; sp.setSampleRate(1920000);
        double l = load(s, 1920000, 20, [&](const uint8_t* p, size_t n) { sp.feed(p, n); });
        printf("   Spektrum/Wasserfall                  %5.1f %%\n", l * 100);
        CHECK(l < 0.10, "Spektrum unter 10 %% eines Kerns");
    }
    {
        auto s = makeSignal(288000, 25000, 2400);
        AisRx rx;
        double l = load(s, 288000, 30, [&](const uint8_t* p, size_t n) { rx.onSamples(p, n); });
        printf("   AIS (2 Kanäle)                       %5.1f %%\n", l * 100);
        CHECK(l < 0.20, "AIS unter 20 %% eines Kerns");
    }
    {
        auto s = makeSignal(960000, 100000, 2400);
        AcarsRx rx; rx.setChannels(131700000, {131525000, 131725000, 131825000, 131850000});
        double l = load(s, 960000, 20, [&](const uint8_t* p, size_t n) { rx.onSamples(p, n); });
        printf("   ACARS (4 Kanäle)                     %5.1f %%\n", l * 100);
        CHECK(l < 0.30, "ACARS unter 30 %% eines Kerns");
    }

    printf("Dauerlauf: %.0f s UKW durch AnalogRx\n", longSecs);
    {
        auto s = makeSignal(1920000, 300000, 75000);
        AudioOut ao; AnalogRx rx(ao); rx.setOffset(300000); rx.setDemod(Demod::WFM, 0);
        load(s, 1920000, 30, [&](const uint8_t* p, size_t n) { rx.onSamples(p, n); });  // warm up
        long rss0 = rssKb();
        size_t f0 = ao.frames;
        auto w0 = std::chrono::steady_clock::now();
        double l = load(s, 1920000, longSecs, [&](const uint8_t* p, size_t n) { rx.onSamples(p, n); });
        double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - w0).count();
        long rss1 = rssKb();
        double gotSecs = (ao.frames - f0) / 48000.0;
        printf("   %.0f s Signal in %.1f s Rechenzeit, Speicher %ld -> %ld KB, Ton %.1f s, ungültige Samples %zu\n",
               longSecs, wall, rss0, rss1, gotSecs, ao.bad);
        CHECK(rss1 - rss0 < 2048, "Speicher wächst nicht (%+ld KB)", rss1 - rss0);
        CHECK(std::fabs(gotSecs - longSecs) < 0.5, "Ton lückenlos (%.2f s für %.0f s Signal)", gotSecs, longSecs);
        CHECK(ao.bad == 0, "keine ungültigen Samples (NaN/Übersteuerung)");
        CHECK(l < 0.30, "Rechenlast im Dauerlauf %.1f %%", l * 100);
    }
    printf(fails ? "PERF FAIL (%d)\n" : "PERF OK\n", fails);
    return fails ? 1 : 0;
}
