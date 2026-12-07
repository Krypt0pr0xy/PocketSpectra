// Spur filter (spur_filter.h): detection in the waterfall spectrum and suppression in AnalogRx.
// Interference model: harmonics n * f0(t) of a switching supply at f0 = 731.7 kHz whose frequency
// wanders slowly by about +-60 Hz (at n = 140 the line wobbles by +-8 kHz, as seen on a phone
// with an RTL-SDR Blog V3), plus noise, as RTL-SDR cu8 at 1.92 MS/s.
//   detect   only lines no station has are classified: unmodulated on an exact harmonic of the
//            stick's 28.8 MHz, or moving with the tuning. Carriers on 50/25/9 kHz rasters, TETRA-like
//            groups, MW stations on multiples of 108 kHz, a sonde and a VOR near 28.8 MHz multiples,
//            a fading carrier, CW/DCF77 carriers and a wobbling supply comb are NOT
//   cancel   audio SINAD of NFM, AM and UKW stations with a spur in the channel, filter off vs on
//   wide     DAB (2.048 MS/s, flat OFDM block) and ADS-B (2.4 MS/s, 1 us pulses) on raw cu8 bytes:
//            wobbling lines removed by SpurCanceller::processCu8, the wanted signal left as it was
//   manual   marking by hand: a lone carrier (which the automatic search rightly leaves alone) is
//            found, listed and kept; noise, a broad UKW station, the DC spike are refused; a line
//            in the channel centre is removed when marked, never when only learned
//   protect  no spur present but listed: audio unchanged; station on the line's frequency: untouched
//            (bit-exact); a strong signal appearing on a line passes (the notch steps aside)
// Usage: spur_test [detect|cancel|protect|wide|manual]
#include "analog_rx.h"
#include "spectrum.h"
#include "spur_filter.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <random>
#include <chrono>

static int fails = 0, checks = 0;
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
static void frame(std::vector<float>& db, double center, double fs, const std::vector<Sig>& s, std::mt19937& rng, double t) {
  const int n = (int)db.size();
  std::vector<double> p(n, std::pow(10.0, -70 / 10.0));
  std::gamma_distribution<double> g(3.0, 1.0 / 3.0);  // 3 averaged FFTs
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
      double c = 150e6 + v * 1.6e6;
      std::vector<Sig> s;
      for (int i = 0; i < 30; i++) s.push_back({c - 0.8e6 + (double)(rng() % 64) * 25000 + 6250, 0, lv(rng)});
      runFrames(det, s, c, 8, rng, 1.92e6, v == 7 ? &worst : nullptr);
    }
    printf("   Rechenzeit: 30 Dauerträger je Ansicht, 8 Ansichten: langsamster Block %.2f ms\n", worst);
  }
  // switched off: nothing listed
  {
    SpurDetector det;
    runFrames(det, {{144.0e6, 0, -40}}, 144.3e6, 15, rng);
    det.setEnabled(false);
    check(det.lines().empty() && det.count() == 0, "ausgeschaltet: keine Linien");
  }
}

// ---------------------------------------------------------------- audio

// SINAD of a known audio tone: tone power vs. everything else (DC removed), after 1 s settling.
static double sinad(const std::vector<float>& a, double toneHz, double fs = 48000) {
  size_t s = (size_t)fs, n = a.size() > s ? a.size() - s : 0;
  if (n < 4800) return -99;
  double mean = 0;
  for (size_t i = s; i < a.size(); i++) mean += a[i];
  mean /= n;
  double c = 0, q = 0;
  for (size_t i = s; i < a.size(); i++) {
    double x = a[i] - mean, w = 2 * M_PI * toneHz * (i - s) / fs;
    c += x * std::cos(w); q += x * std::sin(w);
  }
  c *= 2.0 / n; q *= 2.0 / n;
  double tone = 0, rest = 0;  // residual after taking out the fitted tone
  for (size_t i = s; i < a.size(); i++) {
    double w = 2 * M_PI * toneHz * (i - s) / fs, t = c * std::cos(w) + q * std::sin(w), x = a[i] - mean;
    tone += t * t; rest += (x - t) * (x - t);
  }
  return 10 * std::log10(tone / std::max(rest, 1e-20));
}

struct Rx {
  Demod d; int bw;
};

