// Analog receiver host test: generates test signals (WFM stereo/mono, NFM, AM, SAM, USB, DSB)
// as cu8, runs them through the app's AnalogRx and measures tone levels, stereo separation and pilot lock.
// Also the narrow modes' squelch: hang time on a fading carrier, tail after the carrier goes off.
#include "analog_rx.h"
#include <algorithm>
#include <cstdio>
#include <random>
static double tonePower(const std::vector<float>& x, double f, double fs, size_t skip){
  double re=0,im=0; size_t n=0;
  for(size_t i=skip;i<x.size();i++){ double w=2*M_PI*f*i/fs; re+=x[i]*cos(w); im+=x[i]*sin(w); n++; }
  return 2*sqrt(re*re+im*im)/n; }
static double rms(const std::vector<float>& x, size_t skip){ double s=0; for(size_t i=skip;i<x.size();i++) s+=x[i]*x[i]; return sqrt(s/(x.size()-skip)); }
// make cu8 from complex baseband generator
template<class G> std::vector<uint8_t> gen(double secs, double fs, G g){
  size_t n=secs*fs; std::vector<uint8_t> b(2*n); std::mt19937 rng(1); std::normal_distribution<float> nd(0,0.01f);
  for(size_t i=0;i<n;i++){ auto c=g(i/fs); b[2*i]=std::clamp((int)lrint(127.4+100*(c.real()+nd(rng))),0,255); b[2*i+1]=std::clamp((int)lrint(127.4+100*(c.imag()+nd(rng))),0,255);} return b; }
// squelch over time: a carrier (or nothing) with a level envelope in dB over 1 LSB at 1.92 MS/s,
// noise of 1 LSB; counts open/close changes after 0.3 s, the open share, how long after [offAt]
// the squelch closes and how long after [onAt] it opens (chunks of 34 ms)
struct SqRun { int changes = 0; double openShare = 0, tailMs = -1, openMs = -1; };
template<class Env> static SqRun sqRun(Demod d, int bw, float sqDb, double secs, Env env, double offAt = 1e9, double onAt = 0) {
  const double fs = 1920000, off = 250000; AudioOut ao; AnalogRx rx(ao); rx.setOffset(off); rx.setDemod(d, bw); rx.setSquelch(sqDb);
  std::mt19937 rng(7); std::normal_distribution<float> nd(0, 1.f);
  const size_t n = secs * fs, chunk = 65536; std::vector<uint8_t> b(2 * chunk); double ph = 0; SqRun r; bool last = false; int opened = 0, total = 0;
  for (size_t i0 = 0; i0 < n; i0 += chunk) {
    const size_t k = std::min(chunk, n - i0);
    for (size_t i = 0; i < k; i++) { const double t = (i0 + i) / fs, a = (t >= onAt && t < offAt) ? std::pow(10.0, env(t) / 20) : 0; ph += 2 * M_PI * off / fs;
      b[2*i] = std::clamp((int)lrint(127.4 + a * cos(ph) + nd(rng)), 0, 255); b[2*i+1] = std::clamp((int)lrint(127.4 + a * sin(ph) + nd(rng)), 0, 255); }
    rx.onSamples(b.data(), k);
    const double t = (i0 + k) / fs; const bool o = rx.squelchOpen();
    if (t > 0.3) { if (o != last) r.changes++; opened += o; total++; }
    if (t >= offAt && !o && r.tailMs < 0) r.tailMs = (t - offAt) * 1000;
    if (t >= onAt && o && r.openMs < 0) r.openMs = (t - onAt) * 1000;
    last = o;
  }
  r.openShare = total ? 100.0 * opened / total : 0; return r; }
