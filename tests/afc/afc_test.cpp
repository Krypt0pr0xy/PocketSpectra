// AFC host test: stations that lie beside the tuned frequency must be pulled in (AM, NFM also at
// a deviation large for the filter, CW), noise alone must not move the AFC, with the squelch
// closed, open or switched off, and neither must a strong neighbouring channel; switched off it
// stays 0.
#include "analog_rx.h"
#include <algorithm>
#include <cstdio>
#include <random>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

// Gaussian noise from the generator's raw output (Box-Muller): the same numbers with every standard
// library, unlike std::normal_distribution
static double gauss(std::mt19937& rng) {
    const double u1 = (rng() + 0.5) / 4294967296.0, u2 = (rng() + 0.5) / 4294967296.0;
    return std::sqrt(-2 * std::log(u1)) * std::cos(2 * M_PI * u2);
}

template <class G>
static std::vector<uint8_t> gen(double secs, double fs, float noise, G g, unsigned seed) {
    size_t n = secs * fs;
    std::vector<uint8_t> b(2 * n);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < n; i++) {
        auto c = g(i / fs);
        b[2 * i] = std::clamp((int)lrint(127.4 + 100 * (c.real() + noise * gauss(rng))), 0, 255);
        b[2 * i + 1] = std::clamp((int)lrint(127.4 + 100 * (c.imag() + noise * gauss(rng))), 0, 255);
    }
    return b;
}

// Runs the signal and returns the AFC value at the end; afcOn switches the AFC. squelch: -200 is
// always open; peak, if given, gets the largest AFC value on the way.
template <class G>
static float run(Demod d, int bw, double secs, float noise, bool afcOn, G g, unsigned seed = 7, float squelch = -200, float* peak = nullptr) {
    const double fs = 1920000, off = -250000;
    AudioOut ao;
    AnalogRx rx(ao);
    rx.setOffset(off);
    rx.setDemod(d, bw);
    rx.setSquelch(squelch);
    rx.setAfc(afcOn);
    auto b = gen(secs, fs, noise, [&](double t) { return g(t, off); }, seed);
    for (size_t i = 0; i < b.size(); i += 65536) {
        rx.onSamples(b.data() + i, std::min<size_t>(65536, b.size() - i));
        if (peak) *peak = std::max(*peak, std::fabs(rx.afcHz()));
    }
    return rx.afcHz();
}