// Station at 'off' (Hz from the stick centre) plus spur line n = 141 placed 'spurAt' Hz from the station.
// mode 1: reference mode (comb known), 0: notch mode only
static int mode = 1;
// listAmp: level of the listed line (default: spurAmp; > 0 with spurAmp 0: listed but gone)
static std::vector<float> listen(Demod d, int bw, double spurAt, double spurAmp, bool filter, bool listSpur, double stationAmp,
                                 std::vector<float>* raw = nullptr, double sec = 4, double listAmp = -1) {
  AudioOut ao;
  AnalogRx rx(ao);
  rx.setDemod(d, bw);
  rx.setStereo(false);
  const double center = 141 * kF0 - spurAt - 300000;  // station 300 kHz above the centre
  const double off = 300000;
  rx.setOffset(off);
  Band b;
  b.center = center;
  // line 141 lies in the channel, line 140 (731.7 kHz lower) is the reference outside it
  if (spurAmp > 0) for (int h : {140, 141}) { b.harm.push_back(h); b.harmAmp.push_back(spurAmp); b.harmPh.push_back(0); }
  if (d == Demod::AM) b.ams.push_back({center + off, stationAmp, 0.0});
  else b.fms.push_back({center + off, stationAmp, d == Demod::WFM ? 50000.0 : 2500.0, 1000});
  if (d == Demod::AM) {  // AM with a 400 Hz tone: use an FM entry with zero deviation as the carrier and modulate here
    b.ams.clear();
  }
  if (listAmp < 0) listAmp = spurAmp;
  const float lvl = 10 * std::log10(listAmp * listAmp / (128.0 * 128.0) + 1e-12);
  if (filter && listSpur)
    rx.setSpurs({{140 * kF0 - center, 12000.f, lvl}, {141 * kF0 - center, 12000.f, lvl}}, mode == 1 ? kF0 : 0.0, (int64_t)center);
  std::vector<cf> z(16384 / 2);
  std::vector<uint8_t> u;
  double mph = 0;
  for (long i = 0; i < (long)(sec * kFs / z.size()); i++) {
    b.fill(z);
    if (d == Demod::AM) {  // 50 % AM with 400 Hz
      for (size_t k = 0; k < z.size(); k++) {
        mph += 2 * M_PI * 400 / kFs;
        double ph = 2 * M_PI * off * (double)((i * (long)z.size() + (long)k) % (long)kFs) / kFs;
        double env = stationAmp * (1 + 0.5 * std::sin(mph));
        z[k] += cf((float)(env * std::cos(ph)), (float)(env * std::sin(ph)));
      }
    }
    toCu8(z, u);
    if (raw) {}
    rx.onSamples(u.data(), u.size());
  }
  return ao.L;
}

static void testCancel() {
  printf("== Unterdrückung (Ton-SINAD ohne / mit Filter)\n");
  struct C { const char* name; Demod d; int bw; double spurAt, spurAmp, stAmp, tone, minGain; };
  const C cs[] = {
    {"NFM 12,5 kHz, Linie 3 kHz neben dem Träger", Demod::NFM, 12500, 3000, 6, 10, 1000, 6},
    {"AM 8 kHz, Linie 2,2 kHz neben dem Träger (Pfeifton)", Demod::AM, 8000, 2200, 5, 10, 400, 10},
    {"UKW, Linie 25 kHz neben dem Träger", Demod::WFM, 0, 25000, 12, 20, 1000, 3},
  };
  for (auto& c : cs) {
    double clean = sinad(listen(c.d, c.bw, c.spurAt, 0, false, false, c.stAmp), c.tone);
    double off = sinad(listen(c.d, c.bw, c.spurAt, c.spurAmp, false, false, c.stAmp), c.tone);
    double on = sinad(listen(c.d, c.bw, c.spurAt, c.spurAmp, true, true, c.stAmp), c.tone);
    check(on - off >= c.minGain, "%s: ohne Störung %.1f dB, gestört %.1f dB, mit Filter %.1f dB (+%.1f, mind. +%.0f)",
          c.name, clean, off, on, on - off, c.minGain);
  }
}