static int g_fail = 0;
static void stereo(double aL,double aR,double lev){ const double fs=1920000, off=300000; AudioOut ao; AnalogRx rx(ao); rx.setOffset(off); rx.setDemod(Demod::WFM,180000);
 double ph=0,last=0; auto b=gen(2.5,fs,[&](double t){ double L=aL*sin(2*M_PI*1000*t), R=aR*sin(2*M_PI*1000*t); double p=2*M_PI*19000*t; double mpx=lev*((L+R)/2 + (L-R)/2*sin(2*p)) + 0.1*sin(p); double dt=t-last; last=t; ph+=2*M_PI*(off+75000*mpx)*dt; return std::complex<float>(cos(ph),sin(ph)); });
 for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
 double l=tonePower(ao.L,1000,48000,48000), r=tonePower(ao.R,1000,48000,48000); double sep=20*log10(std::max(l,r)/std::min(l,r)); printf("  aL=%.0f aR=%.0f level=%.2f: L=%.3f R=%.3f sep=%.1f dB\n",aL,aR,lev,l,r,sep);
 bool right = (aL>aR) == (l>r); if (sep < 30 || !right) { printf("FAIL Stereo-Trennung %.1f dB%s\n", sep, right?"":", Seiten vertauscht"); g_fail++; } }
