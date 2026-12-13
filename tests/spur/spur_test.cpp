// Spur filter (spur_filter.h): detection in the waterfall spectrum and suppression in AnalogRx.
// Interference model: harmonics n * f0(t) of a switching supply at f0 = 731.7 kHz whose frequency
// wanders slowly by about +-60 Hz (at n = 140 the line wobbles by +-8 kHz, as seen on a phone
// with an RTL-SDR Blog V3), plus noise, as RTL-SDR cu8 at 1.92 MS/s.
//   detect   only lines no station has are classified: unmodulated on an exact harmonic of the
//            stick's 28.8 MHz, or moving with the tuning. Carriers on 50/25/9 kHz rasters, TETRA-like
//            groups, MW stations on multiples of 108 kHz, a sonde and a VOR near 28.8 MHz multiples,
//            a fading carrier, CW/DCF77 carriers and a wobbling supply comb are NOT
//   wide     DAB (2.048 MS/s, flat OFDM block) and ADS-B (2.4 MS/s, 1 us pulses) on raw cu8 bytes:
//            wobbling lines removed by SpurCanceller::processCu8, the wanted signal left as it was
//   manual   marking by hand: a lone carrier (which the automatic search rightly leaves alone) is
//            found, listed and kept; noise, a broad UKW station, the DC spike are refused. Beside a
//            tuned AM station the whistle is marked, never its carrier nor its sidebands; the carrier
//            alone gives nothing marked; at 1.92 MS/s a whistle one bin from it cannot be told apart.
//            Tuned 2-4 kHz beside a station, offset carriers, an idle NFM carrier at the channel edge:
//            the station's carrier (the strongest line) is never marked; a strong whistle beside a
//            weak station is marked in SSB and removed in AM while the station's carrier shows
//   protect  wideband modes: an automatic line inside the decoder's spectrum (DAB ensemble) is
//            untouched, one outside removed, a marked one removed wherever it is; with the whole band
//            in use (ADS-B, 433 MHz) and automatic lines only the samples stay bit-exact, unconverted
//   channel  marked lines in the analog channel (ChannelSpurs): a whistle in an AM channel removed,
//            the station kept; rate change, tuning, drift, a stronger line, a signal on the line, at
//            most four notches, a sample that is not a number; automatic lines never touched; a line
//            marked on the tuned carrier left alone and not reported; USB and LSB by their real passband
//            (both whistles in USB removed, one on the other side outside); a neighbouring line is not
//            reported as removed with a removed one; a line on a carrier beside the tuned frequency
//            left alone; whistles 300 Hz-5 kHz beside an AM carrier, 6-40 dB below it: never reported
//            as removed while still there
//   ppm      the clock-harmonic rule in the stick's frame: 432 and 864 MHz, 0/5/20/50 ppm, both rates
//   scan     the scanner's spectrum leaves listed lines out, the waterfall keeps them
//   factory  factory calibration (spur_cal.h): a sweep finds a fixed line from two centres and one
//            moving with the tuning, leaves a one-off product and a weak bump out, calls wide signals
//            an antenna; its lines are notched like marked ones, but a station far stronger than the
//            calibrated line on the same frequency is never taken for it (not notched), deleting a
//            mark by hand does not delete them
// Usage: spur_test [detect|protect|wide|manual|channel|ppm|scan|factory]
#include "analog_rx.h"
#include "spectrum.h"
#include "spur_cal.h"
#include "spur_filter.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <random>
#include <chrono>

static int fails = 0, checks = 0;
// Gaussian numbers from the generator's raw output (Box-Muller): the same on every standard library
struct Gauss {
  std::mt19937 g;
  explicit Gauss(unsigned seed) : g(seed) {}
  double operator()() {
    const double u1 = (g() + 0.5) / 4294967296.0, u2 = (g() + 0.5) / 4294967296.0;
    return std::sqrt(-2 * std::log(u1)) * std::cos(2 * M_PI * u2);
  }
};
static void check(bool ok, const char* fmt, ...) {
  char msg[300];
  va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
  checks++;
  if (!ok) fails++;
  printf("   %s %s\n", ok ? "ok    " : "FEHLER", msg);
}

constexpr double kFs = 1920000, kF0 = 731700;

// Switching supply: fundamental with a slowly wandering frequency (Ornstein-Uhlenbeck, +-60 Hz).
struct Supply {
  std::mt19937 rng{11};
  std::normal_distribution<double> nd{0, 1};
  double dev = 0;
  int cnt = 0;
  double f0() {
    if (++cnt >= 64) {  // update every 64 samples: tau 0.2 s, rms 60 Hz
      cnt = 0;
      const double a = 64 / (0.2 * kFs);
      dev += -a * dev + 60 * std::sqrt(2 * a) * nd(rng);
    }
    return kF0 + dev;
  }
};

struct Tone { double hz, amp; double ph = 0; };

// Signal generator: everything relative to the stick centre.
struct Band {
  double center;
  Supply sup;
  std::vector<int> harm; std::vector<double> harmAmp, harmPh;   // spur comb lines in view
  std::vector<Tone> carriers;                                   // steady unmodulated carriers
  struct Fm { double hz, amp, dev, toneHz; double ph = 0, mph = 0; bool noiseMod = false; } ;
  std::vector<Fm> fms;
  struct Am { double hz, amp, depth; double ph = 0, m = 0; double onSec = 0; double t = 0; };
  std::vector<Am> ams;
  double sigma = 6;
  std::mt19937 rng{5};
  std::normal_distribution<double> nd{0, 1};
  double supPh = 0;
  long n = 0;
  void addComb(double ampStrong) {
    for (int k = (int)std::ceil((center - 0.9e6) / kF0); k * kF0 < center + 0.9e6; k++) {
      harm.push_back(k); harmAmp.push_back(ampStrong); harmPh.push_back(0);
    }
  }
  void fill(std::vector<cf>& out) {
    for (auto& z : out) {
      double re = 0, im = 0;
      double f0 = sup.f0();
      for (size_t i = 0; i < harm.size(); i++) {
        harmPh[i] += 2 * M_PI * (harm[i] * f0 - center) / kFs;
        if (harmPh[i] > M_PI) harmPh[i] -= 2 * M_PI * std::floor((harmPh[i] + M_PI) / (2 * M_PI));
        re += harmAmp[i] * std::cos(harmPh[i]); im += harmAmp[i] * std::sin(harmPh[i]);
      }
      for (auto& c : carriers) {
        c.ph = std::fmod(c.ph + 2 * M_PI * (c.hz - center) / kFs, 2 * M_PI);
        re += c.amp * std::cos(c.ph); im += c.amp * std::sin(c.ph);
      }
      for (auto& f : fms) {
        double m;
        if (f.noiseMod) { f.mph = 0.999 * f.mph + 0.03 * nd(rng); m = std::clamp(f.mph, -1.0, 1.0); }
        else { f.mph += 2 * M_PI * f.toneHz / kFs; m = std::sin(f.mph); }
        f.ph = std::fmod(f.ph + 2 * M_PI * (f.hz - center + f.dev * m) / kFs, 2 * M_PI);
        re += f.amp * std::cos(f.ph); im += f.amp * std::sin(f.ph);
      }
      for (auto& a : ams) {
        a.t += 1 / kFs;
        if (a.onSec > 0 && std::fmod(a.t, 2 * a.onSec) > a.onSec) continue;  // keyed on/off
        a.m = 0.9995 * a.m + 0.02 * nd(rng);  // voice-like modulation
        a.ph = std::fmod(a.ph + 2 * M_PI * (a.hz - center) / kFs, 2 * M_PI);
        double env = a.amp * (1 + a.depth * std::clamp(a.m, -1.0, 1.0));
        re += env * std::cos(a.ph); im += env * std::sin(a.ph);
      }
      z = cf((float)(re + sigma * nd(rng)), (float)(im + sigma * nd(rng)));
      n++;
    }
  }
};

static void toCu8(const std::vector<cf>& in, std::vector<uint8_t>& out) {
  out.resize(2 * in.size());
  for (size_t i = 0; i < in.size(); i++) {
    out[2 * i] = (uint8_t)std::clamp((int)lrintf(127.4f + in[i].real()), 0, 255);
    out[2 * i + 1] = (uint8_t)std::clamp((int)lrintf(127.4f + in[i].imag()), 0, 255);
  }
}

// Runs a band through Spectrum + SpurDetector for [sec] seconds.
static void runDetect(Band& b, Spectrum& sp, double sec) {
  sp.flush(0, (int64_t)b.center);
  std::vector<cf> z(16384 / 2);
  std::vector<uint8_t> u;
  for (long i = 0; i < (long)(sec * kFs / z.size()); i++) {
    b.fill(z);
    toCu8(z, u);
    sp.feed(u.data(), u.size());
  }
}

static bool listed(const std::vector<SpurLine>& l, double hz, double tol = 4000) {
  for (auto& s : l) if (std::fabs(s.hz - hz) <= tol) return true;
  return false;
}

// Waterfall frames straight into the detector (dB, fftshifted, as Spectrum gives them): fast enough
// for many trials. A carrier is the Hann main lobe; width > 0 a flat block (digital carrier); sbDb
// sidebands at +-sbHz (modulation, e.g. a VOR's 9960 Hz subcarrier); fadeDb a slow level change.
struct Sig { double hz, widthHz, db; double sbDb = -999, sbHz = 0, fadeDb = 0; };
static void frame(std::vector<float>& db, double center, double fs, const std::vector<Sig>& s, std::mt19937& rng, double t, int avg = 3) {
  const int n = (int)db.size();
  std::vector<double> p(n, std::pow(10.0, -70 / 10.0));
  // power of noise averaged over 3 FFTs: mean of three exponentials, from the generator's raw output
  // (the standard distributions differ between libraries: the same numbers on every compiler)
  auto u01 = [&] { return (rng() + 0.5) / 4294967296.0; };
  auto g = [&](std::mt19937&) {
    if (avg == 3) return -(std::log(u01()) + std::log(u01()) + std::log(u01())) / 3;  // as before: the same numbers
    double a = 0;
    for (int k = 0; k < avg; k++) a -= std::log(u01());
    return a / avg;
  };
  const double bin = fs / n;
  auto carrier = [&](double hz, double P) {
    double k = (hz - center) / bin + n / 2;
    for (int i = (int)std::floor(k) - 3; i <= (int)std::floor(k) + 4; i++) {
      if (i < 0 || i >= n) continue;
      double d = std::fabs(i - k), w = d < 2 ? 0.5 + 0.5 * std::cos(M_PI * d / 2) : 0;
      p[i] += P * w * w;
    }
  };
  for (auto& x : s) {
    double P = std::pow(10.0, (x.db + x.fadeDb * std::sin(2 * M_PI * t / 7.0)) / 10.0);
    if (x.widthHz <= 0) carrier(x.hz, P);
    else {
      double k = (x.hz - center) / bin + n / 2, h = x.widthHz / 2 / bin;
      for (int i = (int)std::floor(k - h - 2); i <= (int)std::ceil(k + h + 2); i++) {
        if (i < 0 || i >= n) continue;
        double d = std::fabs(i - k) - h, w = d <= 0 ? 1 : std::exp(-d * d * 1.5);
        p[i] += P * w;
      }
    }
    if (x.sbDb > -999) for (double sg : {-1.0, 1.0}) carrier(x.hz + sg * x.sbHz, std::pow(10.0, (x.db + x.sbDb) / 10.0));
  }
  for (int i = 0; i < n; i++) db[i] = (float)(10 * std::log10(p[i] * g(rng)));
}
// [sec] seconds of frames at [center]; returns the lines confirmed
static std::vector<SpurLine> runFrames(SpurDetector& det, const std::vector<Sig>& s, double center, double sec, std::mt19937& rng,
                                       double fs = 1.92e6, double* worstMs = nullptr) {
  std::vector<float> db(1024);
  for (int i = 0; i < (int)(sec * 25); i++) {
    frame(db, center, fs, s, rng, i / 25.0);
    auto t0 = std::chrono::steady_clock::now();
    det.feed(db.data(), 1024, (int64_t)center, (uint32_t)fs);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (worstMs) *worstMs = std::max(*worstMs, ms);
  }
  return det.lines();
}

