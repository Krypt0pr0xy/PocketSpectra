// Global SNR display: AnalogRx measures the SNR of the channel in every mode (WfmMonitor::snrDb).
// Signal: FM (WFM/NFM) or AM carrier at an exact SNR inside the channel width, plus white noise
// over the whole 1.92 MHz, as RTL-SDR cu8. The display must read the true SNR within 2 dB
// (noise alone ~0 dB) and must not depend on where the station lies in the band.
// Usage: snr_test            all checks
//        snr_test sweep      table of true vs. shown values
#include "analog_rx.h"
#include <cstdio>
#include <cstring>
#include <random>

struct Case { const char* name; Demod d; int bw; double chanHz; int rate = 1920000; };

// Shown SNR for a station with true in-channel SNR [snrDb] (-99 = no station).
static float measure(const Case& c, double snrDb, double off) {
  const double fs = c.rate;
  AudioOut ao; AnalogRx rx(ao);
  if (c.rate != 1920000) rx.setInputRate(c.rate);
  rx.setDemod(c.d, c.bw);
  rx.setOffset(off);
  // noise power per complex sample: 2 sigma^2 (cu8 units); in the channel: 2 sigma^2 B / fs
  const double sigma = 6.0;
  double pn = 2 * sigma * sigma * c.chanHz / fs;
  double amp = snrDb < -90 ? 0 : std::sqrt(pn * std::pow(10, snrDb / 10));
  std::mt19937 rng(3); std::normal_distribution<double> nd(0, sigma);
  std::vector<uint8_t> buf(2 * 19200);
  double ph = 0, mph = 0;
  const int blocks = (int)(2 * fs / (buf.size() / 2));
  for (int blk = 0; blk < blocks; blk++) {  // 2 s
    for (size_t i = 0; i < buf.size() / 2; i++) {
      double re, im;
      if (c.d == Demod::AM) {
        mph += 2 * M_PI * 1000 / fs;
        double a = amp / std::sqrt(1 + 0.5 * 0.5 / 2) * (1 + 0.5 * std::sin(mph));  // same mean power
        ph += 2 * M_PI * off / fs;
        re = a * std::cos(ph); im = a * std::sin(ph);
      } else {
        double dev = c.d == Demod::WFM ? 50000 : 2500;
        mph += 2 * M_PI * 1000 / fs;
        ph += 2 * M_PI * (off + dev * std::sin(mph)) / fs;
        re = amp * std::cos(ph); im = amp * std::sin(ph);
      }
      buf[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + re + nd(rng)), 0, 255);
      buf[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + im + nd(rng)), 0, 255);
    }
    rx.onSamples(buf.data(), buf.size());
  }
  return rx.snrDb();
}

int main(int argc, char** argv) {
  bool sweep = argc > 1 && !strcmp(argv[1], "sweep");
  // channel width the monitor uses: WFM +-60 kHz, otherwise the filter bandwidth
  const Case cases[] = {
    {"UKW", Demod::WFM, 0, 120000}, {"NFM 12,5k", Demod::NFM, 12500, 12500},
    {"NFM 25k", Demod::NFM, 25000, 25000}, {"AM 8k", Demod::AM, 8000, 8000}, {"NFM 12,5k bei 240 kS/s", Demod::NFM, 12500, 12500, AnalogRx::kNarrowRate},
  };
  int fails = 0, checks = 0;
  for (auto& c : cases) {
    if (sweep) printf("%s:", c.name);
    for (double s : {-99.0, 0.0, 6.0, 10.0, 20.0, 30.0}) {
      for (double off : c.rate == 1920000 ? std::vector<double>{300000.0, -500000.0} : std::vector<double>{-50000.0, 50000.0}) {
        float v = measure(c, s, off);
        if (sweep) { printf("  %g->%.1f", s, v); continue; }
        // noise alone and 0 dB: below 4 dB; otherwise within 2 dB (FM at low SNR spreads
        // beyond the channel, so 6 dB may read up to 3 dB low)
        bool ok = s < -90 ? v < 3.f : s == 0 ? v < 4.5f : std::fabs(v - s) <= (s <= 6 ? 3.f : 2.f);
        checks++;
        if (!ok) { fails++; printf("FEHLER %s SNR %g dB bei %+.0f kHz: Anzeige %.1f dB\n", c.name, s, off / 1e3, v); }
      }
    }
    if (sweep) printf("\n");
  }
  if (sweep) return 0;
  printf("SNR-Anzeige: %d/%d Prüfungen bestanden\nRESULT %s\n", checks - fails, checks, fails ? "FEHLER" : "OK");
  return fails ? 1 : 0;
}
