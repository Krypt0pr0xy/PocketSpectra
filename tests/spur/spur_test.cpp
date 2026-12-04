// Spur filter (spur_filter.h): detection in the waterfall spectrum and suppression in AnalogRx.
// Interference model: harmonics n * f0(t) of a switching supply at f0 = 731.7 kHz whose frequency
// wanders slowly by about +-60 Hz (at n = 140 the line wobbles by +-8 kHz, as seen on a phone
// with an RTL-SDR Blog V3), plus noise, as RTL-SDR cu8 at 1.92 MS/s.
//   detect   the comb lines are found and confirmed; UKW stations, an AM station with a steady
//            carrier, an intermittent NFM station, idle carriers on a 100 kHz raster and a lone
//            steady carrier are NOT; the stick's 28.8 MHz harmonic is; the list survives retuning
//   cancel   audio SINAD of NFM, AM and UKW stations with a spur in the channel, filter off vs on
//   protect  no spur present but listed: audio unchanged; station on the line's frequency: untouched
//            (bit-exact); a strong signal appearing on a line passes (the notch steps aside)
// Usage: spur_test [detect|cancel|protect]
#include "analog_rx.h"
#include "spectrum.h"
#include "spur_filter.h"
#include <cstdio>
#include <cstring>
#include <random>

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

static void testDetect() {
  printf("== Erkennung\n");
  Spectrum sp;
  SpurDetector det;
  sp.setSampleRate((uint32_t)kFs);
  sp.setSpurDetector(&det);

  // view 1: 103.3 MHz (like the screenshot): comb, two UKW stations, steady AM, intermittent NFM, raster carriers
  Band b;
  b.center = 103.3e6;
  b.addComb(4.0);
  b.fms.push_back({102.8e6, 25, 60000, 0, 0, 0, true});
  b.fms.push_back({103.65e6, 25, 60000, 0, 0, 0, true});
  b.ams.push_back({103.45e6, 8, 0.3});            // AM, carrier always on (like ATIS)
  b.ams.push_back({102.56e6, 8, 0.5, 0, 0, 2.0});  // keyed 2 s on / 2 s off
  for (double f : {102.9e6, 103.0e6, 103.1e6}) b.carriers.push_back({f, 4});  // idle carriers, 100 kHz raster
  runDetect(b, sp, 12);
  auto l = det.lines();
  check(!listed(l, 102.8e6, 60000) && !listed(l, 103.65e6, 60000), "UKW-Sender nicht als Störung");
  check(!listed(l, 103.45e6), "AM-Sender mit Dauerträger nicht als Störung");
  check(!listed(l, 102.56e6), "zeitweiser Sender nicht als Störung");
  check(!listed(l, 102.9e6) && !listed(l, 103.0e6) && !listed(l, 103.1e6), "Träger im 100-kHz-Raster nicht als Störung");

  // view 2: 106.0 MHz, only the comb: found again by the learned comb
  Band b2;
  b2.center = 106.0e6;
  b2.addComb(4.0);
  b2.carriers.push_back({105.75e6, 4});  // a lone steady carrier off the comb
  runDetect(b2, sp, 8);
  l = det.lines();
  for (int k : b2.harm) {
    double hz = k * kF0;
    if (std::fabs(hz - b2.center) > 0.85e6) continue;
    check(listed(l, hz, 9000), "106,0 MHz (3 Linien im Bild): %.3f MHz erkannt", hz / 1e6);
  }
  check(!listed(l, 105.75e6), "einzelner Dauerträger ohne Kamm nicht als Störung");
  check(std::fabs(det.combHz() - kF0) < 200, "Kammabstand %.2f kHz (731,70 erwartet)", det.combHz() / 1e3);
  check(listed(l, 103.170e6, 9000), "Linien der ersten Ansicht (nur 2 im Bild) über den gelernten Kamm bestätigt");

  // back to view 1: comb lines filtered, the real stations and carriers still not
  runDetect(b, sp, 4);
  l = det.lines();
  for (int k : b.harm) {
    double hz = k * kF0;
    if (std::fabs(hz - b.center) > 0.85e6) continue;
    check(listed(l, hz, 9000), "zurück auf 103,3 MHz: %.3f MHz gefiltert", hz / 1e6);
  }
  check(!listed(l, 103.45e6) && !listed(l, 102.9e6) && !listed(l, 103.0e6) && !listed(l, 103.1e6) && !listed(l, 102.56e6),
        "Sender und Rasterträger weiterhin nicht gefiltert");

  // view 3: 144.3 MHz: the stick's 5 x 28.8 MHz
  Band b3;
  b3.center = 144.3e6;
  b3.carriers.push_back({144.0e6 + 1500, 5});  // crystal a little off
  b3.carriers.push_back({144.62e6, 5});        // a lone carrier
  runDetect(b3, sp, 8);
  l = det.lines();
  check(listed(l, 144.0015e6), "Quarz-Oberwelle 5 x 28,8 MHz erkannt");
  check(!listed(l, 144.62e6), "einzelner Träger bei 144,62 MHz nicht als Störung");

  // switched off: nothing listed, nothing hidden
  det.setEnabled(false);
  check(det.lines().empty() && det.count() == 0, "ausgeschaltet: keine Linien");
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

int main(int argc, char** argv) {
  std::string what = argc > 1 ? argv[1] : "all";
  if (what == "all" || what == "detect") testDetect();
  if (what == "all" || what == "cancel") testCancel();
  if (what == "all" || what == "protect") testProtect();
  printf("Störlinienfilter: %d/%d Prüfungen bestanden\nRESULT %s\n", checks - fails, checks, fails ? "FEHLER" : "OK");
  return fails ? 1 : 0;
}