static void testDetect() {
  printf("== Erkennung\n");
  std::mt19937 rng(17);
  // stations and their steady carriers: never classified, whatever pattern they form
  auto trials = [&](const char* name, double lo, double raster, int slots, double center, double width, int nSt, int n) {
    int hit = 0;
    for (int t = 0; t < n; t++) {
      SpurDetector det;
      std::vector<int> idx(slots);
      for (int i = 0; i < slots; i++) idx[i] = i;
      std::shuffle(idx.begin(), idx.end(), rng);
      std::vector<Sig> s;
      std::uniform_real_distribution<double> lv(-45, -25);
      for (int i = 0; i < nSt; i++) s.push_back({lo + idx[i] * raster, width, lv(rng)});
      hit += !runFrames(det, s, center, 12, rng).empty();
    }
    check(hit == 0, "%s, %d Dauerträger: in %d von %d Versuchen etwas als Störung erkannt", name, nSt, hit, n);
  };
  trials("50-kHz-Raster (VOR/ILS)", 112.0e6, 50e3, 32, 112.8e6, 0, 16, 4);
  trials("25-kHz-Raster, 18 kHz breit (TETRA-Gruppe)", 390.0125e6, 25e3, 64, 390.8e6, 18000, 20, 4);
  trials("Mittelwelle, 9-kHz-Raster", 531e3, 9e3, 120, 1066e3, 0, 45, 3);
  {
    // medium wave stations on exact multiples of 108 kHz (a "harmonic comb" of real carriers)
    SpurDetector det;
    std::vector<Sig> s;
    for (double f : {540e3, 648e3, 756e3, 864e3, 972e3, 1080e3, 1188e3, 1296e3, 1404e3, 1512e3}) s.push_back({f, 0, -35});
    check(runFrames(det, s, 948e3, 15, rng).empty(), "Mittelwellensender auf Vielfachen von 108 kHz: nicht als Störung");
  }
  {
    // on or near multiples of 28.8 MHz: a sonde (6 kHz wide) beside 403.2 MHz, a VOR carrier on
    // 115.2 MHz with its 9960 Hz subcarrier, a fading carrier on 432.0 MHz: none of them
    SpurDetector d1, d2, d3;
    check(runFrames(d1, {{403.210e6, 6000, -35}}, 403.5e6, 15, rng).empty(), "Sonde (6 kHz breit) auf 403,210 MHz: nicht als Störung");
    check(runFrames(d2, {{115.2e6, 0, -30, -8, 9960}}, 115.5e6, 15, rng).empty(), "VOR auf 115,200 MHz (Träger mit Seitenbändern): nicht als Störung");
    check(runFrames(d3, {{432.0e6, 0, -35, -999, 0, 3}}, 432.3e6, 15, rng).empty(), "schwundbehafteter Träger auf 432,000 MHz: nicht als Störung");
    SpurDetector d4;
    check(runFrames(d4, {{144.0e6 + 3000, 0, -35}}, 144.3e6, 15, rng).empty(), "Träger 3 kHz neben 5 x 28,8 MHz: nicht als Störung");
  }
  {
    // CW and DCF77-like carriers: steady, unmodulated, but on the air (not on a clock harmonic,
    // not moving with the tuning, also after retuning): never classified
    SpurDetector det;
    std::vector<Sig> s = {{77.5e3, 0, -30}, {7.030e6, 0, -40}};
    runFrames(det, s, 300e3, 12, rng);
    runFrames(det, s, 350e3, 12, rng);
    check(det.lines().empty(), "Dauerträger (DCF77, CW) auch nach Umstimmen: nicht als Störung");
  }
  {
    // views of bands full of carriers on a 25 kHz raster, one after the other: at the same place
    // relative to the centre there is now and then a carrier in the next view too, which must not
    // look like a line that moves with the tuning
    int hit = 0;
    std::mt19937 r3(29);  // own generator: the same numbers on every compiler
    for (int t = 0; t < 20; t++) {
      SpurDetector det;
      for (int v = 0; v < 8; v++) {
        const double c = 150e6 + v * 1.6e6;
        std::vector<Sig> s;
        for (int i = 0; i < 30; i++) s.push_back({c - 0.8e6 + (double)(r3() % 64) * 25000 + 6250, 0, -45 + (double)(r3() % 20)});
        runFrames(det, s, c, 8, r3);
      }
      hit += det.count();
    }
    check(hit == 0, "Bänder voller Rasterträger, nacheinander: %d Linien als Störung erkannt", hit);
  }
  // what must still be found: the stick's own clock harmonic, unmodulated
  {
    SpurDetector det;
    auto l = runFrames(det, {{144.0e6, 0, -40}, {144.62e6, 0, -40}}, 144.3e6, 15, rng);
    check(listed(l, 144.0e6, 2000) && !listed(l, 144.62e6), "Quarz-Oberwelle 5 x 28,8 MHz (unmoduliert) erkannt, Träger daneben nicht");
  }
  // a line that moves with the tuning (made inside the receiver), with a real carrier beside it
  {
    SpurDetector det;
    const double rel = 237e3;
    std::vector<double> centers = {200.0e6, 200.2e6, 200.4e6, 200.5e6};
    std::vector<SpurLine> l;
    for (double c : centers) l = runFrames(det, {{c + rel, 0, -40}, {200.3e6, 0, -40}}, c, 6, rng);
    check(listed(l, centers.back() + rel, 2000) && !listed(l, 200.3e6), "Linie, die mit der Abstimmung wandert, erkannt; fester Träger daneben nicht");
  }
  // the switching supply comb of the earlier versions (wobbling harmonics) on samples: not classified
  // automatically any more (it looks modulated); it can be marked by hand (testManual)
  {
    Spectrum sp;
    SpurDetector det;
    sp.setSampleRate((uint32_t)kFs);
    sp.setSpurDetector(&det);
    Band b;
    b.center = 103.3e6;
    b.addComb(4.0);
    b.ams.push_back({103.45e6, 8, 0.3});
    for (double f : {102.9e6, 103.0e6, 103.1e6}) b.carriers.push_back({f, 4});
    runDetect(b, sp, 12);
    check(det.lines().empty(), "wackelnder Kamm eines Netzteils, AM-Sender, Rasterträger: nichts automatisch");
  }
  // cost of a block with many steady lines learned over several views (not a pass/fail measure)
  {
    SpurDetector det;
    double worst = 0;
    std::uniform_real_distribution<double> lv(-45, -25);
    for (int v = 0; v < 8; v++) {
      double c = 170e6 + v * 1.6e6;
      std::vector<Sig> s;
      for (int i = 0; i < 30; i++) s.push_back({c - 0.8e6 + (double)(rng() % 64) * 25000 + 6250, 0, lv(rng)});
      runFrames(det, s, c, 8, rng, 1.92e6, v == 7 ? &worst : nullptr);
    }
    printf("   Rechenzeit: 30 Dauerträger je Ansicht, 8 Ansichten: langsamster Block %.2f ms\n", worst);
  }
  // listed is not hidden: a line is interpolated out of the waterfall/scanner spectrum only while
  // the canceller really removes it, and the display gets every active line with its state
  {
    SpurDetector det;
    std::vector<float> db(1024), shown;
    runFrames(det, {{144.0e6, 0, -40}}, 144.3e6, 15, rng);
    frame(db, 144.3e6, 1.92e6, {{144.0e6, 0, -40}}, rng, 0);
    const int k = (int)std::lround((144.0e6 - 144.3e6) / (1.92e6 / 1024) + 512);
    shown = db;
    det.hide(shown.data(), 1024, (int64_t)144.3e6, 1920000);
    auto a = det.active();
    const bool visible = shown[k] == db[k] && a.size() == 1 && !a[0].filtered && !a[0].manual;
    det.setFiltered({144.0e6});
    shown = db;
    det.hide(shown.data(), 1024, (int64_t)144.3e6, 1920000);
    a = det.active();
    float peakShown = -999, peakDb = -999;
    for (int i = k - 2; i <= k + 2; i++) { peakShown = std::max(peakShown, shown[i]); peakDb = std::max(peakDb, db[i]); }
    const bool hidden = peakShown < peakDb - 20 && a.size() == 1 && a[0].filtered;
    check(visible && hidden, "gelistete Linie bleibt sichtbar (%s); erst wenn sie entfernt wird, ausgeblendet und als entfernt gemeldet (%s)",
          visible ? "ja" : "nein", hidden ? "ja" : "nein");
  }
  // a line 2 kHz beside a removed one is neither reported as removed nor hidden (it is not the same line)
  {
    SpurDetector det;
    const std::vector<Sig> two = {{144.0e6, 0, -40}, {144.010e6, 0, -40}};
    det.addManual(144.0e6, 500);
    det.addManual(144.010e6, 500);
    runFrames(det, two, 144.3e6, 2, rng);
    det.setFiltered({144.0e6});
    auto a = det.active();
    int filt = 0;
    for (auto& x : a) filt += x.filtered;
    std::vector<float> db(1024), shown;
    frame(db, 144.3e6, 1.92e6, two, rng, 0);
    shown = db;
    det.hide(shown.data(), 1024, (int64_t)144.3e6, 1920000);
    check(a.size() == 2 && filt == 1, "Linie 10 kHz neben einer entfernten: nur die entfernte als entfernt gemeldet (%d von %zu)", filt, a.size());
    // the guard of the tuned station: a marked line there is neither reported nor hidden, not even
    // in the scanner's spectrum
    det.setFiltered({144.0e6, 144.010e6}, {{144.010e6 + 100, 300 + 1875}});
    a = det.active();
    filt = 0;
    for (auto& x : a) filt += x.filtered && std::fabs(x.hz - 144.010e6) < 500;
    shown = db;
    det.hide(shown.data(), 1024, (int64_t)144.3e6, 1920000, true);
    const int k = (int)std::lround((144.010e6 - 144.3e6) / (1.92e6 / 1024) + 512);
    check(filt == 0 && shown[k] == db[k], "markierte Linie auf dem Träger des eingestellten Senders: nicht als entfernt gemeldet, auch im Scanner-Spektrum sichtbar");
  }
  // switched off: no automatic line listed; a marked line stays (the switch is the automatic part)
  {
    SpurDetector det;
    runFrames(det, {{144.0e6, 0, -40}, {144.5e6, 0, -40}}, 144.3e6, 15, rng);
    det.mark(144.5e6, 6250);
    det.setEnabled(false);
    auto l = runFrames(det, {{144.0e6, 0, -40}, {144.5e6, 0, -40}}, 144.3e6, 15, rng);
    check(l.size() == 1 && l[0].manual && listed(l, 144.5e6, 2000) && det.count() == 1,
          "automatischer Teil ausgeschaltet: keine gefundene Linie, die markierte bleibt (%zu Linien)", l.size());
  }
}