static void testProtect() {
  printf("== Schutz der Nutzsignale\n");
  // listed but no spur present: the notch only takes a sliver of the audio band
  {
    double a = sinad(listen(Demod::AM, 8000, 2200, 0, false, false, 10), 400);
    double b = sinad(listen(Demod::AM, 8000, 2200, 0, true, true, 10, nullptr, 4, 5), 400);
    check(std::fabs(a - b) <= 1.0, "AM ohne Störung, Linie gelistet: %.1f dB -> %.1f dB (max. 1 dB Unterschied)", a, b);
    double c = sinad(listen(Demod::NFM, 12500, 3000, 0, false, false, 10), 1000);
    double d = sinad(listen(Demod::NFM, 12500, 3000, 0, true, true, 10, nullptr, 4, 6), 1000);
    check(std::fabs(c - d) <= 1.0, "NFM ohne Störung, Linie gelistet: %.1f dB -> %.1f dB (max. 1 dB Unterschied)", c, d);
  }
  // station sitting on the line's frequency (channel centre): never touched, output bit-exact
  {
    auto a = listen(Demod::NFM, 12500, 0, 0, false, false, 10, nullptr, 2);
    auto b = listen(Demod::NFM, 12500, 0, 0, true, true, 10, nullptr, 2, 6);
    check(a == b, "Sender genau auf der Linie: Ton unverändert (bitgleich)");
  }
  // canceller alone: jittery spur removed; a strong signal appearing on the line passes
  {
    const float fs = 192000;
    SpurCanceller sc;
    sc.setSpurs({{20000, 12000.f, -20.f}});
    Supply sup;
    std::mt19937 rng(9);
    std::normal_distribution<float> nd(0, 0.02f);
    double ph = 0, sph = 0;
    double pin = 0, pout = 0, bin = 0, bout = 0, sin_ = 0, sout = 0;
    std::vector<cf> x(1920);
    for (int blk = 0; blk < 500; blk++) {  // 5 s: 0-2 s spur only, 2-3 s strong signal on the line, 3-5 s spur only
      double t = blk * 0.01;
      for (auto& v : x) {
        double f = 20000 + 141 * (sup.f0() - kF0);  // wobbling line seen at the channel rate
        ph += 2 * M_PI * f / fs;
        cf s = std::polar(0.1f, (float)ph);
        cf sig{0, 0};
        if (t >= 2 && t < 3) { sph += 2 * M_PI * 20300 / fs; sig = std::polar(1.0f, (float)sph); }
        v = s + sig + cf(nd(rng), nd(rng));
      }
      std::vector<cf> in = x;
      sc.process(x.data(), x.size(), fs, 0, 100000);
      double pi = 0, po = 0;
      for (size_t i = 0; i < x.size(); i++) { pi += std::norm(in[i]); po += std::norm(x[i]); }
      if (t >= 1.5 && t < 2) { pin += pi; pout += po; }
      if (t >= 2.2 && t < 3) { bin += pi; bout += po; }
      if (t >= 4 && t < 5) { sin_ += pi; sout += po; }
    }
    // noise alone is 2 * 0.02^2 per sample, the spur 0.01: measure how much of the spur is gone
    const double noise = 2 * 0.02 * 0.02 * 1920 * 50;
    double before = 10 * std::log10(pin / noise), after = 10 * std::log10(std::max(pout - noise, 1e-9) / noise + 1e-9);
    check(before - after >= 10, "wackelnde Linie: %.1f dB über Rauschen -> Rest %.1f dB (mind. 10 dB weniger)", before, after);
    check(std::fabs(10 * std::log10(bout / bin)) <= 1.0, "starkes Signal auf der Linie geht durch (%.2f dB)", 10 * std::log10(bout / bin));
    check(10 * std::log10(sin_ / sout) >= 10, "danach wird die Linie wieder entfernt (%.1f dB)", 10 * std::log10(sin_ / sout));
  }
  // empty list: untouched
  {
    SpurCanceller sc;
    std::vector<cf> x(1000, cf(0.3f, -0.2f)), y = x;
    sc.process(x.data(), x.size(), 192000, 0, 12500);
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

  // canceller: a line right in the channel centre (tuned onto it)
  for (bool manual : {false, true}) {
    SpurCanceller sc;
    const double fs = 48000;
    sc.setSpurs({SpurLine{150.0, 800.f, (float)(20 * std::log10(0.05)), manual}});
    std::mt19937 rng(3); std::normal_distribution<double> nd(0, 0.01);
    std::vector<cf> x(4800), ref(4800);
    double ph = 0, pin = 0, pout = 0;
    for (int blk = 0; blk < 40; blk++) {
      for (size_t i = 0; i < x.size(); i++) {
        ph += 2 * M_PI * 150.0 / fs;
        ref[i] = cf((float)nd(rng), (float)nd(rng));
        x[i] = ref[i] + std::polar(0.05f, (float)ph);
      }
      sc.process(x.data(), x.size(), (float)fs, 0.0, 12500.f);
      if (blk >= 30) for (size_t i = 0; i < x.size(); i++) { pin += 0.05 * 0.05; pout += std::norm(x[i] - ref[i]); }
    }
    double supp = 10 * std::log10(pin / std::max(pout, 1e-12));
    if (manual) check(supp > 15, "markierte Linie in der Kanalmitte entfernt (%.1f dB)", supp);
    else check(supp < 1, "gelernte Linie in der Kanalmitte bleibt (Träger des Senders) (%.1f dB)", supp);
  }
}

static void testWide() {
  printf("== Breitband (DAB, ADS-B)\n");
  wideCase("DAB", 2048000, false);
  wideCase("ADS-B", 2400000, true);
}

int main(int argc, char** argv) {
  std::string what = argc > 1 ? argv[1] : "all";
  if (what == "all" || what == "detect") testDetect();
  if (what == "all" || what == "cancel") testCancel();
  if (what == "all" || what == "protect") testProtect();
  if (what == "all" || what == "wide") testWide();
  if (what == "all" || what == "manual") testManual();
  printf("Störlinienfilter: %d/%d Prüfungen bestanden\nRESULT %s\n", checks - fails, checks, fails ? "FEHLER" : "OK");
  return fails ? 1 : 0;
}