int main() {
    const double PI = M_PI;
    // AM: carrier 1.4 kHz too high, 8 kHz filter
    float a = run(Demod::AM, 8000, 1.5, 0.01f, true, [&](double t, double off) {
        double m = 0.3 * (1 + 0.7 * sin(2 * PI * 800 * t));
        double w = 2 * PI * (off + 1400) * t;
        return std::complex<float>(m * cos(w), m * sin(w));
    });
    CHECK(std::fabs(a - 1400) < 40, "AM 1400 Hz daneben -> AFC %.0f Hz", a);
    // AM-Sync, carrier 2.5 kHz too low
    a = run(Demod::SAM, 8000, 1.5, 0.01f, true, [&](double t, double off) {
        double m = 0.3 * (1 + 0.6 * sin(2 * PI * 500 * t));
        double w = 2 * PI * (off - 2500) * t;
        return std::complex<float>(m * cos(w), m * sin(w));
    });
    CHECK(std::fabs(a + 2500) < 60, "AM-Sync 2500 Hz daneben -> AFC %.0f Hz", a);
    // NFM voice-like (two tones, 3 kHz deviation), 3 kHz too high
    double ph = 0, last = 0;
    a = run(Demod::NFM, 12500, 1.5, 0.01f, true, [&](double t, double off) {
        double dt = t - last;
        last = t;
        ph += 2 * PI * (off + 3000 + 2000 * sin(2 * PI * 700 * t) + 1000 * sin(2 * PI * 1900 * t)) * dt;
        return std::complex<float>(0.5 * cos(ph), 0.5 * sin(ph));
    });
    CHECK(std::fabs(a - 3000) < 80, "NFM 3000 Hz daneben -> AFC %.0f Hz", a);
    // NFM with a deviation of 0.4 of the filter width (a steady tone or AFSK, as a data or test
    // signal sends it): its phase turns so far that it hardly agrees with itself at the AFC's lag;
    // it is pulled in by its constant envelope
    struct { int bw; double dev, tone, offHz; const char* name; } wide[] = {{12500, 5000, 1000, 2000, "12,5"}, {6250, 2500, 1000, 800, "6,25"}};
    for (auto& c : wide) {
        ph = 0, last = 0;
        a = run(Demod::NFM, c.bw, 2.0, 0.01f, true, [&](double t, double off) {
            double dt = t - last;
            last = t;
            ph += 2 * PI * (off + c.offHz + c.dev * sin(2 * PI * c.tone * t)) * dt;
            return std::complex<float>(0.3 * cos(ph), 0.3 * sin(ph));
        });
        CHECK(std::fabs(a - c.offHz) < 60, "NFM %.0f Hz Hub im %s-kHz-Filter, %.0f Hz daneben -> AFC %.0f Hz", c.dev, c.name, c.offHz, a);
    }
    // continuous 1200 Bd AFSK (1200/2200 Hz), 4 kHz deviation in the 12.5 kHz filter, 1.5 kHz too high
    {
        std::mt19937 bits(5);
        double aph = 0;
        int bit = 0;
        long sym = -1;
        ph = 0, last = 0;
        a = run(Demod::NFM, 12500, 3.0, 0.01f, true, [&](double t, double off) {
            double dt = t - last;
            last = t;
            long k = (long)(t * 1200);
            if (k != sym) { sym = k; bit = bits() & 1; }
            aph += 2 * PI * (bit ? 1200 : 2200) * dt;
            ph += 2 * PI * (off + 1500 + 4000 * sin(aph)) * dt;
            return std::complex<float>(0.3 * cos(ph), 0.3 * sin(ph));
        });
        CHECK(std::fabs(a - 1500) < 60, "AFSK 1200 Bd, 4 kHz Hub, 1500 Hz daneben -> AFC %.0f Hz", a);
    }
    // CW: carrier 300 Hz low, keyed on/off
    a = run(Demod::CW, 500, 1.5, 0.01f, true, [&](double t, double off) {
        double key = fmod(t, 0.2) < 0.12 ? 0.3 : 0.0;
        double w = 2 * PI * (off - 300) * t;
        return std::complex<float>(key * cos(w), key * sin(w));
    });
    CHECK(std::fabs(a + 300) < 30, "CW 300 Hz daneben -> AFC %.0f Hz", a);
    // CW as strong as the noise in the 500 Hz filter while the key is down: still pulled in
    a = run(Demod::CW, 500, 3.0, 0.2f, true, [&](double t, double off) {
        double key = fmod(t, 0.2) < 0.12 ? 0.01 : 0.0;
        double w = 2 * PI * (off - 300) * t;
        return std::complex<float>(key * cos(w), key * sin(w));
    });
    CHECK(std::fabs(a + 300) < 60, "schwaches CW im Rauschen, 300 Hz daneben -> AFC %.0f Hz", a);
    // noise only. The squelch closed (10 dB above this noise, as a listener sets it): nothing moves.
    const auto none = [&](double, double) { return std::complex<float>(0, 0); };
    float peak = 0;
    a = run(Demod::AM, 8000, 2.0, 0.2f, true, none, 7, -30, &peak);
    CHECK(a == 0.f && peak == 0.f, "nur Rauschen, Rauschsperre zu -> AFC %.0f Hz (höchstens %.0f Hz)", a, peak);
    // The squelch open (its threshold 20 dB under this noise) or switched off (-200): the AFC has
    // to tell by itself that there is no station. The channel filter makes noise alike from sample
    // to sample, and an AFC that takes that for a carrier follows the noise's phase in a random
    // walk (measured before the fix, 8 kHz filter: 150 Hz RMS after 2 s, 330 Hz after 8 s, up to
    // 580 Hz on the way; 12.5 kHz NFM up to 690 Hz, CW 140 Hz). Three noise seeds per mode and
    // squelch setting; one single step in a narrow filter would be about 20 Hz.
    struct { Demod d; int bw; const char* name; } modes[] = {{Demod::AM, 8000, "AM 8 kHz"}, {Demod::SAM, 8000, "AM-Sync 8 kHz"}, {Demod::NFM, 12500, "NFM 12,5 kHz"}, {Demod::NFM, 6250, "NFM 6,25 kHz"}, {Demod::CW, 500, "CW 500 Hz"}};
    for (auto& mo : modes) {
        for (float sq : {-60.f, -200.f}) {
            peak = 0;
            for (unsigned seed = 1; seed <= 3; seed++) run(mo.d, mo.bw, 2.0, 0.2f, true, none, seed, sq, &peak);
            CHECK(peak < 50, "nur Rauschen, %s, Rauschsperre %s, 3 Folgen -> AFC höchstens %.0f Hz (bleibt ruhig)", mo.name, sq > -100 ? "offen" : "aus", peak);
        }
    }
    // strong neighbour 8.33 kHz away (aviation channel spacing), no signal on our channel: what the
    // filter lets through of it is far weaker than the noise in the channel and does not count
    // (before the fix it pulled the walk to its side: 290 to 610 Hz after 2 s). Captured would be
    // the limit of 4000 Hz.
    peak = 0;
    for (unsigned seed = 1; seed <= 3; seed++) {
        run(Demod::AM, 8000, 2.0, 0.01f, true, [&](double t, double off) {
            double m = 0.6 * (1 + 0.7 * sin(2 * PI * 800 * t));
            double w = 2 * PI * (off + 8333) * t;
            return std::complex<float>(m * cos(w), m * sin(w));
        }, seed, -200, &peak);
    }
    CHECK(peak < 200, "starker Nachbarkanal 8,33 kHz, 3 Folgen -> AFC höchstens %.0f Hz (nicht eingefangen)", peak);
    // switched off: stays at 0
    a = run(Demod::AM, 8000, 1.0, 0.01f, false, [&](double t, double off) {
        double w = 2 * PI * (off + 1400) * t;
        return std::complex<float>(0.3 * cos(w), 0.3 * sin(w));
    });
    CHECK(a == 0.f, "AFC aus -> %.0f Hz", a);
    printf(fails ? "AFC TEST FAILED (%d)\n" : "afc: all checks passed\n", fails);
    return fails ? 1 : 0;
}