// ---------------------------------------------------------------- protection of the wanted signal

static void wideCase(const char* name, double fs, bool pulses);
static double linePow(const std::vector<cf>& x, double hz, double fs);

// The wideband modes: a line inside the spectrum the decoder uses is never touched, one outside is.
static void testProtect() {
  printf("== Schutz der Nutzsignale\n");
  const double fs = 2048000;
  std::mt19937 rng(9);
  std::normal_distribution<double> nd(0, 8);
  auto make = [&](std::vector<cf>& x, double& p1, double& p2) {
    for (size_t i = 0; i < x.size(); i++) {
      p1 = std::fmod(p1 + 2 * M_PI * 300000 / fs, 2 * M_PI);
      p2 = std::fmod(p2 + 2 * M_PI * 900000 / fs, 2 * M_PI);
      x[i] = cf((float)(nd(rng) + 6 * std::cos(p1) + 6 * std::cos(p2)), (float)(nd(rng) + 6 * std::sin(p1) + 6 * std::sin(p2)));
    }
  };
  // DAB: ensemble +-768 kHz; a line at +300 kHz (inside) and +900 kHz (outside)
  {
    SpurCanceller sc;
    sc.setSpurs({{300000, 1500.f, (float)(20 * std::log10(6 / 128.0))}, {900000, 1500.f, (float)(20 * std::log10(6 / 128.0))}});
    sc.setOccupied({{-780e3, 780e3}});
    std::vector<cf> x(8192);
    std::vector<uint8_t> u, v;
    std::vector<cf> in, out;
    double p1 = 0, p2 = 0;
    for (int blk = 0; blk < 1500; blk++) {
      make(x, p1, p2);
      toCu8(x, u);
      v = u;
      sc.processCu8(v.data(), v.size(), (float)fs);
      if (blk >= 1000)
        for (size_t i = 0; i < x.size(); i++) { in.push_back(cf(u[2 * i] - 127.4f, u[2 * i + 1] - 127.4f)); out.push_back(cf(v[2 * i] - 127.4f, v[2 * i + 1] - 127.4f)); }
    }
    double keep = 10 * std::log10(linePow(out, 300000, fs) / linePow(in, 300000, fs));
    double gone = 10 * std::log10(linePow(in, 900000, fs) / linePow(out, 900000, fs));
    check(std::fabs(keep) < 0.5 && gone >= 15, "DAB: Linie im Ensemble unberührt (%+.2f dB), Linie daneben %.1f dB gedämpft", keep, gone);
  }
  // DAB: the same line inside the ensemble, marked by hand: the user's choice, removed there too
  {
    SpurCanceller sc;
    sc.setSpurs({{300000, 1500.f, (float)(20 * std::log10(6 / 128.0)), true}});
    sc.setOccupied({{-780e3, 780e3}});
    std::vector<cf> x(8192);
    std::vector<uint8_t> u, v;
    std::vector<cf> in, out;
    double p1 = 0, p2 = 0;
    for (int blk = 0; blk < 1500; blk++) {
      make(x, p1, p2);
      toCu8(x, u);
      v = u;
      sc.processCu8(v.data(), v.size(), (float)fs);
      if (blk >= 1000)
        for (size_t i = 0; i < x.size(); i++) { in.push_back(cf(u[2 * i] - 127.4f, u[2 * i + 1] - 127.4f)); out.push_back(cf(v[2 * i] - 127.4f, v[2 * i + 1] - 127.4f)); }
    }
    double gone = 10 * std::log10(linePow(in, 300000, fs) / linePow(out, 300000, fs));
    check(gone >= 15 && sc.active() == 1, "DAB: von Hand markierte Linie im Ensemble %.1f dB gedämpft", gone);
  }
  // ADS-B and 433 MHz: the whole band is the decoder's: nothing changes, bit for bit
  {
    SpurCanceller sc;
    sc.setSpurs({{300000, 1500.f, (float)(20 * std::log10(6 / 128.0))}, {900000, 1500.f, (float)(20 * std::log10(6 / 128.0))}});
    sc.setOccupied({{-1.2e6, 1.2e6}});
    std::vector<cf> x(8192);
    std::vector<uint8_t> u, v;
    double p1 = 0, p2 = 0;
    bool same = true;
    for (int blk = 0; blk < 300; blk++) {
      make(x, p1, p2);
      toCu8(x, u);
      v = u;
      sc.processCu8(v.data(), v.size(), (float)fs);
      same &= u == v;
    }
    check(same && sc.active() == 0 && sc.converted() == 0, "ADS-B/433 MHz (ganzes Band belegt), automatische Linien: Abtastwerte bitgleich, nicht einmal umgewandelt (%llu)",
          (unsigned long long)sc.converted());
  }
  // a line that gets 8 dB stronger (charger plugged in, cable moved): the notch steps aside at
  // first (it could be a station), then takes the steady new level and removes the line again
  {
    const double fs = 250000;
    SpurCanceller sc;
    sc.setSpurs({{30000, 1500.f, (float)(20 * std::log10(4 / 128.0))}});
    std::normal_distribution<double> n1(0, 2);
    std::vector<cf> x(4096);
    std::vector<uint8_t> u, v;
    double ph = 0, pin = 0, pout = 0, qin = 0, qout = 0;
    const int blocks = (int)(20 * fs / x.size());
    for (int blk = 0; blk < blocks; blk++) {
      const double t = blk * x.size() / fs, amp = t < 5 ? 4 : 10;
      for (auto& z : x) {
        ph = std::fmod(ph + 2 * M_PI * 30000 / fs, 2 * M_PI);
        z = cf((float)(n1(rng) + amp * std::cos(ph)), (float)(n1(rng) + amp * std::sin(ph)));
      }
      toCu8(x, u);
      v = u;
      sc.processCu8(v.data(), v.size(), (float)fs);
      std::vector<cf> a, b;
      for (size_t i = 0; i < x.size(); i++) { a.push_back(cf(u[2 * i] - 127.4f, u[2 * i + 1] - 127.4f)); b.push_back(cf(v[2 * i] - 127.4f, v[2 * i + 1] - 127.4f)); }
      if (t >= 3 && t < 5) { pin += linePow(a, 30000, fs); pout += linePow(b, 30000, fs); }
      if (t >= 15) { qin += linePow(a, 30000, fs); qout += linePow(b, 30000, fs); }
    }
    double before = 10 * std::log10(pin / pout), after = 10 * std::log10(qin / qout);
    check(before >= 15 && after >= 15, "Linie wird 8 dB stärker: vorher %.1f dB gedämpft, 10 s nach dem Sprung %.1f dB", before, after);
  }
  // the detector follows such a step too, so the list carries the new level
  {
    SpurDetector det;
    std::mt19937 r2(4);
    runFrames(det, {{144.0e6, 0, -40}}, 144.3e6, 15, r2);
    const float l1 = det.lines().empty() ? 0.f : det.lines()[0].levelDb;
    auto l = runFrames(det, {{144.0e6, 0, -34}}, 144.3e6, 8, r2);
    const float l2 = l.empty() ? 0.f : l[0].levelDb;
    check(l.size() == 1 && l2 > l1 + 4, "Detektor übernimmt den stetigen neuen Pegel: %.1f -> %.1f dB", l1, l2);
  }
  // empty list: untouched
  {
    SpurCanceller sc;
    std::vector<cf> x(1000, cf(0.3f, -0.2f)), y = x;
    sc.processWide(x.data(), x.size(), 2048000);
    check(x == y, "leere Liste: Signal unverändert");
  }
}

// Power in a 1 kHz band around [hz] (mix down, 1 ms boxcar), averaged over x.
static double linePow(const std::vector<cf>& x, double hz, double fs) {
  const int L = (int)(fs / 1000);
  double ph = 0, acc = 0; int nb = 0;
  for (size_t i = 0; i + L <= x.size(); i += L) {
    std::complex<double> s = 0;
    for (int k = 0; k < L; k++) { s += std::complex<double>(x[i + k]) * std::polar(1.0, -ph); ph += 2 * M_PI * hz / fs; }
    ph = std::fmod(ph, 2 * M_PI);
    acc += std::norm(s / (double)L); nb++;
  }
  return acc / std::max(nb, 1);
}

