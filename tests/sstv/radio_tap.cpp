// Puts SSTV audio on a radio carrier (FM like the ISS, or USB like shortwave), receives it with
// the app's AnalogRx at 1.92 MS/s and writes what the audio tap delivers (48 kHz float32).
// Usage: radio_tap <in.f32> <out.f32> <fm|fmw|usb> [snr_db] [bandwidth_hz] [narrow|full|narrow-agc|full-agc] [pcm.raw]
//   fmw = wide FM, 17 kHz deviation, like NOAA APT; bandwidth 0 = the mode's own
//   narrow = at AnalogRx's reduced input rate (240 kS/s, the input of a fixed channel in the app):
//   an eighth of the samples to make and to receive. The SNR in the channel is the same at both
//   rates. For the tables that test a decoder behind the receiver, not the receiver's full input.
//   -agc: signal and noise are turned down together where the noise would pass 35 converter steps
//   (as the gain control keeps the converter out of clipping), for comparing the two inputs at a low
//   SNR: without it the noise per sample, 2.8 times as high at the full input, clips the 8 bits there.
//   pcm.raw (an existing file): the discriminator tap for multimon-ng (22050 Hz s16) is written
//   there too, as the app feeds APRS at 1200 Bd.
#include "analog_rx.h"
#include <cmath>
#include <fstream>
#include <random>

int main(int argc, char** argv) {
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<float> audio;
    float v;
    while (f.read((char*)&v, 4)) audio.push_back(v);
    const std::string mode = argv[3];
    const bool wide = mode == "fmw";
    const bool fm = mode == "fm" || wide;
    const double dev = wide ? 17000.0 : 3000.0;
    const double snrDb = argc > 4 ? atof(argv[4]) : 30;
    const int bw = argc > 5 && atoi(argv[5]) > 0 ? atoi(argv[5]) : wide ? 40000 : fm ? 12500 : 3000;
    const std::string in = argc > 6 ? argv[6] : "";
    const bool narrow = in.rfind("narrow", 0) == 0, agc = in.size() > 4 && in.compare(in.size() - 4, 4, "-agc") == 0;
    const double fs = narrow ? AnalogRx::kNarrowRate : 1920000, off = narrow ? 30000 : 200000, up = fs / 48000;  // x5 or x40

    // analytic audio for USB (Hilbert FIR, Blackman window)
    std::vector<std::complex<float>> ana(audio.size());
    if (!fm) {
        const int L = 201;
        std::vector<float> h(L);
        for (int i = 0; i < L; i++) {
            int n = i - L / 2;
            double w = 0.42 - 0.5 * cos(2 * M_PI * i / (L - 1)) + 0.08 * cos(4 * M_PI * i / (L - 1));
            h[i] = (n % 2) ? (float)(2.0 / (M_PI * n) * w) : 0.f;
        }
        for (size_t t = 0; t < audio.size(); t++) {
            float q = 0;
            for (int i = 0; i < L; i++) {
                long k = (long)t - i + L / 2;
                if (k >= 0 && k < (long)audio.size()) q += h[i] * audio[k];
            }
            ana[t] = {audio[t], q};
        }
    }

    std::mt19937 rng(7);
    double sigAmp = 0.35, noise = sigAmp / std::pow(10.0, snrDb / 20) * std::sqrt(up / 2);
    if (agc && noise > 0.35) { sigAmp *= 0.35 / noise; noise = 0.35; }
    std::normal_distribution<float> nd(0.f, (float)noise);
    AudioOut ao;
    AnalogRx rx(ao);
    if (narrow) rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(off);
    rx.setDemod(fm ? Demod::NFM : Demod::USB, bw);
    rx.setAudioTap(true);
    if (argc > 7) rx.setPcmTap(argv[7]);
    std::ofstream o(argv[2], std::ios::binary);
    std::vector<uint8_t> buf;
    std::vector<float> tap(48000);
    double ph = 0, carrier = 0;
    const size_t total = (size_t)(audio.size() * up);
    for (size_t s = 0; s < total; s++) {
        double pos = s / up;
        size_t k = (size_t)pos;
        double fr = pos - k;
        std::complex<double> iq;
        if (fm) {
            double a = k + 1 < audio.size() ? audio[k] * (1 - fr) + audio[k + 1] * fr : 0;
            ph += 2 * M_PI * (off + dev * a / 0.8) / fs;  // deviation at full scale
            iq = std::polar(sigAmp, ph);
        } else {
            std::complex<double> a = k + 1 < ana.size()
                ? std::complex<double>(ana[k]) * (1 - fr) + std::complex<double>(ana[k + 1]) * fr
                : std::complex<double>(0, 0);
            carrier += 2 * M_PI * off / fs;
            iq = a * sigAmp * std::polar(1.0, carrier);
        }
        buf.push_back((uint8_t)std::clamp(std::lround(127.5 + 127 * (iq.real() + nd(rng))), 0L, 255L));
        buf.push_back((uint8_t)std::clamp(std::lround(127.5 + 127 * (iq.imag() + nd(rng))), 0L, 255L));
        if (buf.size() == 65536 || s + 1 == total) {
            rx.onSamples(buf.data(), buf.size());
            buf.clear();
            size_t n;
            while ((n = rx.readAudioTap(tap.data(), tap.size())) > 0) o.write((char*)tap.data(), n * 4);
        }
    }
    rx.setPcmTap("");
}
