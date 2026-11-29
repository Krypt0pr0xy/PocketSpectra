// AFC host test: stations that lie beside the tuned frequency must be pulled in (AM, NFM, CW),
// pure noise and a strong neighbouring channel must not move the AFC, switched off it stays 0.
#include "analog_rx.h"
#include <algorithm>
#include <cstdio>
#include <random>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

template <class G>
static std::vector<uint8_t> gen(double secs, double fs, float noise, G g) {
    size_t n = secs * fs;
    std::vector<uint8_t> b(2 * n);
    std::mt19937 rng(7);
    std::normal_distribution<float> nd(0, noise);
    for (size_t i = 0; i < n; i++) {
        auto c = g(i / fs);
        b[2 * i] = std::clamp((int)lrint(127.4 + 100 * (c.real() + nd(rng))), 0, 255);
        b[2 * i + 1] = std::clamp((int)lrint(127.4 + 100 * (c.imag() + nd(rng))), 0, 255);
    }
    return b;
}

// Runs the signal and returns the AFC value at the end; afcOn switches the AFC.
template <class G>
static float run(Demod d, int bw, double secs, float noise, bool afcOn, G g, float* audioTone = nullptr) {
    const double fs = 1920000, off = -250000;
    AudioOut ao;
    AnalogRx rx(ao);
    rx.setOffset(off);
    rx.setDemod(d, bw);
    rx.setSquelch(-200);
    rx.setAfc(afcOn);
    auto b = gen(secs, fs, noise, [&](double t) { return g(t, off); });
    for (size_t i = 0; i < b.size(); i += 65536) rx.onSamples(b.data() + i, std::min<size_t>(65536, b.size() - i));
    (void)audioTone;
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
    // noise only: must stay near zero
    a = run(Demod::AM, 8000, 2.0, 0.2f, true, [&](double, double) { return std::complex<float>(0, 0); });
    CHECK(std::fabs(a) < 200, "nur Rauschen -> AFC %.0f Hz (bleibt ruhig)", a);
    // strong neighbour 8.33 kHz away (aviation channel spacing), no signal on our channel
    a = run(Demod::AM, 8000, 2.0, 0.01f, true, [&](double t, double off) {
        double m = 0.6 * (1 + 0.7 * sin(2 * PI * 800 * t));
        double w = 2 * PI * (off + 8333) * t;
        return std::complex<float>(m * cos(w), m * sin(w));
    });
    CHECK(std::fabs(a) < 400, "starker Nachbarkanal 8,33 kHz -> AFC %.0f Hz (nicht eingefangen)", a);
    // switched off: stays at 0
    a = run(Demod::AM, 8000, 1.0, 0.01f, false, [&](double t, double off) {
        double w = 2 * PI * (off + 1400) * t;
        return std::complex<float>(0.3 * cos(w), 0.3 * sin(w));
    });
    CHECK(a == 0.f, "AFC aus -> %.0f Hz", a);
    printf(fails ? "AFC TEST FAILED (%d)\n" : "afc: all checks passed\n", fails);
    return fails ? 1 : 0;
}