// Wideband modes: lines in the cu8 bytes, removed by processCu8, compared with the clean signal.
static void wideCase(const char* name, double fs, bool pulses) {
  printf("-- %s, %.3f MS/s\n", name, fs / 1e6);
  struct L { double hz, amp; double ph = 0, dev = 0; };
  std::vector<L> lines = {{301000, 6}, {-450200, 4}, {731700, 10}, {-12300, 5}};
  std::mt19937 rng(7);
  std::normal_distribution<double> nd(0, 1);
  std::uniform_real_distribution<double> ud(0, 1);
  const double sigma = pulses ? 3 : 8;  // ADS-B: quiet band with strong pulses; DAB: flat block
  const int sec = 6;
  const size_t chunk = 8192, total = (size_t)(fs * sec) / chunk * chunk;
  SpurCanceller sc;
  std::vector<SpurLine> list;
  for (auto& l : lines) list.push_back({l.hz, 1500.f, (float)(20 * std::log10(l.amp / 128.0))});
  sc.setSpurs(list);
  std::vector<cf> clean(chunk), dirty(chunk);
  std::vector<uint8_t> cuC, cuD;
  std::vector<cf> outC, outD, refC;  // last 2 s
  double tProc = 0;
  int pulseLeft = 0; double pulseAmp = 0;
  for (size_t done = 0; done < total; done += chunk) {
    for (size_t i = 0; i < chunk; i++) {
      double re = sigma * nd(rng), im = sigma * nd(rng);
      if (pulses) {
        if (pulseLeft == 0 && ud(rng) < 2e-4) { pulseLeft = (int)std::lround(0.5e-6 * fs) * 2; pulseAmp = 40 + 50 * ud(rng); }
        if (pulseLeft > 0) { double a = ud(rng) * 2 * M_PI; re += pulseAmp * std::cos(a); im += pulseAmp * std::sin(a); pulseLeft--; }
      }
      clean[i] = cf((float)re, (float)im);
      for (auto& l : lines) {  // each line wobbles by about +-150 Hz (switching supply)
        l.dev += -l.dev / (0.2 * fs) + 150 * std::sqrt(2.0 / (0.2 * fs)) * nd(rng);
        l.ph = std::fmod(l.ph + 2 * M_PI * (l.hz + l.dev) / fs, 2 * M_PI);
        re += l.amp * std::cos(l.ph); im += l.amp * std::sin(l.ph);
      }
      dirty[i] = cf((float)re, (float)im);
    }
    toCu8(clean, cuC); toCu8(dirty, cuD);
    auto t0 = std::chrono::steady_clock::now();
    sc.processCu8(cuD.data(), cuD.size(), (float)fs);
    tProc += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (done >= total - (size_t)(2 * fs)) {
      for (size_t i = 0; i < chunk; i++) {
        outC.push_back(cf(cuC[2 * i] - 127.4f, cuC[2 * i + 1] - 127.4f));
        outD.push_back(cf(cuD[2 * i] - 127.4f, cuD[2 * i + 1] - 127.4f));
      }
    }
  }
  check(sc.active() == 4, "alle 4 Linien in Arbeit (%d)", sc.active());
  const double noise1k = 2 * sigma * sigma * 1000 / fs;
  for (auto& l : lines) {
    double before = l.amp * l.amp, after = linePow(outD, l.hz, fs) - linePow(outC, l.hz, fs);
    double supp = 10 * std::log10(before / std::max(after, noise1k * 0.05));
    check(supp >= 15, "Linie %+.1f kHz um %.1f dB gedämpft (>= 15)", l.hz / 1e3, supp);
  }
  // the band between the lines: noise floor not raised (requantization, notch leakage)
  double fc = 0, fd = 0;
  for (double hz : {-800e3, -600e3, -300e3, -100e3, 50e3, 150e3, 450e3, 600e3, 850e3}) { fc += linePow(outC, hz, fs); fd += linePow(outD, hz, fs); }
  double rise = 10 * std::log10(fd / fc);
  check(rise < 0.5, "Rauschboden zwischen den Linien %+.2f dB (< 0.5)", rise);
  if (pulses) {
    double pc = 0, pd = 0;
    for (size_t i = 0; i < outC.size(); i++) if (std::abs(outC[i]) > 30) { pc += std::abs(outC[i]); pd += std::abs(outD[i]); }
    double r = pd / std::max(pc, 1.0);
    check(std::fabs(r - 1) < 0.02, "Pulshöhe erhalten (%.3f)", r);
  }
  double load = tProc / sec;
  printf("   Rechenzeit %.1f %% eines Kerns (4 Linien)\n", 100 * load);
  check(load < 0.25, "Rechenzeit tragbar");
}

static void testManual() {
  printf("== Markieren von Hand\n");
  Spectrum sp;
  SpurDetector det;
  sp.setSampleRate((uint32_t)kFs);
  sp.setSpurDetector(&det);
  Band b;
  b.center = 145.0e6;
  b.carriers.push_back({145.3e6 + 700, 5});            // a lone steady carrier: not found automatically
  b.fms.push_back({144.6e6, 25, 60000, 0, 0, 0, true});  // a broad station
  SpurMark m0 = det.mark(145.3e6, 5000);
  check(m0.code == SpurMark::NoData, "ohne Spektrum: keine Analyse (%d)", m0.code);
  runDetect(b, sp, 6);
  check(!listed(det.lines(), 145.3007e6), "einzelner Träger automatisch nicht gefiltert");
  SpurMark m = det.mark(145.3e6, 6250);
  check(m.code == SpurMark::Ok && std::fabs(m.hz - 145.3007e6) < 1500 && m.widthHz <= 6000,
        "Träger markiert: %.4f MHz, Breite %.1f kHz, %.0f dB über dem Rauschen", m.hz / 1e6, m.widthHz / 1e3, m.promDb);
  check(det.mark(145.3e6, 6250).code == SpurMark::Already, "zweimal markieren: schon in der Liste");
  check(det.mark(145.15e6, 6250).code == SpurMark::NoSignal, "Rauschen: kein Signal");
  check(det.mark(144.6e6, 6250).code == SpurMark::TooWide, "UKW-Sender: zu breit");
  check(det.mark(145.0e6, 6250).code == SpurMark::AtCentre, "Stick-Mitte (DC): abgelehnt");
  runDetect(b, sp, 1);
  auto l = det.lines();
  bool man = false;
  for (auto& x : l) if (std::fabs(x.hz - 145.3007e6) < 3000) man = x.manual;
  check(listed(l, 145.3007e6) && man, "markierte Linie in der Liste (von Hand)");
  det.reset();
  runDetect(b, sp, 1);
  check(listed(det.lines(), 145.3007e6) && det.manualLines().size() == 1, "„Neu lernen“ behält die markierte Linie");
  // elsewhere and back: kept while out of view
  Band b2; b2.center = 150e6;
  runDetect(b2, sp, 2);
  runDetect(b, sp, 1);
  check(listed(det.lines(), 145.3007e6), "nach Umschalten der Frequenz noch da");
  det.removeManual(det.manualLines()[0].hz);
  runDetect(b, sp, 1);
  check(!listed(det.lines(), 145.3007e6) && det.manualLines().empty(), "gelöscht: nicht mehr gefiltert");
  // restored from storage (no level yet): listed once seen
  det.addManual(145.3007e6, 2000);
  runDetect(b, sp, 1);
  check(listed(det.lines(), 145.3007e6), "aus dem Speicher wiederhergestellt");
  // damaged stored values (NaN, negative, infinite) are not taken over and do not disturb the list
  det.addManual(NAN, 2000);
  det.addManual(-1e6, 2000);
  det.addManual(INFINITY, 2000);
  det.addManual(145.9e6, NAN);
  det.removeManual(NAN);
  SpurMark mn = det.mark(NAN, 6250), mw = det.mark(145.3e6, NAN);
  runDetect(b, sp, 1);
  bool finite = true;
  for (auto& x : det.manualLines()) finite &= std::isfinite(x.hz) && x.hz > 0 && std::isfinite(x.widthHz);
  for (auto& x : det.lines()) finite &= std::isfinite(x.hz) && std::isfinite(x.widthHz);
  check(det.manualLines().size() == 2 && finite && mn.code == SpurMark::NoData && mw.code == SpurMark::NoData && listed(det.lines(), 145.3007e6),
        "ungültige Werte (NaN, negativ, unendlich) nicht übernommen, %zu markierte Linien", det.manualLines().size());

  // Beside a tuned AM station (as Engine::markSpur asks: the channel, a guard around the carrier).
  // Averaged spectrum as in the review of the button: carrier -20 dB, 1 kHz tone sidebands -35 dB,
  // a whistle -45 dB 1.5 kHz above the carrier. At the narrow input (234 Hz per bin) the whistle is
  // marked; never the carrier, never a sideband (mirrored across the carrier). The carrier alone:
  // nothing is marked, the answer says it is the station's.
  {
    std::mt19937 r2(7);
    const double fs = 240000, c = 145.0e6, st = 145.05e6, res = fs / 1024;
    const std::vector<std::pair<double, double>> guard = {{st, 300 + res}};
    const std::vector<Sig> sigs = {{st, 0, -20, -15, 1000}, {st + 1500, 0, -45}};
    SpurDetector d1;
    runFrames(d1, sigs, c, 2, r2, fs);
    SpurMark w = d1.mark(st - 5000, st + 5000, guard);
    check(w.code == SpurMark::Ok && std::fabs(w.hz - (st + 1500)) < res && d1.manualLines().size() == 1,
          "AM-Sender mit Pfeifton 1,5 kHz daneben (240 kS/s): der Pfeifton markiert (%+.0f Hz vom Träger), nicht der Träger", w.hz - st);
    SpurDetector d2;
    runFrames(d2, {{st, 0, -20, -15, 1000}}, c, 2, r2, fs);
    SpurMark o = d2.mark(st - 5000, st + 5000, guard);
    check(o.code == SpurMark::AtCarrier && d2.manualLines().empty() && std::fabs(o.hz - st) < res,
          "nur der Träger (mit Seitenbändern) im Kanal: nichts markiert, Antwort „Träger des Senders“ (%d)", o.code);
    // tuned onto the whistle instead of the station: the stronger line beside is the carrier, not marked
    SpurDetector d5;
    runFrames(d5, sigs, c, 2, r2, fs);
    SpurMark tw = d5.mark(st + 1500 - 5000, st + 1500 + 5000, {{st + 1500, 300 + res}});
    check(tw.code == SpurMark::AtCarrier && d5.manualLines().empty() && std::fabs(tw.hz - st) < res,
          "auf den Pfeifton statt den Sender eingestellt: der stärkere Träger daneben wird nicht markiert (%d)", tw.code);
    // the stick's full rate (1875 Hz per bin): the whistle lies in the carrier's own bin, the button
    // cannot tell it apart and marks nothing
    SpurDetector d3;
    const double resW = 1.92e6 / 1024;
    runFrames(d3, sigs, 144.8e6, 2, r2, 1.92e6);
    SpurMark ww = d3.mark(st - 5000, st + 5000, {{st, 300 + resW}});
    check(ww.code == SpurMark::AtCarrier && d3.manualLines().empty(),
          "dasselbe bei 1,92 MS/s (1875 Hz je Bin): Pfeifton nicht vom Träger zu trennen, nichts markiert (%d)", ww.code);
    // without a guard (wideband modes, the old behaviour) the carrier would have been taken
    SpurDetector d4;
    runFrames(d4, sigs, c, 2, r2, fs);
    SpurMark ng = d4.mark(st, 5000);
    check(ng.code == SpurMark::Ok && std::fabs(ng.hz - st) < res, "zum Vergleich ohne Schutzzone: der Träger wäre markiert worden (%+.0f Hz)", ng.hz - st);
  }

}