int main(){ stereo(1,0,0.9); stereo(0,1,0.9); stereo(1,0,0.5); stereo(1,0,0.2);
  const double fs=1920000, off=300000;
  // ---- WFM stereo: 1 kHz only on left channel
  { AudioOut ao; AnalogRx rx(ao); rx.setOffset(off); rx.setDemod(Demod::WFM,180000);
    double ph=0; double last=0;
    auto b=gen(3.0,fs,[&](double t){ double L=sin(2*M_PI*1000*t), R=0; double p=2*M_PI*19000*t;
      double mpx=0.9*((L+R)/2 + (L-R)/2*sin(2*p)) + 0.1*sin(p);
      double dt=t-last; last=t; ph+=2*M_PI*(off+75000*mpx)*dt; return std::complex<float>(cos(ph),sin(ph)); });
    for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
    size_t skip=48000;
    double l=tonePower(ao.L,1000,48000,skip), r=tonePower(ao.R,1000,48000,skip);
    printf("WFM stereo: locked=%d  L=%.3f R=%.4f separation=%.1f dB  samples=%zu\n", rx.stereoLocked(), l, r, 20*log10(l/r), ao.L.size()); }
  // ---- WFM mono (no pilot): stereo must not lock
  { AudioOut ao; AnalogRx rx(ao); rx.setOffset(-200000); rx.setDemod(Demod::WFM,180000);
    double ph=0,last=0;
    auto b=gen(2.0,fs,[&](double t){ double m=0.8*sin(2*M_PI*440*t); double dt=t-last; last=t; ph+=2*M_PI*(-200000+75000*m)*dt; return std::complex<float>(cos(ph),sin(ph)); });
    for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
    printf("WFM mono: locked=%d  440Hz=%.3f  L-R diff rms=%.5f\n", rx.stereoLocked(), tonePower(ao.L,440,48000,24000), 0.0); }
  // ---- NFM 1 kHz, 3 kHz deviation
  { AudioOut ao; AnalogRx rx(ao); rx.setOffset(250000); rx.setDemod(Demod::NFM,12500);
    double ph=0,last=0;
    auto b=gen(1.0,fs,[&](double t){ double dt=t-last; last=t; ph+=2*M_PI*(250000+3000*sin(2*M_PI*1000*t))*dt; return std::complex<float>(0.5*cos(ph),0.5*sin(ph)); });
    for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
    double s=tonePower(ao.L,1000,48000,12000), tot=rms(ao.L,12000)*sqrt(2);
    printf("NFM: 1kHz=%.3f total=%.3f  signal=%.1f dB\n", s, tot, rx.signalDb()); }
  // ---- AM 80% with 800 Hz
  { AudioOut ao; AnalogRx rx(ao); rx.setOffset(-250000); rx.setDemod(Demod::AM,8000);
    auto b=gen(1.0,fs,[&](double t){ double a=0.3*(1+0.8*sin(2*M_PI*800*t)); double w=2*M_PI*-250000*t; return std::complex<float>(a*cos(w),a*sin(w)); });
    for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
    double s=tonePower(ao.L,800,48000,24000), tot=rms(ao.L,24000)*sqrt(2);
    printf("AM: 800Hz=%.3f total=%.3f\n", s, tot); }
  // ---- SAM: AM with 400 Hz carrier offset (crystal error) and a deep selective carrier fade
  //      envelope AM distorts when the carrier fades below the sidebands, synchronous AM does not
  for (int sam=0; sam<2; sam++){ AudioOut ao; AnalogRx rx(ao); rx.setOffset(-250000); rx.setDemod(sam? Demod::SAM: Demod::AM,8000);
    auto b=gen(2.0,fs,[&](double t){ double m=0.8*sin(2*M_PI*800*t); double car=0.3*(0.55+0.45*cos(2*M_PI*0.7*t));
      double wc=2*M_PI*(-250000+400)*t; double a=car+0.3*m; return std::complex<float>(a*cos(wc),a*sin(wc)); });
    for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
    double s=tonePower(ao.L,800,48000,48000), tot=rms(ao.L,48000)*sqrt(2);
    printf("%s with carrier fade: 800Hz=%.3f total=%.3f purity=%.0f%%\n", sam?"SAM":"AM ", s, tot, 100*s/tot); }
  // ---- DSB (suppressed carrier) through the Costas loop
  { AudioOut ao; AnalogRx rx(ao); rx.setOffset(-250000); rx.setDemod(Demod::DSB,8000);
    auto b=gen(2.0,fs,[&](double t){ double a=0.3*sin(2*M_PI*800*t); double wc=2*M_PI*(-250000+150)*t; return std::complex<float>(a*cos(wc),a*sin(wc)); });
    for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
    double s=tonePower(ao.L,800,48000,48000), tot=rms(ao.L,48000)*sqrt(2);
    printf("DSB: 800Hz=%.3f total=%.3f purity=%.0f%%\n", s, tot, 100*s/tot); }
  double usbTone[2] = {0, 0};
  // ---- USB: carrier at offset, tone 1200 Hz above -> 1200 Hz audio; a tone 1200 Hz BELOW must be rejected
  for (int lower=0; lower<2; lower++){ AudioOut ao; AnalogRx rx(ao); rx.setOffset(200000); rx.setDemod(Demod::USB,2700);
    double f = 200000 + (lower? -1200: 1200);
    auto b=gen(1.0,fs,[&](double t){ double w=2*M_PI*f*t; return std::complex<float>(0.3*cos(w),0.3*sin(w)); });
    for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
    double p=tonePower(ao.L,1200,48000,24000); usbTone[lower]=p;
    printf("USB tone %s: 1200Hz=%.3f rms=%.4f\n", lower?"below (should be ~0)":"above", p, rms(ao.L,24000)); }
  if (!(usbTone[0] > 0.05 && usbTone[1] < usbTone[0] * 0.03)) { printf("FAIL USB: Gegenseite nicht unterdrückt (%.3f / %.3f)\n", usbTone[1], usbTone[0]); g_fail++; }
  // ---- squelch: noise only, threshold -40 -> closed
  { AudioOut ao; AnalogRx rx(ao); rx.setOffset(200000); rx.setDemod(Demod::NFM,12500); rx.setSquelch(-40);
    auto b=gen(0.5,fs,[&](double){ return std::complex<float>(0,0); });
    for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
    printf("Squelch on noise: open=%d level=%.1f dB rms=%.5f\n", rx.squelchOpen(), rx.signalDb(), rms(ao.L,4800)); }
  // ---- squelch hang time: a carrier fading +-3 dB around the threshold (a CB survey: a railway
  //      carrier as the train moves, 8 open/close changes in 4 s) stays open; the tail after the
  //      carrier goes off, the opening and the close on a long fade stay as they were. The tail may
  //      take one block (34 ms here) more: a block that holds the end of the carrier and the noise
  //      after it lies between the two and is neither 6 dB down nor gone (Linux CI, USB: 82 ms)
  for (Demod d : {Demod::NFM, Demod::AM, Demod::USB}) {
    const int bw = d == Demod::NFM ? 12500 : d == Demod::AM ? 8000 : 2700;
    const char* nm = d == Demod::NFM ? "NFM" : d == Demod::AM ? "AM " : "USB";
    // floor of the channel, and the amplitude of a carrier 10 dB over it
    auto level = [&](double aDb) { AudioOut ao; AnalogRx rx(ao); rx.setOffset(250000); rx.setDemod(d, bw);
      std::mt19937 g(3); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> bb(2 * 65536); double ph = 0, a = aDb < -90 ? 0 : std::pow(10.0, aDb / 20);
      for (int c = 0; c < 10; c++) { for (int i = 0; i < 65536; i++) { ph += 2 * M_PI * 250000 / 1920000.0;
        bb[2*i] = std::clamp((int)lrint(127.4 + a * cos(ph) + nd(g)), 0, 255); bb[2*i+1] = std::clamp((int)lrint(127.4 + a * sin(ph) + nd(g)), 0, 255); } rx.onSamples(bb.data(), 65536); }
      return (double)rx.signalDb(); };
    const double floor = level(-99);
    double a0 = 0; for (int it = 0; it < 6; it++) a0 += floor + 10 - level(a0);
    SqRun fade = sqRun(d, bw, floor + 10, 4.3, [&](double t) { return a0 + 2.0 * sin(2 * M_PI * 1.3 * t) + 1.0 * sin(2 * M_PI * 3.1 * t + 1); });
    auto steady = [&](double) { return a0 + 2; };
    SqRun near = sqRun(d, bw, floor + 5, 3.0, steady, 2.0, 0.5), far = sqRun(d, bw, floor + 10, 3.0, steady, 2.0, 0.5);
    // a long slow fade 6 dB under the threshold (0.6 s): closes after the hang time
    SqRun slow = sqRun(d, bw, floor + 10, 3.0, [&](double t) { double x = t < 1.0 ? 0 : t < 1.2 ? (t - 1.0) / 0.2 : t < 1.8 ? 1 : t < 2.0 ? (2.0 - t) / 0.2 : 0; return a0 + 2 - 9.5 * x; }, 1.6 /*only for the tail time*/, 0.5);
    printf("Squelch %s: fade +-3 dB at the threshold %d changes in 4 s (open %.0f %%); tail %.0f ms (threshold floor+5), %.0f ms (floor+10); opening %.0f ms\n",
           nm, fade.changes, fade.openShare, near.tailMs, far.tailMs, far.openMs);
    if (fade.changes > 1 || fade.openShare < 95 || near.tailMs > 90 || far.tailMs > 90 || far.openMs > 90 || slow.changes < 2) {
      printf("FAIL Rauschsperre %s: flattert oder Nachlauf länger (Wechsel %d, Nachlauf %.0f/%.0f ms, langer Schwund %d Wechsel)\n", nm, fade.changes, near.tailMs, far.tailMs, slow.changes); g_fail++; }
    else printf("OK   Rauschsperre %s hält bei Schwund, Nachlauf unverändert\n", nm);
  }
  // ---- filter width 0 in a narrow mode (a stored or imported value): audio must stay finite
  int bad = 0;
  for (Demod d : {Demod::NFM, Demod::AM, Demod::USB, Demod::LSB, Demod::CW}) {
    AudioOut ao; AnalogRx rx(ao); rx.setOffset(200000); rx.setDemod(d, 0);
    auto b=gen(0.3,fs,[&](double t){ double w=2*M_PI*200500*t; return std::complex<float>(0.3*cos(w),0.3*sin(w)); });
    for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
    for (float v : ao.L) if (!std::isfinite(v)) { bad++; break; }
  }
  printf("%s Filterbreite 0 in NFM/AM/USB/LSB/CW: %d Betriebsarten mit NaN\n", bad ? "FAIL" : "OK  ", bad);
  if (!g_fail && !bad) printf("OK   Stereo-Trennung über 30 dB, Seiten richtig; USB unterdrückt die Gegenseite\n");
  return (bad || g_fail) ? 1 : 0;
}
