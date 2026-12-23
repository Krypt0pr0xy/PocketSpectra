// AFC host test: stations that lie beside the tuned frequency must be pulled in (AM, NFM, CW),
// a strong neighbouring channel must not move the AFC, switched off it stays 0. Noise alone: with
// the squelch closed the AFC stays at 0; with the squelch open it wanders (the channel filter makes
// noise coherent from sample to sample), and the test bounds that walk over 10 noise seeds.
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
    // CW: carrier 300 Hz low, keyed on/off
    a = run(Demod::CW, 500, 1.5, 0.01f, true, [&](double t, double off) {
        double key = fmod(t, 0.2) < 0.12 ? 0.3 : 0.0;
        double w = 2 * PI * (off - 300) * t;
        return std::complex<float>(key * cos(w), key * sin(w));
    });
    CHECK(std::fabs(a + 300) < 30, "CW 300 Hz daneben -> AFC %.0f Hz", a);
    // noise only. The squelch closed (10 dB above this noise, as a listener sets it): nothing moves.
    const auto none = [&](double, double) { return std::complex<float>(0, 0); };
    float peak = 0;
    a = run(Demod::AM, 8000, 2.0, 0.2f, true, none, 7, -30, &peak);
    CHECK(a == 0.f && peak == 0.f, "nur Rauschen, Rauschsperre zu -> AFC %.0f Hz (höchstens %.0f Hz)", a, peak);
    // The squelch open: the AFC follows the noise in the 8 kHz filter in a random walk (measured over
    // 40 seeds: 150 Hz RMS after 2 s, at most 410 Hz on the way; its limit is +-4000 Hz). One seed against
    // 200 Hz failed for every fifth seed and with another standard library's noise, so 10 seeds are
    // run and the walk as a whole is bounded: capturing the noise like a carrier would run to the limit.
    double sum2 = 0;
    peak = 0;
    for (unsigned seed = 1; seed <= 10; seed++) {
        a = run(Demod::AM, 8000, 2.0, 0.2f, true, none, seed, -200, &peak);
        sum2 += (double)a * a;
    }
    const double rms = std::sqrt(sum2 / 10);
    CHECK(rms < 300 && peak < 1000, "nur Rauschen, Rauschsperre offen, 10 Folgen -> AFC %.0f Hz RMS nach 2 s, höchstens %.0f Hz (wandert, wird nicht gefangen)", rms, peak);
    // strong neighbour 8.33 kHz away (aviation channel spacing), no signal on our channel. What the
    // filter lets through of it pulls the walk to its side (measured over 8 seeds: 290 to 610 Hz after
    // 2 s, up to 1100 Hz after 6 s), so one seed against 400 Hz passed by luck here too. Captured
    // would be the limit of 4000 Hz: 6 seeds, none beyond 1500 Hz.
    peak = 0;
    double sum = 0;
    for (unsigned seed = 1; seed <= 6; seed++) {
        sum += run(Demod::AM, 8000, 2.0, 0.01f, true, [&](double t, double off) {
            double m = 0.6 * (1 + 0.7 * sin(2 * PI * 800 * t));
            double w = 2 * PI * (off + 8333) * t;
            return std::complex<float>(m * cos(w), m * sin(w));
        }, seed, -200, &peak);
    }
    CHECK(peak < 1500, "starker Nachbarkanal 8,33 kHz, 6 Folgen -> AFC im Mittel %.0f Hz, höchstens %.0f Hz (nicht eingefangen)", sum / 6, peak);
    // switched off: stays at 0
    a = run(Demod::AM, 8000, 1.0, 0.01f, false, [&](double t, double off) {
        double w = 2 * PI * (off + 1400) * t;
        return std::complex<float>(0.3 * cos(w), 0.3 * sin(w));
    });
    CHECK(a == 0.f, "AFC aus -> %.0f Hz", a);
    printf(fails ? "AFC TEST FAILED (%d)\n" : "afc: all checks passed\n", fails);
    return fails ? 1 : 0;
}