// The station's carrier wherever it lies in the channel (AM, NFM: Engine::markSpur gives the
// channel and a guard around the tuned frequency). Averaged spectra at the narrow input (240 kS/s,
// 234 Hz per bin) unless said otherwise. The button never marks the strongest line in the channel
// (the carrier) nor another modulated carrier; SpurDetector::carrier says where the notches must
// leave the station alone.
static void testCarrier() {
  printf("== Träger neben der eingestellten Frequenz\n");
  std::mt19937 r2(17);
  const double fs = 240000, c = 145.0e6, res = fs / 1024;
  using G = std::vector<std::pair<double, double>>;
  const float amGuard = 300 + (float)res;
  auto amMark = [&](const std::vector<Sig>& sigs, double tuned, double half, SpurMark& m, double rate = 240000) {
    SpurDetector d;
    runFrames(d, sigs, rate == 240000 ? c : 144.8e6, 2, r2, rate);
    const double g = 300 + rate / 1024;
    m = d.mark(tuned - half, tuned + half, G{{tuned, g}});
    return d.manualLines().size();
  };
  const double st = 145.05e6;
  const Sig am = {st, 0, -20, -15, 1000};  // carrier -20 dB, 1 kHz tone sidebands -35 dB
  {
    // tuned 2, 3 and 4 kHz beside a lone AM station (10 kHz channel): its carrier is the strongest
    // line in the channel, never marked
    bool all = true;
    for (double off : {2000.0, 3000.0, 4000.0, -2500.0}) {
      SpurMark m;
      const size_t stored = amMark({am}, st + off, 5000, m);
      const bool ok = m.code == SpurMark::AtCarrier && stored == 0 && std::fabs(m.hz - st) < res;
      all &= ok;
      printf("     %+5.0f Hz daneben: Code %d, Linie %+.0f Hz vom Träger, %zu gespeichert\n", off, m.code, m.hz - st, stored);
    }
    check(all, "AM-Sender allein, 2-4 kHz daneben eingestellt: nichts markiert, Antwort „Träger des Senders“ mit seiner Frequenz");
    // the full rate (1875 Hz per bin, guard 2175 Hz): 4 kHz beside
    SpurMark m;
    const size_t stored = amMark({am}, st + 4000, 5000, m, 1.92e6);
    check(m.code == SpurMark::AtCarrier && stored == 0, "dasselbe bei 1,92 MS/s, 4 kHz daneben: nichts markiert (%d)", m.code);
  }
  {
    // air band: the receiver on the channel frequency, the station's carrier 5 kHz off (offset
    // carrier); a weaker whistle 2 kHz above the channel frequency: the whistle is marked
    SpurMark m;
    const size_t stored = amMark({{st - 5000, 0, -20, -15, 1000}, {st + 2000, 0, -45}}, st, 6000, m);
    check(m.code == SpurMark::Ok && stored == 1 && std::fabs(m.hz - (st + 2000)) < res,
          "Versatzträger 5 kHz unter der Kanalfrequenz, schwächerer Pfeifton: der Pfeifton markiert (%+.0f Hz), nicht der Träger", m.hz - st);
    // two carriers of the station (+-2.5 kHz, 6 dB apart, both modulated): neither is marked
    SpurMark m2;
    const size_t s2 = amMark({{st - 2500, 0, -20, -15, 1000}, {st + 2500, 0, -26, -15, 1000}}, st, 6000, m2);
    check(m2.code == SpurMark::AtCarrier && s2 == 0, "zwei Versatzträger ±2,5 kHz, 6 dB Unterschied: keiner markiert (%d)", m2.code);
    // the same with a whistle outside them: the whistle is marked. (A whistle between the two has
    // modulation on both sides and is taken for a carrier: nothing marked, mark it in SSB.)
    SpurMark m3;
    const size_t s3 = amMark({{st - 2500, 0, -20, -15, 1000}, {st + 2500, 0, -26, -15, 1000}, {st - 4500, 0, -45}}, st, 6000, m3);
    check(m3.code == SpurMark::Ok && s3 == 1 && std::fabs(m3.hz - (st - 4500)) < res,
          "dazu ein Pfeifton bei -4,5 kHz: er wird markiert (%+.0f Hz)", m3.hz - st);
  }
  {
    // NFM, 12.5 kHz channel (guard 1250 Hz + a bin): an idle neighbour carrier at the channel edge,
    // the channel itself empty: nothing marked
    SpurDetector d;
    runFrames(d, {{st + 6000, 0, -30}}, c, 2, r2, fs);
    SpurMark m = d.mark(st - 6250, st + 6250, G{{st, 1250 + res}});
    check(m.code == SpurMark::AtCarrier && d.manualLines().empty() && std::fabs(m.hz - (st + 6000)) < res,
          "NFM: unmodulierter Träger am Kanalrand, Kanal leer: nichts markiert (%d)", m.code);
  }
  {
    // a strong whistle (-25 dB) 1.5 kHz beside a weak AM station with speech (carrier -40 dB) the
    // receiver is tuned to:
    // in AM the whistle is the strongest line, the button marks nothing; in USB (no carrier, the
    // passband above the tuned frequency) it is marked; back in AM the station's carrier at the
    // tuned frequency is the carrier for the notches, so the whistle is removed there
    const std::vector<Sig> sigs = {{st, 0, -40}, {st, 6000, -62}, {st + 1500, 0, -25}};  // speech: a broad block
    SpurDetector d;
    runFrames(d, sigs, c, 2, r2, fs);
    SpurMark inAm = d.mark(st - 4000, st + 4000, G{{st, amGuard}});
    SpurMark inUsb = d.mark(st + 100, st + 2800, {});
    const auto ca = d.carrier(st - 4000, st + 4000, G{{st, amGuard}});
    check(inAm.code == SpurMark::AtCarrier && inUsb.code == SpurMark::Ok && std::fabs(inUsb.hz - (st + 1500)) < res &&
          ca.known && std::fabs(ca.hz - st) < res,
          "starker Pfeifton neben schwachem AM-Sender: in AM nichts markiert (%d), in USB markiert (%d, %+.0f Hz); Träger für die Kerben %+.0f Hz (der Sender)",
          inAm.code, inUsb.code, inUsb.hz - st, ca.hz - st);
    // the whistle alone (no station): the whistle is the carrier for the notches, also tuned beside it
    SpurDetector d2;
    runFrames(d2, {{st + 1500, 0, -25}}, c, 2, r2, fs);
    const auto c2 = d2.carrier(st - 4000, st + 4000, G{{st, amGuard}});
    check(c2.known && std::fabs(c2.hz - (st + 1500)) < res, "dieselbe Linie allein im AM-Kanal: sie gilt als Träger (%+.0f Hz)", c2.hz - st);
  }
  {
    // the notches' carrier tuned 2 kHz beside a station with speech (its sidebands a broad block
    // 25 dB below the carrier): the carrier, not a bump in the sidebands at the tuned frequency;
    // tuned 1 kHz beside a station with a 1 kHz tone: the carrier, not the sideband at the tuned
    // frequency; no spectrum yet: unknown
    SpurDetector d;
    runFrames(d, {{st, 0, -20}, {st, 6000, -45}}, c, 2, r2, fs);
    const auto a = d.carrier(st - 2000, st + 6000, G{{st + 2000, amGuard}});
    SpurDetector d2;
    runFrames(d2, {am}, c, 2, r2, fs);
    const auto b = d2.carrier(st - 3000, st + 5000, G{{st + 1000, amGuard}});
    // tuned onto that station with speech, nothing else: no bump in its sidebands is marked
    SpurMark sp = d.mark(st - 4000, st + 4000, G{{st, amGuard}});
    check(sp.code == SpurMark::AtCarrier && d.manualLines().empty() && std::fabs(sp.hz - st) < res,
          "auf einen AM-Sender mit Sprache eingestellt: nichts markiert, keine Spitze in den Seitenbändern (%d, %+.0f Hz)", sp.code, sp.hz - st);
    SpurDetector d3;
    const auto u = d3.carrier(st - 3000, st + 5000, G{{st + 1000, amGuard}});
    check(a.known && std::fabs(a.hz - st) < res && b.known && std::fabs(b.hz - st) < res && !u.known,
          "Träger für die Kerben: neben Sprache %+.0f Hz, neben einem 1-kHz-Ton %+.0f Hz vom Träger; ohne Spektrum unbekannt", a.hz - st, b.hz - st);
  }
}

// Marked lines after a restart and after drifting (frames straight into the detector).
static void testManualKeep() {
  printf("== Markierte Linien: Neustart, Drift\n");
  std::mt19937 rng(23);
  // a weak line (about 7 dB above the noise: markable, but below the 10 dB of the automatic peaks)
  const std::vector<Sig> weak = {{145.3e6, 0, -64}};
  double hz = 0;
  {
    SpurDetector det;
    runFrames(det, weak, 145.0e6, 2, rng);
    SpurMark m = det.mark(145.3e6, 6250);
    hz = m.hz;
    check(m.code == SpurMark::Ok && m.promDb < 10, "schwache Linie markiert (%.1f dB über dem Rauschen)", m.promDb);
  }
  {
    SpurDetector det;  // the app restarted: the stored line comes back without a level
    det.addManual(hz, 2000);
    auto l = runFrames(det, weak, 145.0e6, 5, rng);
    check(listed(l, 145.3e6, 2000), "nach dem Neustart wiederhergestellt und gelistet (%zu Linien)", l.size());
  }
  {
    // marked, then the supply drifts 5 kHz: removing it by the frequency the app stored still works
    SpurDetector det;
    runFrames(det, {{145.3e6, 0, -40}}, 145.0e6, 2, rng);
    SpurMark m = det.mark(145.3e6, 6250);
    for (int k = 1; k <= 10; k++) runFrames(det, {{145.3e6 + 500.0 * k, 0, -40}}, 145.0e6, 1, rng);
    det.removeManual(m.hz);
    auto l = runFrames(det, {{145.305e6, 0, -40}}, 145.0e6, 1, rng);
    check(m.code == SpurMark::Ok && l.empty() && det.manualLines().empty(), "um 5 kHz gewandert, dann gelöscht: nicht mehr gelistet (%zu Linien)", l.size());
  }
}

// Power in a 50 Hz band around [hz] (mix down, 20 ms boxcar), averaged over x.
static double narrowPow(const std::vector<cf>& x, double hz, double fs) {
  const int L = (int)(fs / 50);
  double ph = 0, acc = 0; int nb = 0;
  for (size_t i = 0; i + L <= x.size(); i += L) {
    std::complex<double> s = 0;
    for (int k = 0; k < L; k++) { s += std::complex<double>(x[i + k]) * std::polar(1.0, -ph); ph += 2 * M_PI * hz / fs; }
    ph = std::fmod(ph, 2 * M_PI);
    acc += std::norm(s / (double)L); nb++;
  }
  return acc / std::max(nb, 1);
}

