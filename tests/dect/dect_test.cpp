// SPDX-License-Identifier: GPL-2.0-or-later
// Host test of the DECT band occupancy (dect.h), energy only. Own DECT-like bursts (GFSK at
// 1152 kbit/s, modulation index 0.5, BT 0.5, 368 us for a full slot, 785 us for a double slot,
// with ramps) on chosen carriers and slots of the 10 ms frame, at chosen levels, plus noise, as
// u8 I/Q at 3.456 MS/s around a window's centre -> DectRx: slots per frame, share of time
// occupied, level, floor, the other carrier of the window untouched, a burst under way at a
// retune not counted, a fully busy carrier. Then the same through the HackRF path (fake
// libhackrf at 6.912 MS/s -> HackRfSdr -> DectRx): a strong carrier outside the window does not
// show on the window's carriers. Last, that the code of the view reads no field of any burst:
// no demodulator, no decoder, no recording in dect.h/dect.cpp.
// Usage: dect_test <repository root>
#include "dect.h"
#include "fake_hackrf.h"
#include "hackrf_sdr.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <random>
#include <sstream>
#include <unistd.h>

static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

static constexpr double R = DectRx::kInputRate;
static constexpr double kSlotS = 0.01 / 24;

struct Burst {
    int path;        // 0: the window's carrier at +R/4 (carrier 2w), 1: at -R/4 (2w+1)
    int slot;        // 0..23
    int slots = 1;   // 1 full slot, 2 double slot
    double dbfs;     // power of the burst, full scale = 1
    double offsetUs = 10;  // start after the slot boundary
};

// [frames] frames of u8 I/Q with the bursts in every frame, noise of [noiseDbfs] (total power)
static std::vector<uint8_t> make(const std::vector<Burst>& bursts, int frames, double noiseDbfs, unsigned seed = 1, double t0 = 0) {
    const size_t n = (size_t)(frames * 0.01 * R);
    std::vector<double> re(n, 0.0), im(n, 0.0);
    std::mt19937 rng(seed);
    std::bernoulli_distribution bit(0.5);
    for (int f = 0; f < frames; f++)
        for (const Burst& b : bursts) {
            const double start = t0 + f * 0.01 + b.slot * kSlotS + b.offsetUs * 1e-6;
            const double len = b.slots == 1 ? 368e-6 : 785e-6;
            const long long a0 = std::llround(start * R), a1 = std::llround((start + len) * R);
            if (a1 <= 0 || a0 >= (long long)n) continue;
            const size_t s1 = std::min(n, (size_t)a1);
            const double carrier = b.path == 0 ? R / 4 : -R / 4;
            const double amp = std::sqrt(std::pow(10.0, b.dbfs / 10)) * 127.5;
            // GFSK: 3 samples per bit, +-288 kHz (index 0.5), Gaussian frequency pulse BT 0.5 over 3 bits
            const int nb = (int)((s1 + 9 - std::max(0LL, a0)) / 3 + 4);
            std::vector<double> bits((size_t)nb);
            for (auto& v : bits) v = bit(rng) ? 1.0 : -1.0;
            static std::vector<double> gp;
            if (gp.empty()) {  // the pulse: a bit's rectangle through a Gaussian of BT 0.5, 9 taps
                const double sig = std::sqrt(std::log(2.0)) / (2 * M_PI * 0.5);  // in bits
                double sum = 0;
                for (int k = -4; k <= 4; k++) {
                    double v = 0;
                    for (int q = -1; q <= 1; q++) { const double t = (k - q) / 3.0; v += std::exp(-t * t / (2 * sig * sig)); }
                    gp.push_back(v); sum += v;
                }
                for (auto& v : gp) v /= sum;
            }
            double ph = 0;
            for (long long ii = a0; ii < (long long)s1; ii++) {
                if (ii < 0) { ph += 2 * M_PI * carrier / R; continue; }
                const size_t i = (size_t)ii;
                double fq = 0;
                const long long rel = ii - a0;
                for (int k = -4; k <= 4; k++) {
                    const long long sidx = rel + k;
                    if (sidx >= 0) fq += gp[(size_t)(k + 4)] * bits[(size_t)(sidx / 3) % bits.size()];
                }
                ph += 2 * M_PI * (carrier + 288e3 * fq) / R;
                const double e = std::min(1.0, std::min((double)(ii - a0), (double)((long long)s1 - ii)) / 28.0);  // 8 us ramps
                const double ramp = 0.5 - 0.5 * std::cos(M_PI * e);
                re[i] += amp * ramp * std::cos(ph);
                im[i] += amp * ramp * std::sin(ph);
            }
        }
    std::normal_distribution<double> g(0, std::sqrt(std::pow(10.0, noiseDbfs / 10) / 2) * 127.5);
    std::vector<uint8_t> out(2 * n);
    for (size_t i = 0; i < n; i++) {
        out[2 * i] = (uint8_t)std::max(0.0, std::min(255.0, std::floor(re[i] + g(rng) + 128)));
        out[2 * i + 1] = (uint8_t)std::max(0.0, std::min(255.0, std::floor(im[i] + g(rng) + 128)));
    }
    return out;
}

