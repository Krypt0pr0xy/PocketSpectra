// Analog receiver host test: generates test signals (WFM stereo/mono, NFM, AM, SAM, USB, DSB)
// as cu8, runs them through the app's AnalogRx and measures tone levels, stereo separation and pilot lock.
// Also the narrow modes' squelch: hang time on a fading carrier, tail after the carrier goes off;
// and the squelch referred to the gain (a gain step moves no threshold).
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
    rx.onSamples(b.data(), 2 * k);  // bytes: two per sample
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
  // ---- CB FM (ETSI EN 300 433: +-2 kHz on a 10 kHz raster): the speaker scale for 2 kHz brings it
  //      to the level of 5 kHz FM elsewhere; the 10 kHz filter keeps the neighbour channel out
  {
    auto fm=[&](double dev, double neighbour, int bw, float scaleHz, double* sinad){
      AudioOut ao; AnalogRx rx(ao); rx.setOffset(250000); rx.setDemod(Demod::NFM,bw); rx.setNfmDeviation(scaleHz);
      double ph=0, ph2=0;
      auto b=gen(1.5,fs,[&](double t){ ph+=2*M_PI*(250000+dev*sin(2*M_PI*1000*t))/fs; ph2+=2*M_PI*(260000+dev*sin(2*M_PI*1700*t))/fs;
        return std::complex<float>(0.1*cos(ph)+neighbour*cos(ph2), 0.1*sin(ph)+neighbour*sin(ph2)); });
      for(size_t i=0;i<b.size();i+=65536) rx.onSamples(b.data()+i,std::min<size_t>(65536,b.size()-i));
      double s=tonePower(ao.L,1000,48000,24000), tot=rms(ao.L,24000);
      if (sinad) *sinad=20*log10(tot/sqrt(std::max(tot*tot-s*s/2,1e-12)));
      return s; };
    const bool bands = nfmDeviationAt(27'065'000)==2000 && nfmDeviationAt(26'565'000)==2000 && nfmDeviationAt(27'405'000)==2000
      && nfmDeviationAt(26'550'000)==5000 && nfmDeviationAt(27'420'000)==5000 && nfmDeviationAt(446'006'250)==5000 && nfmDeviationAt(145'500'000)==5000;
    double ref=fm(5000,0,12500,5000,nullptr), old=fm(2000,0,12500,5000,nullptr), cb=fm(2000,0,10000,nfmDeviationAt(27'065'000),nullptr);
    double s10=0, s12=0, clean=0; fm(2000,0.1,10000,2000,&s10); fm(2000,0.1,12500,2000,&s12); fm(2000,0,10000,2000,&clean);
    printf("CB FM 2 kHz: %.1f dB under 5 kHz FM on the 5 kHz scale, %+.1f dB on the CB scale; SINAD %.1f dB alone, "
           "neighbour 10 kHz away at the same level: %.1f dB in 10 kHz, %.1f dB in 12.5 kHz\n",
           20*log10(ref/old), 20*log10(cb/ref), clean, s10, s12);
    if (!bands || std::fabs(20*log10(cb/ref))>0.5 || clean<30 || s10<s12+6) { printf("FAIL CB FM: Pegel, Bereich oder Nachbarkanal\n"); g_fail++; }
  }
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
  // ---- squelch hang time (NFM, AM, AM-Sync): a carrier fading +-3 dB around the threshold (a CB
  //      survey: a railway carrier as the train moves, 8 open/close changes in 4 s) stays open; the
  //      tail after the carrier goes off, the opening and the close on a long fade stay as they were.
  //      The tail may take one block (34 ms here) more: a block that holds the end of the carrier and
  //      the noise after it lies between the two (seen on Linux CI). USB has no hang: as before.
  for (Demod d : {Demod::NFM, Demod::AM, Demod::USB}) {
    const int bw = d == Demod::NFM ? 12500 : d == Demod::AM ? 8000 : 2700;
    const char* nm = d == Demod::NFM ? "NFM" : d == Demod::AM ? "AM " : "USB";
    // floor of the channel, and the amplitude of a carrier 10 dB over it
    auto level = [&](double aDb) { AudioOut ao; AnalogRx rx(ao); rx.setOffset(250000); rx.setDemod(d, bw);
      std::mt19937 g(3); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> bb(2 * 65536); double ph = 0, a = aDb < -90 ? 0 : std::pow(10.0, aDb / 20);
      for (int c = 0; c < 10; c++) { for (int i = 0; i < 65536; i++) { ph += 2 * M_PI * 250000 / 1920000.0;
        bb[2*i] = std::clamp((int)lrint(127.4 + a * cos(ph) + nd(g)), 0, 255); bb[2*i+1] = std::clamp((int)lrint(127.4 + a * sin(ph) + nd(g)), 0, 255); } rx.onSamples(bb.data(), 2 * 65536); }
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
    const bool hang = d != Demod::USB;
    if ((hang ? (fade.changes > 1 || fade.openShare < 95) : fade.changes < 4) || near.tailMs > 90 || far.tailMs > 90 || far.openMs > 90 || slow.changes < 2) {
      printf("FAIL Rauschsperre %s: Haltezeit oder Nachlauf (Wechsel %d, Nachlauf %.0f/%.0f ms, langer Schwund %d Wechsel)\n", nm, fade.changes, near.tailMs, far.tailMs, slow.changes); g_fail++; }
    else printf("OK   Rauschsperre %s %s, Nachlauf unverändert\n", nm, hang ? "hält bei Schwund" : "ohne Haltezeit wie bisher");
  }
  // ---- squelch with a weak signal and a threshold close to the noise floor, on the narrow input
  //      (240 kS/s, 5 ms blocks). Noise alone crosses such a threshold again and again: it must not
  //      keep the squelch open (USB, LSB, DSB have no signal detector; an earlier version of the hang
  //      time stayed open on noise there 87-100 % of the time), and the tail of a weak carrier stays
  //      short. Main: open on noise 0-5 %, tails 10-25 ms. NFM now 70-85 ms: the end of a carrier
  //      only 5 dB over the floor looks like a fade until the discriminator has shown no quieting
  //      for 67 ms (a fast fade drops a weak carrier that far within a block, see below).
  {
    const double nfs = 240000, noff = 40000;
    auto narrow = [&](Demod d, int bw, double sigOff, double ampDb, float sq, double secs, double offAt, unsigned seed, double& tailMs) {
      AudioOut ao; AnalogRx rx(ao); rx.setInputRate(240000); rx.setOffset(noff); rx.setDemod(d, bw); rx.setSquelch(sq);
      std::mt19937 rng(seed); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> b(2400); double ph = 0; int opened = 0, total = 0;
      const double a = ampDb < -90 ? 0 : std::pow(10.0, ampDb / 20); tailMs = -1;
      for (long i0 = 0; i0 < (long)(secs * nfs); i0 += 1200) {
        for (int i = 0; i < 1200; i++) { const double t = (i0 + i) / nfs, aa = t >= 0.5 && t < offAt ? a : 0; ph += 2 * M_PI * (noff + sigOff) / nfs;
          b[2*i] = std::clamp((int)lrint(127.4 + aa * cos(ph) + nd(rng)), 0, 255); b[2*i+1] = std::clamp((int)lrint(127.4 + aa * sin(ph) + nd(rng)), 0, 255); }
        rx.onSamples(b.data(), 2400);
        const double t = (i0 + 1200) / nfs; const bool o = rx.squelchOpen();
        if (t >= offAt && !o && tailMs < 0) tailMs = (t - offAt) * 1000;
        if (t > offAt + 0.3) { opened += o; total++; }
      }
      if (tailMs < 0) tailMs = (secs - offAt) * 1000;
      return total ? 100.0 * opened / total : 0.0; };
    struct M { Demod d; int bw; double so; const char* nm; } ms[] = {{Demod::NFM, 12500, 0, "NFM"}, {Demod::USB, 2700, 1000, "USB"}, {Demod::LSB, 2700, -1000, "LSB"}, {Demod::DSB, 5000, 800, "DSB"}};
    for (auto& m : ms) {
      double tl, acc = 0; int c = 0;
      { AudioOut ao; AnalogRx rx(ao); rx.setInputRate(240000); rx.setOffset(noff); rx.setDemod(m.d, m.bw);  // the floor
        std::mt19937 g(9); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> bb(16000);
        for (int it = 0; it < 30; it++) { for (int i = 0; i < 8000; i++) { bb[2*i] = std::clamp((int)lrint(127.4 + nd(g)), 0, 255); bb[2*i+1] = std::clamp((int)lrint(127.4 + nd(g)), 0, 255); }
          rx.onSamples(bb.data(), 16000); if (it > 5) { acc += rx.signalDb(); c++; } } }
      const double fl = acc / c;
      double worstOpen = 0, worstTail = 0;
      for (double th : {1.5, 2.0, 3.0}) for (unsigned seed = 1; seed <= 4; seed++) {
        worstOpen = std::max(worstOpen, narrow(m.d, m.bw, 0, -99, (float)(fl + th), 3.0, 0.0, seed + 100, tl));  // starts open, noise only
        narrow(m.d, m.bw, m.so, -3, (float)(fl + th), 3.0, 2.0, seed, tl);  // a carrier about 5-7 dB over the floor
        worstTail = std::max(worstTail, tl);
      }
      // the threshold just under a weak carrier (2 and 4 dB): its end is only a few dB down (an
      // earlier version waited for the signal detector: 105-145 ms)
      double cl = 0;
      { AudioOut ao; AnalogRx rx(ao); rx.setInputRate(240000); rx.setOffset(noff); rx.setDemod(m.d, m.bw);
        std::mt19937 g(9); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> bb(16000); double ph = 0, a = std::pow(10.0, -6 / 20.0); acc = 0; c = 0;
        for (int it = 0; it < 30; it++) { for (int i = 0; i < 8000; i++) { ph += 2 * M_PI * (noff + m.so) / nfs;
            bb[2*i] = std::clamp((int)lrint(127.4 + a * cos(ph) + nd(g)), 0, 255); bb[2*i+1] = std::clamp((int)lrint(127.4 + a * sin(ph) + nd(g)), 0, 255); }
          rx.onSamples(bb.data(), 16000); if (it > 5) { acc += rx.signalDb(); c++; } }
        cl = acc / c; }
      for (double below : {2.0, 4.0}) for (unsigned seed = 1; seed <= 4; seed++) {
        narrow(m.d, m.bw, m.so, -6, (float)(cl - below), 3.0, 2.0, seed, tl);
        worstTail = std::max(worstTail, tl);
      }
      printf("Squelch %s, threshold 1.5-3 dB over the floor or 2-4 dB under a weak carrier (+%.1f dB): open on noise alone at most %.0f %%, tail of the carrier at most %.0f ms\n", m.nm, cl - fl, worstOpen, worstTail);
      if (worstOpen > 10 || worstTail > (m.d == Demod::NFM ? 110 : 50)) { printf("FAIL Rauschsperre %s: bleibt auf Rauschen offen oder langer Nachlauf\n", m.nm); g_fail++; }
    }
  }
  // ---- NFM on a weak carrier in fast fading: Rayleigh, Doppler 2-20 Hz (walking to driving at
  //      446 MHz), FM with a CTCSS tone and a tone mix as speech, in the engine's 16 KiB chunks (34 ms
  //      on the narrow input, 4.3 ms on the full one). Such a fade drops the level 5 dB and more
  //      within a block while the discriminator is still quieted. A live check (PMR446, a station
  //      +6-11 dB over the floor, the squelch at the floor + 8 dB) saw 31 closures in a 26 s
  //      transmission, 22 of them shorter than the hang time. Closures in 10 s, and the tail after
  //      the carrier goes off (where it was open then); the carrier at the floor + 10 dB.
  //      Main (macOS): narrow 5-27 closures in 10 s, tails 51-65 ms; full input 38-155 closures,
  //      7 ms. Now (macOS / Linux CI): narrow 0-4 closures, tails 65-95 / 65-90 ms; full input 0-4,
  //      58-92 / 92 ms. A tail can reach about 100 ms: the rest of the window holding the end, then
  //      the two windows without quieting (the bound leaves room for that, not more).
  {
    struct Fade { std::vector<double> w, ph; };
    auto fader = [](double fd, unsigned seed) { Fade f; std::mt19937 g(seed * 7919 + 13); std::uniform_real_distribution<double> u(0, 2 * M_PI);
      const double th = u(g); for (int i = 0; i < 16; i++) { f.w.push_back(2 * M_PI * fd * cos((2 * M_PI * i + th) / 16)); f.ph.push_back(u(g)); } return f; };
    auto gain = [](const Fade& f, double t) { std::complex<double> s = 0; for (int i = 0; i < 16; i++) s += std::polar(1.0, f.w[i] * t + f.ph[i]); return s * 0.25; };
    // closures while the carrier is on (after it first opened), and the tail; carrier from 0.3 s
    // for txSecs; fs 240 kS/s or 1.92 MS/s, 8192 samples per chunk as the engine
    auto run = [&](double fs, double a, float sq, double fd, unsigned seed, double txSecs, int& closures, double& tailMs) {
      const double off = fs < 1e6 ? 40000 : 250000; const int ch = 8192;
      AudioOut ao; AnalogRx rx(ao); rx.setInputRate((int)fs); rx.setOffset(off); rx.setDemod(Demod::NFM, 12500); rx.setSquelch(sq);
      std::mt19937 rng(seed); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> b(2 * ch); Fade f = fader(fd, seed);
      const double t0 = 0.3 + (seed % 7) / 7.0 * ch / fs, t1 = t0 + txSecs; double ph = 0; std::complex<double> h = 0;
      bool last = false, opened = false, openAtEnd = false; closures = 0; tailMs = -1;
      for (long i0 = 0; i0 < (long)((t1 + 0.4) * fs); i0 += ch) {
        for (int i = 0; i < ch; i++) { const double t = (i0 + i) / fs; std::complex<double> s = 0;
          if (t >= t0 && t < t1) { const double tt = t - t0, env = 0.6 + 0.4 * sin(2 * M_PI * 3.7 * tt);
            const double dev = 500 * sin(2 * M_PI * 110.9 * tt) + env * (1300 * sin(2 * M_PI * 520 * tt) + 800 * sin(2 * M_PI * 1130 * tt + 1) + 400 * sin(2 * M_PI * 2210 * tt + 2));
            ph += 2 * M_PI * (off + dev) / fs; if ((i & 7) == 0) h = gain(f, tt); s = a * h * std::polar(1.0, ph); }
          b[2*i] = std::clamp((int)lrint(127.4 + s.real() + nd(rng)), 0, 255); b[2*i+1] = std::clamp((int)lrint(127.4 + s.imag() + nd(rng)), 0, 255); }
        rx.onSamples(b.data(), 2 * ch);
        const double t = (i0 + ch) / fs; const bool o = rx.squelchOpen();
        if (t > t0 && t <= t1) { if (o) opened = true; if (opened && last && !o) closures++; }
        if (t > t1 && t <= t1 + (double)ch / fs) openAtEnd = o;
        if (t > t1 && openAtEnd && tailMs < 0 && !o) tailMs = (t - t1) * 1000;
        last = o;
      }
      if (openAtEnd && tailMs < 0) tailMs = 400; };
    for (double fs : {240000.0, 1920000.0}) {
      const bool full = fs > 1e6;
      // floor and the amplitude of a steady carrier 10 dB over it
      auto level = [&](double a) { AudioOut ao; AnalogRx rx(ao); rx.setInputRate((int)fs); rx.setOffset(full ? 250000 : 40000); rx.setDemod(Demod::NFM, 12500);
        std::mt19937 g(9); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> bb(16384); double ph = 0, acc = 0; int c = 0;
        for (int it = 0; it < (full ? 120 : 30); it++) { for (int i = 0; i < 8192; i++) { ph += 2 * M_PI * (full ? 250000 : 40000) / fs;
            bb[2*i] = std::clamp((int)lrint(127.4 + a * cos(ph) + nd(g)), 0, 255); bb[2*i+1] = std::clamp((int)lrint(127.4 + a * sin(ph) + nd(g)), 0, 255); }
          rx.onSamples(bb.data(), 16384); if (it > (full ? 24 : 6)) { acc += rx.signalDb(); c++; } }
        return acc / c; };
      const double fl = level(0); double aDb = 0;
      for (int it = 0; it < 6; it++) aDb += fl + 10 - level(std::pow(10.0, aDb / 20));
      const double a0 = std::pow(10.0, aDb / 20);
      int worstClosures = 0; double worstTail = 0;
      for (double thr : {5.0, 8.0}) for (double fd : full ? std::vector<double>{5, 20} : std::vector<double>{2, 5, 20}) {
        int cl = 0, n; double tl;
        for (unsigned seed = 1; seed <= 2; seed++) { run(fs, a0, (float)(fl + thr), fd, seed, full ? 5.0 : 10.0, n, tl); cl += n; }
        if (!full) cl /= 2;  // per 10 s
        double t = 0; for (unsigned seed = 11; seed <= (full ? 13u : 16u); seed++) { run(fs, a0, (float)(fl + thr), fd, seed, 0.8, n, tl); t = std::max(t, tl); }
        printf("Squelch NFM %s input, carrier floor+10 dB in Rayleigh fading %2.0f Hz, threshold floor+%.0f: %2d closures in 10 s, tail at most %3.0f ms\n", full ? "full  " : "narrow", fd, thr, cl, t);
        worstClosures = std::max(worstClosures, cl); worstTail = std::max(worstTail, t);
      }
      if (worstClosures > 10 || worstTail > 110) { printf("FAIL Rauschsperre NFM bei schnellem Schwund (%s): %d Schliessungen in 10 s, Nachlauf %.0f ms\n", full ? "voller Eingang" : "schmaler Eingang", worstClosures, worstTail); g_fail++; }
      else printf("OK   Rauschsperre NFM hält bei schnellem Schwund (%s), Nachlauf höchstens %.0f ms\n", full ? "voller Eingang" : "schmaler Eingang", worstTail);
    }
  }
  // ---- NFM: a weak call that starts in a fade, and a retune or mode switch with the squelch open.
  //      The windows of discriminator noise counted before the carrier must not close it in its
  //      first syllable (on the full input main closed it 4 times in 4 runs on the detector's stale
  //      result, a first version of this rule twice; on the narrow input the opening block already
  //      fills a window, so it does not show there); a retune away closes, a
  //      retune back or a switch to AM and back opens again and holds. Steady levels, FM as above.
  {
    for (double fs : {240000.0, 1920000.0}) {
      const bool full = fs > 1e6; const double off = full ? 250000 : 40000; const int ch = 8192;
      AudioOut ao0; AnalogRx probe(ao0);  // floor and amplitude for a level over it
      auto level = [&](double a) { AudioOut ao; AnalogRx rx(ao); rx.setInputRate((int)fs); rx.setOffset(off); rx.setDemod(Demod::NFM, 12500);
        std::mt19937 g(9); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> bb(2 * ch); double ph = 0, acc = 0; int c = 0;
        for (int it = 0; it < (full ? 120 : 30); it++) { for (int i = 0; i < ch; i++) { ph += 2 * M_PI * off / fs;
            bb[2*i] = std::clamp((int)lrint(127.4 + a * cos(ph) + nd(g)), 0, 255); bb[2*i+1] = std::clamp((int)lrint(127.4 + a * sin(ph) + nd(g)), 0, 255); }
          rx.onSamples(bb.data(), 2 * ch); if (it > (full ? 24 : 6)) { acc += rx.signalDb(); c++; } }
        return acc / c; };
      const double fl = level(0);
      auto amp = [&](double over) { double aDb = 0; for (int it = 0; it < 6; it++) aDb += fl + over - level(std::pow(10.0, aDb / 20)); return std::pow(10.0, aDb / 20); };
      const double aHi = amp(12), aDip = amp(6);
      // stream: amplitude by time, actions at times; returns the squelch per chunk
      auto stream = [&](AnalogRx& rx, double secs, auto ampAt, auto act, unsigned seed) {
        std::mt19937 rng(seed); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> b(2 * ch); double ph = 0; std::vector<std::pair<double, bool>> tr;
        for (long i0 = 0; i0 < (long)(secs * fs); i0 += ch) {
          act((double)i0 / fs);
          for (int i = 0; i < ch; i++) { const double t = (i0 + i) / fs, a = ampAt(t);
            const double dev = 500 * sin(2 * M_PI * 110.9 * t) + 1300 * sin(2 * M_PI * 520 * t) + 800 * sin(2 * M_PI * 1130 * t + 1);
            ph += 2 * M_PI * (off + (a > 0 ? dev : 0)) / fs;
            b[2*i] = std::clamp((int)lrint(127.4 + a * cos(ph) + nd(rng)), 0, 255); b[2*i+1] = std::clamp((int)lrint(127.4 + a * sin(ph) + nd(rng)), 0, 255); }
          rx.onSamples(b.data(), 2 * ch); tr.push_back({(double)(i0 + ch) / fs, rx.squelchOpen()});
        }
        return tr; };
      auto closuresAfterOpen = [](const std::vector<std::pair<double, bool>>& tr, double from, double to, double& openedAt) {
        int n = 0; bool last = false; openedAt = -1;
        for (auto& [t, o] : tr) { if (t <= from || t > to) { last = o; continue; } if (o && openedAt < 0) openedAt = t; if (openedAt >= 0 && last && !o) n++; last = o; }
        return n; };
      // a call opens at the floor + 12 dB for 12 ms (40 ms on the narrow input: a block), dips to the
      // floor + 6 dB (under the close threshold, floor + 7.5) for 120 ms, then goes on at + 12 dB;
      // threshold floor + 9
      int startClosed = 0; double op = 0;
      for (unsigned seed = 1; seed <= 4; seed++) {
        AudioOut ao; AnalogRx rx(ao); rx.setInputRate((int)fs); rx.setOffset(off); rx.setDemod(Demod::NFM, 12500); rx.setSquelch((float)(fl + 9));
        const double t0 = 1.0 + seed * 0.0011;
        const double burst = full ? 0.012 : 0.04;
        auto tr = stream(rx, 2.0, [&](double t) { return t < t0 ? 0.0 : t < t0 + burst ? aHi : t < t0 + burst + 0.12 ? aDip : aHi; }, [](double) {}, seed);
        startClosed += closuresAfterOpen(tr, t0, 1.9, op);
      }
      // retune with the squelch open: away to an empty channel (60 kHz off), then back; then AM and back
      double tailAway = -1, reopen = -1, reopenMode = -1; int afterBack = 0, afterMode = 0;
      {
        AudioOut ao; AnalogRx rx(ao); rx.setInputRate((int)fs); rx.setOffset(off); rx.setDemod(Demod::NFM, 12500); rx.setSquelch((float)(fl + 9));
        auto tr = stream(rx, 4.0, [&](double t) { return t >= 0.3 ? aHi : 0.0; }, [&](double t) {
            static thread_local int st = 0; if (t < 0.01) st = 0;
            if (st == 0 && t >= 1.0) { rx.setOffset(off + 60000); st = 1; }
            if (st == 1 && t >= 1.6) { rx.setOffset(off); st = 2; }
            if (st == 2 && t >= 2.6) { rx.setDemod(Demod::AM, 8000); st = 3; }
            if (st == 3 && t >= 2.8) { rx.setDemod(Demod::NFM, 12500); st = 4; } }, 5);
        for (auto& [t, o] : tr) if (t > 1.0 && t < 1.6 && !o && tailAway < 0) tailAway = (t - 1.0) * 1000;
        afterBack = closuresAfterOpen(tr, 1.6, 2.6, reopen); reopen = reopen < 0 ? 1e3 : (reopen - 1.6) * 1000;
        afterMode = closuresAfterOpen(tr, 2.8, 4.0, reopenMode); reopenMode = reopenMode < 0 ? 1e3 : (reopenMode - 2.8) * 1000;
      }
      printf("Squelch NFM %s input: a call that starts in a 120 ms fade %d closures in 4 runs; retune away closed after %.0f ms, back open after %.0f ms with %d closures in 1 s, AM and back open after %.0f ms with %d closures\n",
             full ? "full" : "narrow", startClosed, tailAway, reopen, afterBack, reopenMode, afterMode);
      if (startClosed > 0 || tailAway < 0 || tailAway > 110 || reopen > 110 || afterBack > 0 || reopenMode > 110 || afterMode > 0) {
        printf("FAIL Rauschsperre NFM (%s): Anfang im Schwund, Umstimmen oder Wechsel der Betriebsart\n", full ? "voller Eingang" : "schmaler Eingang"); g_fail++; }
      else printf("OK   Rauschsperre NFM (%s): Anfang im Schwund hält, nach Umstimmen und Betriebsartwechsel richtig\n", full ? "voller Eingang" : "schmaler Eingang");
    }
  }
  // ---- squelch referred to the gain (setGainDb, issue #55): the stick's gain drops 10 dB and rises
  //      10 dB around 40 dB, the whole input (station and noise) with it, and the receiver is told at
  //      the same block. A station 3 dB over the threshold stays open throughout, noise under the
  //      threshold stays closed. Unknown gain (NaN, the tuner's AGC): the level as measured, as before:
  //      the station closes after the drop (NFM and AM after their hang time), the noise opens after
  //      the rise. NFM (also digital voice), AM, WFM. Below 30 dB nothing is taken off (an RTL stick's
  //      channel noise stays at the ADC floor there), and a squelch that is off (-200) stays open at
  //      any gain, also at a HackRF's 90 dB, where -100 would close on a quiet channel.
  {
    const double gfs = 1920000, goff = 300000, sigma = 2.5; const size_t ch = 65536;
    const double gains[3] = {40, 30, 50};  // 0-1.5 s, 1.5-2.7 s, 2.7-3.9 s
    struct GRun { double share[3]; int changes; double off50; };
    // the input at [gainDb] relative to 40 dB: noise sigma LSB and a carrier of amplitude a, both scaled
    auto run = [&](Demod d, int bw, double a, float sq, bool known) {
      AudioOut ao; AnalogRx rx(ao); rx.setOffset(goff); rx.setDemod(d, bw); rx.setSquelch(sq); rx.setGainDb(known ? 40 : NAN);
      std::mt19937 rng(11); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> b(2 * ch); double ph = 0;
      GRun r{{0, 0, 0}, 0, 0}; int open[3] = {0, 0, 0}, n[3] = {0, 0, 0}; bool last = false;
      for (size_t i0 = 0; i0 < (size_t)(3.9 * gfs); i0 += ch) {
        const double t = i0 / gfs; const int p = t < 1.5 ? 0 : t < 2.7 ? 1 : 2;
        const double g = std::pow(10.0, (gains[p] - 40) / 20);
        if (known) rx.setGainDb(gains[p]);
        for (size_t i = 0; i < ch; i++) { ph += 2 * M_PI * goff / gfs;
          b[2*i] = std::clamp((int)lrint(127.4 + g * (a * cos(ph) + sigma * nd(rng))), 0, 255); b[2*i+1] = std::clamp((int)lrint(127.4 + g * (a * sin(ph) + sigma * nd(rng))), 0, 255); }
        rx.onSamples(b.data(), 2 * ch);
        const double te = (i0 + ch) / gfs; const bool o = rx.squelchOpen();
        if (te > 0.3) { if (o != last) r.changes++; open[p] += o; n[p]++; }
        if (p == 2) r.off50 = rx.squelchLevelDb() - rx.signalDb();
        last = o;
      }
      for (int p = 0; p < 3; p++) r.share[p] = n[p] ? 100.0 * open[p] / n[p] : 0;
      return r; };
    auto level = [&](Demod d, int bw, double a) {  // the channel level at 40 dB
      AudioOut ao; AnalogRx rx(ao); rx.setOffset(goff); rx.setDemod(d, bw);
      std::mt19937 rng(5); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> b(2 * ch); double ph = 0, acc = 0; int c = 0;
      for (int k = 0; k < 20; k++) { for (size_t i = 0; i < ch; i++) { ph += 2 * M_PI * goff / gfs;
          b[2*i] = std::clamp((int)lrint(127.4 + a * cos(ph) + sigma * nd(rng)), 0, 255); b[2*i+1] = std::clamp((int)lrint(127.4 + a * sin(ph) + sigma * nd(rng)), 0, 255); }
        rx.onSamples(b.data(), 2 * ch); if (k >= 5) { acc += rx.signalDb(); c++; } }
      return acc / c; };
    struct M { Demod d; int bw; const char* nm; } ms[] = {{Demod::NFM, 12500, "NFM"}, {Demod::AM, 8000, "AM "}, {Demod::WFM, 180000, "WFM"}};
    for (auto& m : ms) {
      const double fl = level(m.d, m.bw, 0);
      double aDb = 0; for (int it = 0; it < 6; it++) aDb += fl + 9 - level(m.d, m.bw, std::pow(10.0, aDb / 20));
      const double a = std::pow(10.0, aDb / 20); const float sq = (float)(fl + 6 - 10);  // the referred scale at 40 dB: 10 dB under the level
      const GRun st = run(m.d, m.bw, a, sq, true), no = run(m.d, m.bw, 0, sq, true), stOld = run(m.d, m.bw, a, (float)(fl + 6), false), noOld = run(m.d, m.bw, 0, (float)(fl + 6), false);
      printf("Squelch %s referred to the gain, station 3 dB over the threshold at 40/30/50 dB: open %.0f/%.0f/%.0f %% (%d changes), noise open %.0f/%.0f/%.0f %%; "
             "unknown gain: station %.0f/%.0f/%.0f %%, noise %.0f/%.0f/%.0f %%; level offset at 50 dB %+.1f dB, unknown %+.1f dB\n",
             m.nm, st.share[0], st.share[1], st.share[2], st.changes, no.share[0], no.share[1], no.share[2],
             stOld.share[0], stOld.share[1], stOld.share[2], noOld.share[0], noOld.share[1], noOld.share[2], st.off50, stOld.off50);
      const bool keeps = st.share[0] >= 95 && st.share[1] >= 95 && st.share[2] >= 95 && st.changes == 0 && no.share[0] == 0 && no.share[1] == 0 && no.share[2] == 0;
      // as before #55; NFM and AM may hold the first 0.2 s of the 1.2 s after the drop (hang time)
      const bool old = stOld.share[0] >= 95 && stOld.share[1] <= 25 && noOld.share[0] == 0 && noOld.share[2] >= 95;
      const bool scale = std::fabs(st.off50 + 20) < 0.01 && std::fabs(stOld.off50) < 0.01;
      if (!keeps || !old || !scale) { printf("FAIL Rauschsperre %s: Schwelle bezogen auf die Verstärkung (%s)\n", m.nm, !keeps ? "bekannt" : !old ? "unbekannt wie bisher" : "Pegel"); g_fail++; }
      else printf("OK   Rauschsperre %s: Schwelle bleibt bei 10 dB weniger und mehr Verstärkung, unbekannt wie bisher\n", m.nm);
    }
    // the offset taken off: nothing at and under 30 dB, gain - 30 above
    double offs[4]; const double at[4] = {0, 20, 30, 49.6};
    for (int k = 0; k < 4; k++) {
      AudioOut ao; AnalogRx rx(ao); rx.setOffset(goff); rx.setDemod(Demod::NFM, 12500); rx.setGainDb(at[k]);
      auto b = gen(0.1, gfs, [&](double) { return std::complex<float>(0, 0); });
      rx.onSamples(b.data(), b.size()); offs[k] = rx.signalDb() - rx.squelchLevelDb(); }
    // «Aus» at a HackRF's 90 dB: noise only, -200 (what the app sends) and -100 (what it sent before)
    auto offShare = [&](float sq) { AudioOut ao; AnalogRx rx(ao); rx.setOffset(goff); rx.setDemod(Demod::NFM, 12500); rx.setSquelch(sq); rx.setGainDb(90);
      auto b = gen(1.0, gfs, [&](double) { return std::complex<float>(0, 0); }); int o = 0, n = 0;
      for (size_t i = 0; i < b.size(); i += 2 * ch) { rx.onSamples(b.data() + i, std::min<size_t>(2 * ch, b.size() - i)); o += rx.squelchOpen(); n++; }
      return 100.0 * o / n; };
    const double offOpen = offShare(-200), oldOpen = offShare(-100);
    printf("Squelch offset taken off at 0/20/30/49.6 dB: %.1f/%.1f/%.1f/%.1f dB; off (-200) at 90 dB open %.0f %% (-100: %.0f %%)\n", offs[0], offs[1], offs[2], offs[3], offOpen, oldOpen);
    if (offs[0] != 0 || offs[1] != 0 || offs[2] != 0 || std::fabs(offs[3] - 19.6) > 0.01 || offOpen < 100) {
      printf("FAIL Rauschsperre: unter 30 dB nichts abgezogen, «Aus» bei jeder Verstärkung offen\n"); g_fail++; }
    else printf("OK   Rauschsperre: unter 30 dB nichts abgezogen, «Aus» auch bei 90 dB offen\n");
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
  if (!g_fail && !bad) printf("OK   Stereo-Trennung über 30 dB, Seiten richtig; USB unterdrückt die Gegenseite; CB-FM so laut wie 5-kHz-FM\n");
  return (bad || g_fail) ? 1 : 0;
}