// Marked lines in the analog channel: ChannelSpurs on the channel samples, as AnalogRx runs it.
static void testChannel() {
  printf("== Markierte Linien im Analogkanal\n");
  const double tuned = 300000;  // the station relative to the stick centre
  const double cAmp = 0.2, wAmp = 0.05;
  auto marked = [&](double off, double amp) { return SpurLine{tuned + off, 300.f, (float)(20 * std::log10(amp)), true}; };
  // an AM channel 8 kHz wide (AnalogRx::channelBand: carrier guard 300 Hz + a bin at the narrow input)
  const ChannelBand am{-4000.f, 4000.f, 300.f + 234.f}, noGuard{-4000.f, 4000.f, 0.f};
  // An AM station (carrier at 0 Hz, 1 kHz tone, 50 %) and a whistle (offset, amplitude may change),
  // plus noise, at rate fs. tuned + shift: where the channel is now.
  struct Gen {
    double fs, t = 0, wph = 0;
    Gauss nd{31};
    bool speech = false;  // voice-like modulation (lowpass noise) instead of the 1 kHz tone
    double m = 0;
    void fill(std::vector<cf>& x, double whistleHz, double whistleAmp, double cAmp) {
      for (auto& z : x) {
        if (speech) m = std::clamp(0.998 * m + 0.03 * nd(), -1.0, 1.0);
        const double env = cAmp * (1 + 0.5 * (speech ? m : std::cos(2 * M_PI * 1000 * t)));
        wph = std::fmod(wph + 2 * M_PI * whistleHz / fs, 2 * M_PI);
        z = cf((float)(env + whistleAmp * std::cos(wph) + 0.003 * nd()), (float)(whistleAmp * std::sin(wph) + 0.003 * nd()));
        t += 1 / fs;
      }
    }
  };
  {
    // a) the whistle 1500 Hz beside the carrier of an AM station (48 kHz, narrow input): removed,
    //    the station (carrier and its 1 kHz sidebands) kept
    const double fs = 48000;
    ChannelSpurs cs;
    cs.setLines({marked(1500, wAmp)});
    Gen g{fs};
    std::vector<cf> x(4096), in, out;
    for (int b = 0; b < (int)(8 * fs / x.size()); b++) {
      g.fill(x, 1500, wAmp, cAmp);
      std::vector<cf> y = x;
      cs.process(y.data(), y.size(), (float)fs, tuned, am);
      if (g.t >= 5) { in.insert(in.end(), x.begin(), x.end()); out.insert(out.end(), y.begin(), y.end()); }
    }
    const double gone = 10 * std::log10(narrowPow(in, 1500, fs) / narrowPow(out, 1500, fs));
    const double car = 10 * std::log10(narrowPow(out, 0, fs) / narrowPow(in, 0, fs));
    const double sb = 10 * std::log10(narrowPow(out, 1000, fs) / narrowPow(in, 1000, fs));
    const bool listedRemoved = cs.working() == 1 && cs.removed().size() == 1 && cs.removed()[0] == tuned + 1500;
    check(gone >= 20 && std::fabs(car) < 0.2 && std::fabs(sb) < 0.2 && listedRemoved,
          "Pfeifton 1,5 kHz im AM-Kanal (48 kHz): %.1f dB gedämpft, Träger %+.2f dB, Seitenband %+.2f dB, als entfernt gemeldet: %s",
          gone, car, sb, listedRemoved ? "ja" : "nein");
    // b) the wide input (192 kHz, another demodulator or input): the loop starts afresh, takes
    //    nothing in its first moments (no state of the old stream) and removes the line again
    const double fs2 = 192000;
    Gen g2{fs2};
    bool firstUntouched = true;
    std::vector<cf> in2, out2;
    for (int b = 0; b < (int)(6 * fs2 / x.size()); b++) {
      g2.fill(x, 1500, wAmp, cAmp);
      std::vector<cf> y = x;
      cs.process(y.data(), y.size(), (float)fs2, tuned, am);
      if (b == 0) firstUntouched = y == x;
      if (g2.t >= 4) { in2.insert(in2.end(), x.begin(), x.end()); out2.insert(out2.end(), y.begin(), y.end()); }
    }
    const double gone2 = 10 * std::log10(narrowPow(in2, 1500, fs2) / narrowPow(out2, 1500, fs2));
    check(firstUntouched && gone2 >= 20, "Wechsel auf 192 kHz: erster Block unberührt (%s), danach %.1f dB gedämpft", firstUntouched ? "ja" : "nein", gone2);
    // c) another station 25 kHz away: the line lies outside the channel, its filter removes it
    std::vector<cf> y = x;
    cs.process(y.data(), y.size(), (float)fs2, tuned + 25000, am);
    check(y == x && cs.working() == 0 && cs.removed().size() == 1, "Kanal 25 kHz daneben: Linie außerhalb, Kanalfilter entfernt sie, Abtastwerte unberührt");
  }
  {
    // d) the line drifts 2 kHz in 10 s; the detector moves the listed frequency, the notch follows
    const double fs = 48000;
    ChannelSpurs cs;
    Gen g{fs};
    std::vector<cf> x(4800), in, out;
    double ph = 0;
    for (int b = 0; b < (int)(12 * fs / x.size()); b++) {
      const double t = g.t, off = 1500 + 200 * std::min(t, 10.0);
      if (b % 5 == 0) cs.setLines({marked(off, wAmp)});  // a new list every 0.5 s
      g.fill(x, 0, 0, cAmp);
      for (auto& z : x) { ph = std::fmod(ph + 2 * M_PI * off / fs, 2 * M_PI); z += cf((float)(wAmp * std::cos(ph)), (float)(wAmp * std::sin(ph))); }
      std::vector<cf> y = x;
      cs.process(y.data(), y.size(), (float)fs, tuned, am);
      if (t >= 10.5) { in.insert(in.end(), x.begin(), x.end()); out.insert(out.end(), y.begin(), y.end()); }
    }
    const double gone = 10 * std::log10(narrowPow(in, 3500, fs) / narrowPow(out, 3500, fs));
    check(gone >= 15, "Linie wandert 2 kHz in 10 s: am Ende %.1f dB gedämpft", gone);
  }
  {
    // e) the line gets 8 dB stronger (list unchanged), f) later a station keys up on the line for 2 s
    const double fs = 48000;
    ChannelSpurs cs;
    cs.setLines({marked(1500, wAmp)});
    Gen g{fs};
    std::vector<cf> x(4800);
    double pin = 0, pout = 0, sin_ = 0, sout = 0, qin = 0, qout = 0, kph = 0;
    for (int b = 0; b < (int)(24 * fs / x.size()); b++) {
      const double t = g.t;
      g.fill(x, 1500, t < 5 ? wAmp : 2.5 * wAmp, cAmp);
      const bool keyed = t >= 18 && t < 20;
      if (keyed)
        for (auto& z : x) { kph = std::fmod(kph + 2 * M_PI * 1520 / fs, 2 * M_PI); z += cf((float)(0.5 * std::cos(kph)), (float)(0.5 * std::sin(kph))); }
      std::vector<cf> y = x;
      cs.process(y.data(), y.size(), (float)fs, tuned, am);
      std::vector<cf> a(x), o(y);
      if (t >= 15 && t < 17.5) { pin += narrowPow(a, 1500, fs); pout += narrowPow(o, 1500, fs); }
      if (t >= 18.5 && t < 20) { sin_ += narrowPow(a, 1520, fs); sout += narrowPow(o, 1520, fs); }
      if (t >= 22.5) { qin += narrowPow(a, 1500, fs); qout += narrowPow(o, 1500, fs); }
    }
    const double grown = 10 * std::log10(pin / pout), station = 10 * std::log10(sout / sin_), after = 10 * std::log10(qin / qout);
    check(grown >= 15 && std::fabs(station) < 0.5 && after >= 15,
          "Linie 8 dB stärker: 10 s später %.1f dB gedämpft; Sender auf der Linie unberührt (%+.2f dB), danach wieder %.1f dB", grown, station, after);
  }
  {
    // g) eight marked lines in the channel: at most four notches, the strongest; cost of four
    const double fs = 192000;
    ChannelSpurs cs;
    std::vector<SpurLine> l;
    for (int i = 0; i < 8; i++) l.push_back(marked(-3500 + 1000 * i + 100, wAmp * (1 + 0.1 * i)));
    cs.setLines(l);
    Gen g{fs};
    std::vector<cf> x(16384);
    double sec = 0, ph[8] = {0};
    for (int b = 0; b < (int)(10 * fs / x.size()); b++) {
      g.fill(x, 0, 0, cAmp);
      for (int i = 0; i < 8; i++)
        for (auto& z : x) {
          ph[i] = std::fmod(ph[i] + 2 * M_PI * (l[i].hz - tuned) / fs, 2 * M_PI);
          const double a = wAmp * (1 + 0.1 * i);
          z += cf((float)(a * std::cos(ph[i])), (float)(a * std::sin(ph[i])));
        }
      auto t0 = std::chrono::steady_clock::now();
      cs.process(x.data(), x.size(), (float)fs, tuned, noGuard);  // the lines' places, not the carrier, matter here
      sec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
    printf("   Rechenzeit: 4 Kerben bei 192 kHz: %.2f %% eines Kerns (nur zur Information)\n", 100 * sec / 10);
    bool strongest = cs.removed().size() == (size_t)ChannelSpurs::kMax;
    for (double r : cs.removed()) strongest &= r >= l[4].hz - 1;  // the four strongest are the last four
    check(cs.working() == ChannelSpurs::kMax && strongest, "acht markierte Linien im Kanal: %d Kerben auf den stärksten (%zu)", cs.working(), cs.removed().size());
  }
  {
    // h) a sample that is not a number: the loop starts afresh instead of carrying it on;
    // i) an automatic line is never given to the channel: nothing changes
    const double fs = 48000;
    ChannelSpurs cs;
    cs.setLines({marked(1500, wAmp)});
    Gen g{fs};
    std::vector<cf> x(4800), in, out;
    for (int b = 0; b < (int)(10 * fs / x.size()); b++) {
      g.fill(x, 1500, wAmp, cAmp);
      if (b == 30) x[100] = cf(NAN, 0);
      std::vector<cf> y = x;
      cs.process(y.data(), y.size(), (float)fs, tuned, am);
      if (g.t >= 8) { in.insert(in.end(), x.begin(), x.end()); out.insert(out.end(), y.begin(), y.end()); }
    }
    bool finite = true;
    for (auto& z : out) finite &= std::isfinite(z.real()) && std::isfinite(z.imag());
    const double gone = 10 * std::log10(narrowPow(in, 1500, fs) / narrowPow(out, 1500, fs));
    ChannelSpurs ca;
    ca.setLines({{tuned + 1500, 300.f, (float)(20 * std::log10(wAmp)), false}});
    std::vector<cf> y = x;
    ca.process(y.data(), y.size(), (float)fs, tuned, am);
    check(finite && gone >= 20 && y == x && ca.removed().empty(),
          "ungültiger Abtastwert: danach endlich und wieder %.1f dB gedämpft; automatische Linie im Kanal: unberührt", gone);
  }
  {
    // j) a line marked earlier, tuned elsewhere, lies on the carrier of the AM station tuned now: in
    //    the guard, so not notched (carrier and sidebands as they were) and not reported as removed
    const double fs = 48000;
    ChannelSpurs cs;
    cs.setLines({marked(80, cAmp)});  // measured 80 Hz beside the carrier, a bin's error
    Gen g{fs};
    std::vector<cf> x(4096), in, out;
    for (int b = 0; b < (int)(6 * fs / x.size()); b++) {
      g.fill(x, 0, 0, cAmp);
      std::vector<cf> y = x;
      cs.process(y.data(), y.size(), (float)fs, tuned, am);
      if (g.t >= 3) { in.insert(in.end(), x.begin(), x.end()); out.insert(out.end(), y.begin(), y.end()); }
    }
    const double car = 10 * std::log10(narrowPow(out, 0, fs) / narrowPow(in, 0, fs));
    check(in == out && cs.working() == 0 && cs.removed().empty(),
          "markierte Linie auf dem Träger des eingestellten AM-Senders: unberührt (Träger %+.2f dB), nicht als entfernt gemeldet", car);
    // the same line in an SSB channel (no carrier, no guard) is removed: there it is a whistle
    ChannelSpurs cu;
    cu.setLines({marked(1000, wAmp)});
    std::vector<cf> y = x;
    for (int b = 0; b < 40; b++) { y = x; cu.process(y.data(), y.size(), (float)fs, tuned, ChannelBand{100.f, 2800.f, 0.f}); }
    check(cu.removed().size() == 1, "dieselbe Prüfung in USB (kein Träger, keine Schutzzone): Linie bei +1 kHz wird entfernt");
  }
  {
    // k) USB, 2700 Hz: passband 100..2800 Hz above the tuned frequency. Whistles at +1000 and +2000 Hz
    //    both removed; one at -1000 Hz lies outside (the channel filter takes it), untouched by a notch
    //    and reported as removed by the filter. LSB: the mirror.
    const double fs = 48000;
    for (int lsb = 0; lsb < 2; lsb++) {
      const double sg = lsb ? -1 : 1;
      const ChannelBand band = lsb ? ChannelBand{-2800.f, -100.f, 0.f} : ChannelBand{100.f, 2800.f, 0.f};
      const double f1 = sg * 1000, f2 = sg * 2000, fo = -sg * 1000;
      ChannelSpurs cs;
      cs.setLines({marked(f1, wAmp), marked(f2, wAmp), marked(fo, wAmp)});
      Gauss nd{41};
      double ph[3] = {0, 0, 0}, t = 0;
      const double fr[3] = {f1, f2, fo};
      std::vector<cf> x(4096), in, out;
      for (int b = 0; b < (int)(8 * fs / x.size()); b++) {
        for (auto& z : x) {
          z = cf((float)(0.01 * nd()), (float)(0.01 * nd()));
          for (int i = 0; i < 3; i++) { ph[i] = std::fmod(ph[i] + 2 * M_PI * fr[i] / fs, 2 * M_PI); z += cf((float)(wAmp * std::cos(ph[i])), (float)(wAmp * std::sin(ph[i]))); }
          t += 1 / fs;
        }
        std::vector<cf> y = x;
        cs.process(y.data(), y.size(), (float)fs, tuned, band);
        if (t >= 5) { in.insert(in.end(), x.begin(), x.end()); out.insert(out.end(), y.begin(), y.end()); }
      }
      const double g1 = 10 * std::log10(narrowPow(in, f1, fs) / narrowPow(out, f1, fs));
      const double g2 = 10 * std::log10(narrowPow(in, f2, fs) / narrowPow(out, f2, fs));
      const double go = 10 * std::log10(narrowPow(in, fo, fs) / narrowPow(out, fo, fs));
      bool outside = false;
      for (double r : cs.removed()) outside |= std::fabs(r - (tuned + fo)) < 1;
      check(g1 >= 20 && g2 >= 20 && std::fabs(go) < 1 && cs.working() == 2 && cs.removed().size() == 3 && outside,
            "%s 2700 Hz: Pfeifton %+.0f Hz %.1f dB, %+.0f Hz %.1f dB gedämpft; %+.0f Hz außerhalb (Kanalfilter, %.2f dB durch eine Kerbe), %d Kerben",
            lsb ? "LSB" : "USB", f1, g1, f2, g2, fo, go, cs.working());
    }
  }
  {
    // l) tuned 2 kHz above an AM station: its carrier is the carrier found in the channel
    //    (SpurDetector::carrier, band.carrier = -2000 Hz). A line marked earlier (or in SSB) on it is
    //    not notched and not reported; without the carrier in the band it would have been notched.
    //    m) the carrier not looked at yet: nothing in the passband is notched.
    const double fs = 48000;
    auto run = [&](const ChannelBand& band, double& carDb, bool& untouched, int& work, size_t& rem) {
      ChannelSpurs cs;
      cs.setLines({marked(-2000, cAmp)});
      Gen g{fs};
      std::vector<cf> x(4096), in, out;
      double ph = 0;
      untouched = true;
      for (int b = 0; b < (int)(6 * fs / x.size()); b++) {
        g.fill(x, 0, 0, cAmp);
        for (auto& z : x) { ph = std::fmod(ph - 2 * M_PI * 2000 / fs, 2 * M_PI); z *= cf((float)std::cos(ph), (float)std::sin(ph)); }
        std::vector<cf> y = x;
        cs.process(y.data(), y.size(), (float)fs, tuned, band);
        untouched &= y == x;
        if (g.t >= 3) { in.insert(in.end(), x.begin(), x.end()); out.insert(out.end(), y.begin(), y.end()); }
      }
      carDb = 10 * std::log10(narrowPow(out, -2000, fs) / narrowPow(in, -2000, fs));
      work = cs.working();
      rem = cs.removed().size();
    };
    ChannelBand withCar = am;
    withCar.carrier = -2000;
    ChannelBand unknown = am;
    unknown.carrierKnown = false;
    double c1, c2, c3;
    bool u1, u2, u3;
    int w1, w2, w3;
    size_t r1, r2, r3;
    run(withCar, c1, u1, w1, r1);
    run(unknown, c2, u2, w2, r2);
    run(am, c3, u3, w3, r3);
    check(u1 && w1 == 0 && r1 == 0 && u2 && w2 == 0 && r2 == 0 && !u3 && c3 < -10,
          "2 kHz neben einem AM-Sender eingestellt, Linie auf seinem Träger markiert: unberührt, nicht gemeldet; Träger noch nicht bestimmt: unberührt; "
          "zum Vergleich nur mit der Schutzzone um die eingestellte Frequenz: Träger %+.1f dB", c3);
  }
  {
    // n) a strong whistle 1.5 kHz beside a weak AM station (marked in SSB): the station's carrier at
    //    the tuned frequency is the carrier (band.carrier = 0), the whistle is removed and the station
    //    kept; the whistle alone in the channel is the carrier there: left alone, not reported
    const double fs = 48000, weak = 0.01, strong = 0.05;
    for (int alone = 0; alone < 2; alone++) {
      ChannelSpurs cs;
      cs.setLines({marked(1500, strong)});
      ChannelBand band = am;
      band.carrier = alone ? 1500 : 0;
      Gen g{fs};
      std::vector<cf> x(4096), in, out;
      for (int b = 0; b < (int)(8 * fs / x.size()); b++) {
        g.fill(x, 1500, strong, alone ? 0 : weak);
        std::vector<cf> y = x;
        cs.process(y.data(), y.size(), (float)fs, tuned, band);
        if (g.t >= 5) { in.insert(in.end(), x.begin(), x.end()); out.insert(out.end(), y.begin(), y.end()); }
      }
      const double gone = 10 * std::log10(narrowPow(in, 1500, fs) / narrowPow(out, 1500, fs));
      if (!alone) {
        const double car = 10 * std::log10(narrowPow(out, 0, fs) / narrowPow(in, 0, fs));
        check(gone >= 20 && std::fabs(car) < 0.2 && cs.working() == 1,
              "starker Pfeifton (-14 dB) neben schwachem AM-Sender, Träger in der Mitte: Pfeifton %.1f dB gedämpft, Sender %+.2f dB, gemeldet", gone, car);
      } else {
        check(in == out && cs.working() == 0 && cs.removed().empty(), "derselbe Pfeifton allein im AM-Kanal: er gilt als Träger, unberührt, nicht gemeldet");
      }
    }
  }
  {
    // o) whistles beside the carrier of an AM station (tone or voice-like modulation, 50 %), 300 Hz
    //    to 5 kHz away, 6 to 40 dB below the carrier, 8 s each. The loop does not hold every one of
    //    them (a weak line close to a strong carrier); what must never happen is a line reported as
    //    removed that is still there: in every block of the last 3 s in which the notch is reported
    //    working, the whistle is at least 6 dB down; the carrier always stays (0.2 dB).
    struct Rate { double fs; float width, guard; std::vector<double> offs; };
    const Rate rates[] = {{48000, 300.f, 300.f + 234.f, {300, 500, 700, 1300, 1700, 2300, 3100, 4100, 5000}},
                          {192000, 1875.f, 300.f + 1875.f, {3200, 3900, 5000}}};
    const double levels[] = {-6, -12, -20, -30, -40};
    int runs = 0, falseReports = 0, working = 0, harmed = 0;
    for (const Rate& rt : rates)
      for (int speech = 0; speech < 2; speech++)
        for (double off : rt.offs) {
          char row[200];
          int pos = snprintf(row, sizeof row, "     %3.0f kHz %s %4.0f Hz:", rt.fs / 1000, speech ? "Sprache" : "Ton    ", off);
          for (double lev : levels) {
            const double amp = cAmp * std::pow(10.0, lev / 20);
            ChannelSpurs cs;
            cs.setLines({SpurLine{tuned + off, rt.width, (float)(20 * std::log10(amp)), true}});
            const ChannelBand band{-6000.f, 6000.f, rt.guard};
            Gen g{rt.fs};
            g.speech = speech;
            std::vector<cf> x(4096), in, out;
            int rep = 0, bad = 0;
            double worst = 99;
            for (int b = 0; b < (int)(8 * rt.fs / x.size()); b++) {
              g.fill(x, off, amp, cAmp);
              std::vector<cf> y = x;
              cs.process(y.data(), y.size(), (float)rt.fs, tuned, band);
              if (g.t < 5) continue;
              in.insert(in.end(), x.begin(), x.end());
              out.insert(out.end(), y.begin(), y.end());
              if (cs.working() > 0 || !cs.removed().empty()) {
                const double cut = 10 * std::log10(narrowPow(x, off, rt.fs) / narrowPow(y, off, rt.fs));
                rep++;
                worst = std::min(worst, cut);
                if (cut < 6) bad++;
              }
            }
            const double cut = 10 * std::log10(narrowPow(in, off, rt.fs) / narrowPow(out, off, rt.fs));
            const double car = 10 * std::log10(narrowPow(out, 0, rt.fs) / narrowPow(in, 0, rt.fs));
            runs++;
            falseReports += bad > 0;
            working += rep > 0;
            harmed += std::fabs(car) > 0.2;
            pos += snprintf(row + pos, sizeof row - pos, " %+3.0f:%4.1f%s", lev, cut, rep ? (bad ? "!" : "*") : " ");
          }
          printf("%s\n", row);
        }
    printf("     (Pegel:Dämpfung in dB, * = als entfernt gemeldet, ! = gemeldet, aber nicht entfernt)\n");
    check(falseReports == 0 && harmed == 0,
          "Pfeiftöne neben einem AM-Träger, %d Fälle: %d gemeldet und entfernt, %d gemeldet und nicht entfernt, Träger %d-mal verändert",
          runs, working, falseReports, harmed);
  }
}

// The stick's own clock harmonic on the corrected scale (ppm set): n x 28.8 MHz x (1 + ppm 1e-6).
static void testPpm() {
  printf("== Quarz-Oberwelle im Frequenzrahmen des Sticks\n");
  std::mt19937 rng(41);
  for (double fs : {1.92e6, 240e3})
    for (double f : {432e6, 864e6}) {
      const double bin = fs / 1024;
      std::string res;
      bool ok = true;
      for (int ppm : {0, 5, 20, 50}) {
        const double shown = f * (1 + ppm * 1e-6);
        const double center = f + (fs > 1e6 ? 300e3 : 50e3);
        SpurDetector det;
        det.setPpm(ppm);
        const bool found = listed(runFrames(det, {{shown, 0, -40}}, center, 15, rng, fs), shown, 1.5 * bin);
        // a station exactly on n x 28.8 MHz of the corrected scale is no harmonic of the stick
        bool station = false;
        if (std::fabs(shown - f) > 1.5 * bin) {
          SpurDetector d2;
          d2.setPpm(ppm);
          station = !runFrames(d2, {{f, 0, -40}}, center, 15, rng, fs).empty();
        }
        ok &= found && !station;
        char t[64];
        snprintf(t, sizeof t, "%s%d ppm %s%s", res.empty() ? "" : ", ", ppm, found ? "erkannt" : "VERFEHLT", station ? " (Sender als Störung!)" : "");
        res += t;
      }
      check(ok, "%.0f MHz bei %.2f MS/s (Bin %.0f Hz): %s", f / 1e6, fs / 1e6, bin, res.c_str());
    }
}

// A line that moves with the tuning, a little wider than a carrier (a slightly wobbling line, about
// 2.3 bins), retuned once by less than its width: that retune cannot tell a fixed line from a moving
// one and must not count against it, and a coincidence at its old place does not disqualify it for good.
static void testMoving() {
  printf("== Linie, die mit der Abstimmung wandert\n");
  std::mt19937 rng(43);
  SpurDetector det;
  const double rel = 237e3;
  const double centers[] = {200.0e6, 200.2e6, 200.2039e6, 200.4e6, 200.6e6, 200.8e6, 201.0e6};
  std::vector<SpurLine> l;
  for (double c : centers) l = runFrames(det, {{c + rel, 1500, -40}}, c, 5, rng);
  check(listed(l, 201.0e6 + rel, 3000) && l.size() == 1, "etwas breitere Linie, einmal um 3,9 kHz umgestimmt: trotzdem erkannt (%zu Linien)", l.size());
}

// The scanner's spectrum (peek) leaves every listed line out; the waterfall (get) keeps a line that
// is only listed (analog modes: an automatic line is not removed, the UI marks it).
static void testScan() {
  printf("== Spektrum des Scanners\n");
  Spectrum sp;
  SpurDetector det;
  sp.setSampleRate((uint32_t)kFs);
  sp.setSpurDetector(&det);
  Band b;
  b.center = 144.3e6;
  b.carriers.push_back({144.0e6, 6});  // the stick's clock harmonic 5 x 28.8 MHz
  runDetect(b, sp, 16);
  float g[Spectrum::N], p[Spectrum::N];
  sp.get(g);
  sp.peek(p);
  const int k = (int)std::lround((144.0e6 - 144.3e6) / (kFs / Spectrum::N) + Spectrum::N / 2);
  std::vector<float> v(g, g + Spectrum::N);
  std::sort(v.begin(), v.end());
  const float floor = v[v.size() / 4];
  float pg = -999, pp = -999;
  for (int i = k - 2; i <= k + 2; i++) { pg = std::max(pg, g[i]); pp = std::max(pp, p[i]); }
  const auto a = det.active();
  const bool rep = a.size() == 1 && !a[0].filtered && !a[0].manual;
  check(listed(det.lines(), 144.0e6, 2000) && rep && pg > floor + 15 && pp < floor + 4,
        "automatische Linie gemeldet (nicht entfernt: %s); Wasserfall zeigt sie (%.1f dB über Grund), Scanner-Spektrum nicht (%.1f dB)",
        rep ? "ja" : "nein", pg - floor, pp - floor);
}

static void testWide() {
  printf("== Breitband (DAB, ADS-B)\n");
  wideCase("DAB", 2048000, false);
  wideCase("ADS-B", 2400000, true);
}

static void testFactory() {
  printf("== Werksabgleich\n");
  const double fs = 1.92e6;
  std::mt19937 rng(7);
  std::vector<float> db(FactoryCal::kN);
  auto sweep = [&](FactoryCal& cal, bool antenna) {
    cal.start((uint32_t)fs);
    int i = 0;
    for (double c = 100e6; c <= 110e6; c += FactoryCal::step((uint32_t)fs), i++) {
      std::vector<Sig> s = {
          {101.2345e6, 0, -50},        // fixed line: the same absolute frequency from every centre
          {c + 312500, 0, -55},        // made inside the receiver: moves with the tuning
          {104.0e6, 0, -66},           // 4 dB above the floor: noise, not a line
      };
      if (i == 3) s.push_back({c - 400000, 0, -48});  // a mixing product of this one tuning
      if (antenna) for (double f = 100.1e6; f < 110e6; f += 0.4e6) s.push_back({f, 150000, -45});  // FM stations
      frame(db, c, fs, s, rng, 0, FactoryCal::kAvg);
      cal.addWindow((int64_t)c, db);
    }
  };
  FactoryCal cal;
  sweep(cal, false);
  FactoryCal::Result r = cal.finish();
  int fixed = 0, tuning = 0, other = 0;
  for (auto& l : r.lines) {
    if (l.kind == 0 && std::fabs(l.hz - 101.2345e6) < 300) fixed++;
    else if (l.kind == 1 && std::fabs(l.hz - 312500) < 300) tuning++;
    else { other++; printf("     sonst: Art %d bei %.0f Hz, %.1f dB, %d/%d\n", l.kind, l.hz, l.promDb, l.seen, l.looked); }
  }
  check(fixed == 1 && tuning == 1 && other == 0 && r.unstable == 1 && !r.antennaSuspect,
        "Sweep 100-110 MHz (%d Fenster): feste Linie %d, mitlaufende %d, sonst %d, einmalige %d, Antenne vermutet %d",
        r.windows, fixed, tuning, other, r.unstable, (int)r.antennaSuspect);
  FactoryCal ant;
  sweep(ant, true);
  FactoryCal::Result ra = ant.finish();
  check(ra.antennaSuspect && ra.wideWindows * 2 > ra.windows, "mit Antenne (UKW-Sender): als Antenne erkannt (%d von %d Fenstern breit)", ra.wideWindows, ra.windows);

  // the lines in the detector: notched like marked ones, at their own level only
  const double f = 145.3007e6;
  auto factoryListed = [&](const std::vector<SpurLine>& l) {
    for (auto& x : l) if (std::fabs(x.hz - f) < 3000 && x.factory && x.manual) return true;
    return false;
  };
  {
    SpurDetector det;
    det.setEnabled(false);  // the automatic search plays no part
    SpurLine cl; cl.hz = f; cl.widthHz = 1000; cl.levelDb = -50; cl.manual = cl.factory = true;
    det.setFactory({cl});
    auto l = runFrames(det, {{f, 0, -50}}, 145.0e6, 2, rng);
    check(factoryListed(l) && det.factoryCount() == 1 && det.manualLines().empty(), "Linie aus dem Werksabgleich auf ihrem Pegel: gefiltert, nicht unter den eigenen");
    det.removeManual(f);
    l = runFrames(det, {{f, 0, -50}}, 145.0e6, 1, rng);
    check(factoryListed(l), "Löschen einer eigenen Markierung lässt sie stehen");
    det.setFactory({});
    l = runFrames(det, {{f, 0, -50}}, 145.0e6, 1, rng);
    check(!listed(l, f) && det.factoryCount() == 0, "Werksabgleich gelöscht: nicht mehr gefiltert");
  }
  {
    // a station on the line's frequency, 20 dB stronger than the stick made the line with the input
    // terminated: never taken for the line, nothing notches it; gone again, the line is filtered
    SpurDetector det;
    det.setEnabled(false);
    SpurLine cl; cl.hz = f; cl.widthHz = 1000; cl.levelDb = -50; cl.manual = cl.factory = true;
    det.setFactory({cl});
    auto l = runFrames(det, {{f, 0, -30}}, 145.0e6, 3, rng);
    check(!listed(l, f), "Sender 20 dB über der Linie aus dem Werksabgleich: nicht gefiltert");
    l = runFrames(det, {{f, 0, -50}}, 145.0e6, 2, rng);
    check(factoryListed(l), "Sender weg, Linie wieder auf ihrem Pegel: gefiltert");
  }
}

int main(int argc, char** argv) {
  std::string what = argc > 1 ? argv[1] : "all";
  if (what == "all" || what == "detect") testDetect();
  if (what == "all" || what == "protect") testProtect();
  if (what == "all" || what == "wide") testWide();
  if (what == "all" || what == "manual") { testManual(); testCarrier(); testManualKeep(); }
  if (what == "all" || what == "channel") testChannel();
  if (what == "all" || what == "ppm") testPpm();
  if (what == "all" || what == "detect") testMoving();
  if (what == "all" || what == "scan") testScan();
  if (what == "all" || what == "factory") testFactory();
  printf("Störlinienfilter: %d/%d Prüfungen bestanden\nRESULT %s\n", checks - fails, checks, fails ? "FEHLER" : "OK");
  return fails ? 1 : 0;
}