static void feed(DectRx& d, const std::vector<uint8_t>& iq) {
    for (size_t i = 0; i < iq.size(); i += 16384) d.onSamples(iq.data() + i, std::min<size_t>(16384, iq.size() - i));
}
static double perFrame(const DectRx::Carrier& c) { return c.frames ? (double)c.slots / (double)c.frames : 0; }
static double busy(const DectRx::Carrier& c) { return c.bins ? (double)c.busyBins / (double)c.bins : 0; }
static double levelDb(const DectRx::Carrier& c) { return c.busyBins ? 10 * std::log10(c.powerSum / (double)c.busyBins) : -999; }

static std::string readFile(const std::string& p) {
    std::ifstream f(p);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    const std::string root = argc > 1 ? argv[1] : ".";

    printf("carriers and frame\n");
    {
        bool ok = DectRx::carrierHz(0) == 1897344000 && DectRx::carrierHz(9) == 1881792000;
        for (int w = 0; w < DectRx::kWindows; w++)
            ok &= DectRx::windowHz(w) + R / 4 == DectRx::carrierHz(2 * w) && DectRx::windowHz(w) - R / 4 == DectRx::carrierHz(2 * w + 1);
        CHECK(ok, "carriers 1897.344 - c x 1.728 MHz (c = 0..9, down to 1881.792), five windows of two at +-864 kHz");
        CHECK(DectRx::kBinsPerFrame * DectRx::kBinSamples * DectRx::kDecim == R / 100, "a frame of 10 ms is %d bins of %d samples at 864 kS/s",
              DectRx::kBinsPerFrame, DectRx::kBinSamples);
    }

    printf("bursts in window 1 (carriers 2 and 3)\n");
    {
        DectRx d;
        d.retuned(DectRx::windowHz(1), 0);
        // carrier 2: a call (slots 0 and 12) at -20 dBFS; carrier 3: a base station's beacon (slot 5) at -35 dBFS
        feed(d, make({{0, 0, 1, -20}, {0, 12, 1, -20}, {1, 5, 1, -35}}, 100, -45));
        const auto s = d.stats();
        const auto& c2 = s.c[2];
        const auto& c3 = s.c[3];
        CHECK(c2.frames >= 98 && c3.frames >= 98 && s.window == 1, "frames watched: %llu, %llu", (unsigned long long)c2.frames, (unsigned long long)c3.frames);
        CHECK(std::fabs(perFrame(c2) - 2) < 0.05 && std::fabs(perFrame(c3) - 1) < 0.05 && c2.maxSlots == 2 && c3.maxSlots == 1,
              "slots per frame: carrier 2 %.2f (2), carrier 3 %.2f (1), most in a frame %d and %d", perFrame(c2), perFrame(c3), c2.maxSlots, c3.maxSlots);
        CHECK(std::fabs(busy(c2) - 0.0736) < 0.01 && std::fabs(busy(c3) - 0.0368) < 0.008,
              "time occupied: %.2f %% (7.36), %.2f %% (3.68)", 100 * busy(c2), 100 * busy(c3));
        CHECK(std::fabs(levelDb(c2) + 20) < 1.5 && std::fabs(levelDb(c3) + 35) < 1.5, "level of the bursts: %.1f dBFS (-20), %.1f dBFS (-35)", levelDb(c2), levelDb(c3));
        CHECK(!std::isnan(c2.floorDb) && std::fabs(c2.floorDb - c3.floorDb) < 2, "floors %.1f and %.1f dBFS per bin", c2.floorDb, c3.floorDb);
        bool others = true;
        for (int c = 0; c < 10; c++) if (c != 2 && c != 3) others &= s.c[c].frames == 0;
        CHECK(others, "the other carriers are not watched in this window");
    }

    printf("noise, weak bursts, a strong neighbour in the window\n");
    {
        DectRx d;
        d.retuned(DectRx::windowHz(0), 0);
        feed(d, make({}, 60, -40));
        auto s = d.stats();
        CHECK(s.c[0].slots == 0 && s.c[1].slots == 0 && busy(s.c[0]) < 0.002 && busy(s.c[1]) < 0.002,
              "noise only: %llu and %llu slots, %.3f %% and %.3f %% busy", (unsigned long long)s.c[0].slots, (unsigned long long)s.c[1].slots, 100 * busy(s.c[0]), 100 * busy(s.c[1]));
        // the floor per bin of -40 dBFS noise after the channel filter is about -44.9 dBFS: a burst 4 dB
        // over it is not counted, one 18 dB over it is
        DectRx w;
        w.retuned(DectRx::windowHz(0), 0);
        feed(w, make({{0, 3, 1, -41}, {1, 7, 1, -27}}, 60, -40));
        s = w.stats();
        CHECK(s.c[0].slots == 0 && std::fabs(perFrame(s.c[1]) - 1) < 0.05,
              "a burst 4 dB over the floor: %llu slots; 18 dB over it: %.2f per frame", (unsigned long long)s.c[0].slots, perFrame(s.c[1]));
        DectRx x;
        x.retuned(DectRx::windowHz(0), 0);
        std::vector<Burst> full;
        for (int k = 0; k < 24; k++) full.push_back({0, k, 1, -5});
        feed(x, make(full, 60, -45));
        s = x.stats();
        CHECK(std::fabs(perFrame(s.c[0]) - 24) < 0.1 && s.c[1].slots == 0 && busy(s.c[1]) < 0.002,
              "all 24 slots at -5 dBFS: %.2f per frame; the other carrier of the window %llu slots, %.3f %% busy",
              perFrame(s.c[0]), (unsigned long long)s.c[1].slots, 100 * busy(s.c[1]));
    }

    printf("slot lengths\n");
    {
        DectRx d;
        d.retuned(DectRx::windowHz(2), 0);
        // carrier 4: a double slot (slots 2-3) and two full slots back to back (8, 9); carrier 5: 22 and 23
        feed(d, make({{0, 2, 2, -25}, {0, 8, 1, -25}, {0, 9, 1, -25}, {1, 22, 1, -30}, {1, 23, 1, -30}}, 80, -45));
        const auto s = d.stats();
        CHECK(std::fabs(perFrame(s.c[4]) - 4) < 0.05 && std::fabs((double)s.c[4].bursts / (double)s.c[4].frames - 3) < 0.05,
              "double slot = 2, two full slots back to back = 2 bursts: %.2f slots, %.2f bursts per frame", perFrame(s.c[4]), (double)s.c[4].bursts / (double)s.c[4].frames);
        CHECK(std::fabs(perFrame(s.c[5]) - 2) < 0.05, "slots 22 and 23 across the frame's end: %.2f per frame", perFrame(s.c[5]));
    }

    printf("retunes\n");
    {
        DectRx d;
        // the samples from before the retune are skipped; a burst under way at the start is not counted
        const auto before = make({{0, 0, 1, -10}}, 3, -45, 3);
        d.retuned(DectRx::windowHz(3), before.size());
        feed(d, before);
        CHECK(d.stats().c[6].frames == 0, "skipped bytes are not watched");
        // the window starts in the middle of a double-slot burst (it began 300 us earlier)
        feed(d, make({{0, 0, 2, -20}}, 20, -45, 4, -300e-6));
        auto s = d.stats();
        CHECK(s.c[6].frames == 20 && s.c[6].bursts == 19 && s.c[6].slots == 38,
              "a burst under way at the start is left out: %llu bursts, %llu slots in %llu frames (19, 38, 20)",
              (unsigned long long)s.c[6].bursts, (unsigned long long)s.c[6].slots, (unsigned long long)s.c[6].frames);
        const uint64_t f6 = s.c[6].frames;
        d.retuned(1890000000, 0);  // not a DECT window
        feed(d, make({{0, 0, 1, -10}}, 5, -45));
        s = d.stats();
        CHECK(s.window == -1 && s.c[6].frames == f6 && s.dwells == 1, "another frequency: nothing watched (window %d, %llu dwells)", s.window, (unsigned long long)s.dwells);
        d.reset();
        s = d.stats();
        CHECK(s.c[6].frames == 0 && s.dwells == 0 && std::isnan(s.c[6].floorDb), "reset: all counters back to zero");
        const std::string r = DectRx::record(d.stats());
        int seps = 0;
        for (char ch : r) seps += ch == '\x1e';
        CHECK(seps == 10, "record: a header and ten carriers (%d)", seps);
    }

    printf("through the HackRF (6.912 MS/s, fake libhackrf)\n");
    {
        int err = 1;
        HackRfSdr* h = HackRfSdr::open(open("/dev/null", O_RDONLY), &err);
        CHECK(h && h->setSampleRate(DectRx::kInputRate) == 0 && fakehrf::rate == 6912000.0, "the engine's 3.456 MS/s from %.3f MS/s", fakehrf::rate.load() / 1e6);
        // window 1: carrier 2 (+864 kHz) bursts at -20 dBFS once a frame; a carrier outside the window at
        // -2.592 MHz (carrier 4's place), at -3 dBFS all the time: it would fold onto +864 kHz without the
        // HackRF's filter
        fakehrf::set({{864000, 12.75, 0, 368e-6, 0.01}, {-2592000, 90}}, 0.6);
        DectRx d;
        d.retuned(DectRx::windowHz(1), 0);
        struct Ctx { DectRx* d; HackRfSdr* h; size_t n; } ctx{&d, h, 0};
        h->readAsync([](unsigned char* b, uint32_t n, void* c) {
            auto* x = static_cast<Ctx*>(c);
            x->d->onSamples(b, n);
            x->n += n;
            if (x->n >= 2 * 3456000 / 2 && x->n - n < 2 * 3456000 / 2) x->h->cancel();  // 0.5 s
        }, &ctx, 0);
        const auto s = d.stats();
        CHECK(s.c[2].frames >= 40 && std::fabs(perFrame(s.c[2]) - 1) < 0.05 && std::fabs(levelDb(s.c[2]) + 20) < 1.5,
              "carrier 2: %.2f slots per frame at %.1f dBFS (1 at -20)", perFrame(s.c[2]), levelDb(s.c[2]));
        CHECK(s.c[3].slots == 0 && busy(s.c[3]) < 0.002, "carrier 3 beside it: %llu slots, %.3f %% busy", (unsigned long long)s.c[3].slots, 100 * busy(s.c[3]));
        delete h;
        fakehrf::set({}, 0);
    }

    printf("energy only\n");
    {
        // the view's native code: no demodulator, no decoder, no phase (atan2/arg: frequency or
        // phase demodulation), no recording, no file and no FIFO
        const std::string src = readFile(root + "/app/src/main/cpp/dect.h") + readFile(root + "/app/src/main/cpp/dect.cpp");
        std::string code;
        for (size_t i = 0; i < src.size(); i++) {
            if (src.compare(i, 2, "//") == 0) { while (i < src.size() && src[i] != '\n') i++; code += '\n'; }
            else code += src[i];
        }
        const char* banned[] = {"atan", "arg(", "demod", "Demod", "decode", "Decode", "Decoder", "slicer", "sync", "Sync", "crc", "Crc", "CRC",
                                "fopen", "ofstream", "FILE", "write(", "Recorder", "record(", "iqRec", "Fifo", "fifo", "#include \"dsp.h\"",
                                "#include \"analog_rx.h\"", "#include \"recorder.h\"", "#include \"fifo_writer.h\""};
        std::string found;
        for (const char* b : banned) {
            size_t at = code.find(b);
            // DectRx::record() is the counters' text for the app (std::string), not a recording
            auto isOwn = [&](size_t p) { return (p >= 8 && code.compare(p - 8, 8, "DectRx::") == 0) || (p >= 12 && code.compare(p - 12, 12, "std::string ") == 0); };
            if (std::string(b) == "record(") while (at != std::string::npos && isOwn(at)) at = code.find(b, at + 1);
            if (at != std::string::npos) found += std::string(" ") + b;
        }
        CHECK(code.size() > 1000 && found.empty(), "dect.h and dect.cpp, comments aside: none of the words of demodulation, decoding or recording%s", found.c_str());
        // includes: only common.h and the standard library
        bool inc = true;
        std::string bad;
        for (size_t at = code.find("#include"); at != std::string::npos; at = code.find("#include", at + 1)) {
            const std::string line = code.substr(at, code.find('\n', at) - at);
            if (line.find('<') == std::string::npos && line.find("\"common.h\"") == std::string::npos && line.find("\"dect.h\"") == std::string::npos) { inc = false; bad += " " + line; }
        }
        CHECK(inc, "includes: common.h and the standard library only%s", bad.c_str());
    }

    printf(fails ? "FAILED: %d\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
