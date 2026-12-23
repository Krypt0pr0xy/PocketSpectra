// Tone squelch (tone_squelch.h): CTCSS tones and DCS codes in front of "speech" (harmonics
// 300-3000 Hz under a syllable envelope, as radios filter the voice above 300 Hz when signalling)
// and noise. First the detector alone on a discriminator-like signal (every tone incl. the
// closest neighbours, DCS normal/inverted, false alarms on speech, noise and the other kind; a found
// tone held through loud speech in the tone range, neighbours, tone changes), then the whole NFM
// path through AnalogRx: audio only with the right tone/code, the tone itself removed from the
// speaker signal, closed with the carrier.
#include "analog_rx.h"
#include <cstdio>
#include <array>
#include <algorithm>
#include <random>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

static const double FS = 48000;

// speech-like signal: harmonics of a gliding voice (f0 260-380 Hz) under syllables, through the
// transmitter's speech highpass (4th order at 300 Hz) that radios with CTCSS/DCS use
struct Voice {
    double ph[8] = {}, t = 0, z[4] = {};
    double hp(double x, double* s) {
        const double K = std::tan(M_PI * 300 / FS), q = std::sqrt(0.5), n = 1 / (1 + K / q + K * K);
        const double b0 = n, a1 = 2 * (K * K - 1) * n, a2 = (1 - K / q + K * K) * n;
        double y = b0 * x + s[0];
        s[0] = -2 * b0 * x - a1 * y + s[1];
        s[1] = b0 * x - a2 * y;
        return y;
    }
    double next() { return hp(hp(raw(), z), z + 2); }
    double raw() {
        t += 1 / FS;
        double f0 = 320 + 60 * std::sin(2 * M_PI * 0.7 * t);
        double env = std::pow(std::fabs(std::sin(2 * M_PI * 2.1 * t)), 0.5);
        double v = 0;
        for (int h = 0; h < 8; h++) { ph[h] += 2 * M_PI * f0 * (h + 1) / FS; v += std::sin(ph[h]) / (h + 1); }
        return env * v;
    }
};

// signalling waveform: CTCSS sine or DCS NRZ (LSB first, repeating), lowpassed like a transmitter
struct Sig {
    int tone = -1, code = 0;
    double ph = 0, bit = 0, lp = 0;
    double next() {
        double s = 0;
        if (tone >= 0) { ph += 2 * M_PI * ToneSquelch::kTones[tone] / FS; s = std::sin(ph); }
        if (code != 0) {
            uint32_t w = ToneSquelch::encode(std::abs(code), code < 0);
            int b = (int)bit % 23;
            s = (w >> b & 1) ? 1 : -1;
            bit += ToneSquelch::kDcsBaud / FS;
        }
        lp += (s - lp) * (2 * M_PI * 300 / FS);
        return code != 0 ? lp : s;
    }
};

// feeds secs of voice*va + signalling*sa + noise; returns when the detector first shows the
// expected result (-1 = never) and what it shows at the end
struct Run { double t = -1; int ctcss = -1, dcs = 0; };
static Run detect(Sig sig, double va, double sa, double na, double secs, int wantTone, int wantCode, unsigned seed = 1) {
    ToneSquelch d; Voice v; std::mt19937 r(seed); std::normal_distribution<double> nd(0, 1);
    Run out;
    for (long i = 0; i < (long)(secs * FS); i++) {
        d.feed((float)(va * v.next() + sa * sig.next() + na * nd(r)));
        bool hit = (wantTone >= 0 && d.ctcss() == wantTone) || (wantCode != 0 && d.dcs() == wantCode);
        if (out.t < 0 && hit) out.t = i / FS;
    }
    out.ctcss = d.ctcss(); out.dcs = d.dcs();
    return out;
}

// loud speech in the tone range, as speech-like noise: Gaussian noise in 60-300 Hz under syllables
// (2.6 per second). On air (PMR446, CTCSS 173.8 and 67.0 Hz) loud speech left the tone only 3-6 %
// of the sub-audio power and 6-11 dB over the other tones for 0.2-0.3 s; the detector used to drop
// it then (three misses) and cut the audio mid-word. Noise, not a voice with harmonics: a voice
// whose fundamental stays on one frequency for 0.4 s is a tone to any detector.
struct LowVoice {
    std::mt19937 r{77};
    std::normal_distribution<double> nd{0, 1};
    double t = 0, z[6] = {};
    static double bq(double x, double* s, double fc, bool high) {
        const double K = std::tan(M_PI * fc / FS), q = std::sqrt(0.5), n = 1 / (1 + K / q + K * K);
        const double b0 = high ? n : K * K * n, b1 = high ? -2 * n : 2 * K * K * n, a1 = 2 * (K * K - 1) * n, a2 = (1 - K / q + K * K) * n;
        double y = b0 * x + s[0];
        s[0] = b1 * x - a1 * y + s[1];
        s[1] = b0 * x - a2 * y;
        return y;
    }
    double next() {
        t += 1 / FS;
        double env = std::pow(std::fabs(std::sin(2 * M_PI * 1.3 * t)), 0.7);
        return env * bq(bq(bq(nd(r), z, 60, true), z + 2, 300, false), z + 4, 300, false);
    }
};

// tone [tone] (amplitude sa) under loud low speech (va, from 1 s on) and some noise for secs. From
// t2 on [tone2] (amplitude sa2) is sent as well, and [tone] stops unless keep. Counts, in the 0.1 s steps after
// the first detection: the times the tone was lost before t2, the steps that showed a tone other
// than [tone] (before t2) or other than [tone] and [tone2] (after t2), and when [tone2] was shown.
struct Hold { double first = -1, second = -1; int drops = 0, others = 0, end = -1; };
static Hold hold(int tone, double sa, double va, double secs, unsigned seed, int tone2 = -1, double t2 = 1e9, double sa2 = 0, bool keep = false) {
    ToneSquelch d; LowVoice v; v.r.seed(seed + 100); std::mt19937 r(seed); std::normal_distribution<double> nd(0, 1);
    double ph = 0, ph2 = 0; Hold h; int last = -1;
    for (long i = 0; i < (long)(secs * FS); i++) {
        double t = i / FS;
        ph += 2 * M_PI * ToneSquelch::kTones[tone] / FS;
        double x = (t >= 1.0 ? va * v.next() : 0) + 0.05 * nd(r);  // the talker starts 1 s after key-up
        if (t < t2 || keep) x += sa * std::sin(ph);
        if (tone2 >= 0 && t >= t2) { ph2 += 2 * M_PI * ToneSquelch::kTones[tone2] / FS; x += sa2 * std::sin(ph2); }
        d.feed((float)x);
        if (i % 4800) continue;  // the detector decides every 0.1 s
        int c = d.ctcss();
        if (h.first < 0 && c == tone) h.first = t;
        if (t < t2) {
            if (h.first >= 0 && c != tone && last == tone) h.drops++;
            if (c >= 0 && c != tone) h.others++;
        } else {
            if (h.second < 0 && c == tone2) h.second = t - t2;
            if (c >= 0 && c != tone && c != tone2) h.others++;
        }
        last = c;
    }
    h.end = d.ctcss();
    return h;
}

int main() {
    printf("Detektor allein (Sprache 1, Signal 0,15, Rauschen 0,3):\n");
    int ok = 0, n = 0; double worst = 0;
    for (int k = 0; k < ToneSquelch::kNumTones; k++) {
        Sig s; s.tone = k;
        Run r = detect(s, 1, 0.15, 0.3, 1.5, k, 0, k + 1);
        n++; if (r.t >= 0 && r.ctcss == k) { ok++; worst = std::max(worst, r.t); }
        else printf("   CTCSS %.1f Hz: gefunden %d (%.1f Hz)\n", ToneSquelch::kTones[k], r.ctcss, r.ctcss >= 0 ? ToneSquelch::kTones[r.ctcss] : 0.f);
    }
    CHECK(ok == n && worst < 0.8, "CTCSS: %d von %d Tönen richtig erkannt (auch 67,0/69,3 Hz), spätestens nach %.2f s", ok, n, worst);
    ok = 0; n = 0; worst = 0;
    for (int c : ToneSquelch::kCodes) for (int inv = 0; inv < 2; inv++) {
        Sig s; s.code = inv ? -c : c;
        Run r = detect(s, 1, 0.15, 0.3, 1.0, -1, s.code, c + inv);
        // aliases (rotations of another code) may show the other code: that is what radios do too
        uint32_t want = ToneSquelch::encode(c, inv), got = r.dcs ? ToneSquelch::encode(std::abs(r.dcs), r.dcs < 0) : 0;
        bool same = false;
        for (int k = 0; k < 23 && got; k++) { if (got == want) same = true; got = ((got >> 1) | ((got & 1) << 22)) & 0x7FFFFF; }
        n++; if (same) { ok++; if (r.t >= 0) worst = std::max(worst, r.t); }
        else printf("   DCS %03d%c: gefunden %d\n", c, inv ? 'I' : 'N', r.dcs);
    }
    CHECK(ok == n && worst < 0.8, "DCS: %d von %d Codes (normal und invertiert) richtig erkannt, spätestens nach %.2f s", ok, n, worst);
    {
        // every code has a twin with the same bit stream (023I = 047N); the detector shows one name of
        // the two, and dcsName() gives that name for both settings: all 208 settings can open
        ToneSquelch d;
        std::unordered_map<int, int> uses;
        int named = 0, opens = 0;
        for (int c : ToneSquelch::kCodes) for (int inv = 0; inv < 2; inv++) {
            const int set = inv ? -c : c, name = d.dcsName(set);
            uses[name]++;
            uint32_t a = ToneSquelch::encode(c, inv), b = ToneSquelch::encode(std::abs(name), name < 0);
            bool same = false;
            for (int k = 0; k < 23; k++) { if (a == b) same = true; b = ((b >> 1) | ((b & 1) << 22)) & 0x7FFFFF; }
            named += same;
            Sig s; s.code = set;
            Run r = detect(s, 1, 0.15, 0.3, 1.0, -1, name, c + inv);
            if (r.t >= 0 && r.dcs == name) opens++;
            else printf("   DCS %03d%c eingestellt und gesendet: gefunden %d, Name der Einstellung %d\n", c, inv ? 'I' : 'N', r.dcs, name);
        }
        int pairs = 0;
        for (auto& u : uses) pairs += u.second == 2;
        CHECK(named == 208 && pairs == 104 && (int)uses.size() == 104, "DCS: %d von 208 Einstellungen haben einen Namen mit demselben Bitstrom, %d Paare", named, pairs);
        CHECK(opens == 208, "DCS: %d von 208 Einstellungen (104 Codes, normal und invertiert) öffnen bei ihrem eigenen Code", opens);
    }
    {
        int falseT = 0, falseD = 0;
        for (unsigned seed = 1; seed <= 4; seed++) {
            Sig none;
            Run a = detect(none, 1, 0, 0.3, 10, -1, 0, seed);    // speech only
            Run b = detect(none, 0, 0, 1.0, 10, -1, 0, seed);    // noise only
            Sig dcs; dcs.code = 23; Run c = detect(dcs, 1, 0.15, 0.3, 5, -1, 0, seed);   // DCS: no CTCSS
            Sig ct; ct.tone = 12; Run d = detect(ct, 1, 0.15, 0.3, 5, -1, 0, seed);      // CTCSS: no DCS
            falseT += (a.ctcss >= 0) + (b.ctcss >= 0) + (c.ctcss >= 0);
            falseD += (a.dcs != 0) + (b.dcs != 0) + (d.dcs != 0);
        }
        CHECK(falseT == 0 && falseD == 0, "keine Fehlerkennung in 4×(10 s Sprache, 10 s Rauschen, 5 s DCS/CTCSS): CTCSS %d, DCS %d", falseT, falseD);
    }

    {
        // opening: unchanged, two hits of the full test in a row after the 0.4 s window has filled
        Sig s; s.tone = 31;
        Run a = detect(s, 0, 0.15, 0.05, 1.0, 31, 0, 3);
        s.tone = 0;
        Run b = detect(s, 0, 0.15, 0.05, 1.0, 0, 0, 3);
        CHECK(std::fabs(a.t - 0.5) < 0.002 && std::fabs(b.t - 0.5) < 0.002, "Öffnen wie bisher: 173,8 Hz nach %.3f s, 67,0 Hz nach %.3f s", a.t, b.t);
    }
    printf("Halten bei lauter Sprache (sprachähnliches Rauschen 60-300 Hz im Tonbereich):\n");
    {
        int drops = 0, others = 0, never = 0;
        for (int tone : {0, 1, 3, 31, 49}) for (unsigned seed = 1; seed <= 4; seed++) {
            Hold h = hold(tone, 0.15, 3.0, 12, seed);
            drops += h.drops; others += h.others; never += h.first < 0;
        }
        CHECK(drops == 0 && others == 0 && never == 0, "Ton bleibt: 5 Töne × 4 × 12 s, verloren %d-mal, anderer Ton %d Schritte, nie erkannt %d", drops, others, never);
        // a neighbour that is sent does not open the tone beside it, also under loud speech
        int wrong = 0;
        for (int sent : {0, 1, 2, 3, 30, 32}) for (unsigned seed = 1; seed <= 3; seed++) wrong += hold(sent, 0.15, 3.0, 8, seed).others;
        CHECK(wrong == 0, "Nachbartöne 67,0/69,3/71,9/74,4 und 171,3/177,3 unter lauter Sprache: %d Schritte mit falschem Ton", wrong);
        int falseT = 0;
        for (unsigned seed = 1; seed <= 4; seed++) { Hold h = hold(0, 0, 3.0, 12, seed); falseT += h.others + (h.first >= 0); }
        CHECK(falseT == 0, "laute Sprache ohne Ton: %d Schritte mit einem Ton", falseT);
        // locked on 67.0, a weaker 69.3 (another radio, 6 dB down) joins: stays on 67.0
        Hold n = hold(0, 0.15, 3.0, 8, 5, 1, 3.0, 0.075, true);
        CHECK(n.first >= 0 && n.second < 0 && n.others == 0 && n.end == 0, "67,0 Hz gefunden, schwächerer 69,3 Hz kommt dazu: bleibt 67,0 Hz (zuletzt %.1f Hz)", n.end >= 0 ? ToneSquelch::kTones[n.end] : 0.f);
        // the tone changes without a break: as fast as before (the new tone passes the opening rule
        // twice, the old one no longer holds), also to the neighbour
        Hold f = hold(0, 0.15, 1.0, 5, 6, 49, 2.5, 0.15);
        CHECK(f.second >= 0 && f.second <= 0.6 && f.others == 0, "Wechsel 67,0 -> 254,1 Hz: nach %.1f s, kein dritter Ton", f.second);
        Hold g = hold(0, 0.15, 1.0, 5, 7, 1, 2.5, 0.15);
        CHECK(g.second >= 0 && g.second <= 0.6 && g.others == 0, "Wechsel 67,0 -> 69,3 Hz: nach %.1f s, kein dritter Ton", g.second);
        // the tone stops, only receiver noise: closes after the hold
        Hold e = hold(31, 0.15, 0, 3.5, 8, 31, 2.0, 0.0);
        CHECK(e.end < 0, "Ton weg, nur Rauschen: nach 1,5 s geschlossen (%d)", e.end);
    }

    printf("NFM durch AnalogRx (Sprache 2,5 kHz Hub, Ton 0,5 kHz Hub):\n");
    auto rx = [&](int tone, int code, int mode, int value, double noise, double& audioRms, double& tonePart, int& heardT, int& heardD) {
        const double fs = 1920000, off = 250000;
        AudioOut ao; AnalogRx r(ao);
        r.setOffset(off); r.setDemod(Demod::NFM, 12500); r.setSquelch(-200); r.setToneSquelch(mode, value);
        Voice v; Sig s; s.tone = tone; s.code = code;
        std::mt19937 rng(9); std::normal_distribution<float> nd(0, (float)noise);
        std::vector<uint8_t> buf(65536);
        double ph = 0, vs = 0, ss = 0;
        long n = (long)(3 * fs);
        for (long i = 0, bi = 0; i < n; i++) {
            if (i % 40 == 0) { vs = v.next(); ss = s.next(); }  // 48 kHz modulation, held
            ph += 2 * M_PI * (off + 2500 * 0.6 * vs + 500 * ss) / fs;
            buf[bi++] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (0.5 * std::cos(ph) + nd(rng))), 0, 255);
            buf[bi++] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (0.5 * std::sin(ph) + nd(rng))), 0, 255);
            if (bi == (long)buf.size()) { r.onSamples(buf.data(), bi); bi = 0; }
        }
        // last second of audio: level, and the share at the tone frequency (Goertzel)
        size_t a = ao.L.size() - 48000;
        double e = 0; for (size_t i = a; i < ao.L.size(); i++) e += ao.L[i] * ao.L[i];
        audioRms = std::sqrt(e / 48000);
        tonePart = -99;
        if (tone >= 0 && e > 0) {
            double w = 2 * M_PI * ToneSquelch::kTones[tone] / 48000, c = 2 * std::cos(w), s1 = 0, s2 = 0;
            for (size_t i = a; i < ao.L.size(); i++) { double x = ao.L[i] + c * s1 - s2; s2 = s1; s1 = x; }
            double p = (s1 * s1 + s2 * s2 - c * s1 * s2) * 2 / 48000;  // tone power (amplitude^2 / 2 ... *2/N)
            tonePart = 10 * std::log10(p / 48000 * 2 / (e / 48000) + 1e-12);
        }
        heardT = r.heardCtcss(); heardD = r.heardDcs();
    };
    double rms, part; int ht, hd;
    rx(8, 0, 1, 8, 0.05, rms, part, ht, hd);
    CHECK(rms > 0.05 && ht == 8, "CTCSS 88,5 Hz eingestellt und gesendet: Ton offen (%.3f), gehört %.1f Hz", rms, ht >= 0 ? ToneSquelch::kTones[ht] : 0.f);
    CHECK(part < -25, "Pilotton aus dem Lautsprecher gefiltert: %.0f dB der Lautstärke", part);
    rx(8, 0, 1, 9, 0.05, rms, part, ht, hd);
    CHECK(rms < 1e-4, "CTCSS 91,5 Hz eingestellt, 88,5 Hz gesendet: stumm (%.5f)", rms);
    rx(-1, 0, 1, 8, 0.05, rms, part, ht, hd);
    CHECK(rms < 1e-4 && ht < 0, "CTCSS eingestellt, kein Ton gesendet: stumm (%.5f)", rms);
    rx(-1, 23, 2, 23, 0.05, rms, part, ht, hd);
    CHECK(rms > 0.05 && hd == 23, "DCS 023N eingestellt und gesendet: Ton offen (%.3f), gehört %d", rms, hd);
    rx(-1, -23, 2, 23, 0.05, rms, part, ht, hd);
    CHECK(rms < 1e-4 && hd == -23, "DCS 023N eingestellt, 023I gesendet: stumm (%.5f), gehört %d", rms, hd);
    rx(-1, 47, 2, 47, 0.05, rms, part, ht, hd);
    CHECK(rms > 0.05 && hd == 47, "DCS 047N eingestellt und gesendet (Bitstrom von 023I): Ton offen (%.3f), gehört %d", rms, hd);
    rx(-1, -23, 2, 47, 0.05, rms, part, ht, hd);
    CHECK(rms > 0.05 && hd == 47, "DCS 047N eingestellt, 023I gesendet (derselbe Bitstrom): Ton offen (%.3f), gehört %d", rms, hd);
    rx(-1, 23, 2, 47, 0.05, rms, part, ht, hd);
    CHECK(rms < 1e-4 && hd != 47, "DCS 047N eingestellt, 023N gesendet: stumm (%.5f), gehört %d", rms, hd);
    rx(-1, 0, 0, 0, 0.05, rms, part, ht, hd);
    CHECK(rms > 0.05 && ht < 0 && hd == 0, "Squelch-Typ Rauschen: Ton offen (%.3f), nichts gehört", rms);
    rx(8, 0, 1, 8, 0.25, rms, part, ht, hd);
    CHECK(rms > 0.05 && ht == 8, "CTCSS bei schwachem Signal (Rauschen 0,25): offen (%.3f)", rms);
    {
        // Radio A sends tone [ta] for 3 s (carrier, speech), then the carrier is off for [gap]
        // (receiver noise), then radio B keys up for 2 s: without a tone (tb = -1) or with tone tb,
        // speech and loud low speech in the tone range. CTCSS of A set. Per 5 ms block the speaker
        // output; returns how long the speaker was open for B, and when it last was open before B.
        // sq: carrier squelch threshold (dB), -200 = fully open; bOn = false: no B, only noise.
        const double fs = 240000, off = 40000;
        auto keyUp = [&](int ta, int tb, double gap, bool bOn, float sq, unsigned seed, double& lastA, std::vector<double>* lv) {
            AudioOut ao; AnalogRx r(ao);
            r.setInputRate(240000); r.setOffset(off); r.setDemod(Demod::NFM, 12500); r.setSquelch(sq); r.setToneSquelch(1, ta);
            Voice v; LowVoice low; low.r.seed(seed + 50); Sig sa, sb; sa.tone = ta; sb.tone = tb;
            std::mt19937 rng(seed); std::normal_distribution<float> nd(0, 0.05f);
            std::vector<uint8_t> buf(2400);  // 5 ms
            const double tA = 3.0, tB = tA + gap, tE = tB + 2.0;
            double ph = 0, vs = 0, ls = 0, ss = 0, open = 0;
            lastA = 0;
            for (long i = 0, bi = 0; i < (long)(tE * fs); i++) {
                const double t = i / fs;
                const bool a = t < tA, b = bOn && t >= tB;
                if (i % 5 == 0) { vs = v.next(); ls = low.next(); ss = a ? sa.next() : (tb >= 0 ? sb.next() : 0); }
                ph += 2 * M_PI * (off + (a || b ? 2500 * 0.6 * vs + 0.5 * 500 * ls * (t > 1 ? 1 : 0) + 500 * ss : 0)) / fs;
                const float amp = a || b ? 0.5f : 0.f;
                buf[bi++] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (amp * std::cos(ph) + nd(rng))), 0, 255);
                buf[bi++] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (amp * std::sin(ph) + nd(rng))), 0, 255);
                if (bi == (long)buf.size()) {
                    size_t n0 = ao.L.size();
                    r.onSamples(buf.data(), bi); bi = 0;
                    double e = 0; for (size_t k = n0; k < ao.L.size(); k++) e += ao.L[k] * ao.L[k];
                    if (lv) lv->push_back(r.signalDb());
                    if (e > 0 && t < tB) lastA = t;
                    if (e > 0 && t >= tB) open += 0.005;
                }
            }
            return open;
        };
        // carrier squelch threshold: halfway between the carrier and the noise in dB
        std::vector<double> lv;
        double dummy;
        keyUp(8, -1, 1.0, false, -200, 1, dummy, &lv);
        double con = 0, coff = 0;
        for (size_t k = 100; k < 500; k++) con += lv[k];
        for (size_t k = 650; k < 750; k++) coff += lv[k];
        const float sq = (float)(con / 400 + coff / 100) / 2;
        auto stats = [](std::vector<double> v) { std::sort(v.begin(), v.end()); return std::array<double, 3>{v[v.size() / 2], v[v.size() * 9 / 10], v.back()}; };
        // with the carrier squelch set, and fully open (only the tone squelch; the receiver's default)
        for (float sqUse : {sq, -200.f}) {
            const bool open = sqUse < -100;
            double worst = 0, worstLong = 0;
            for (int ta : {0, 8}) for (int tb : {-1, ta + 1}) for (double gap : open ? std::vector<double>{0.1, 0.2, 0.5} : std::vector<double>{0.1, 0.2}) {
                std::vector<double> o;
                for (unsigned seed = 1; seed <= 6; seed++) o.push_back(keyUp(ta, tb, gap, true, sqUse, seed, dummy, nullptr));
                auto st = stats(o);
                (gap > 0.3 ? worstLong : worst) = std::max(gap > 0.3 ? worstLong : worst, st[2]);
                printf("   %s, A %.1f Hz, %.1f s Pause, B %s: B hörbar Median %.2f s, 90 %% %.2f s, max %.2f s\n", open ? "Rauschsperre offen " : "Rauschsperre gesetzt",
                       ToneSquelch::kTones[ta], gap, tb < 0 ? "ohne Ton    " : (ta == 0 ? "mit 69,3 Hz " : "mit 91,5 Hz "), st[0], st[1], st[2]);
            }
            // carrier squelch set: at most the window's tail (0.4 s), as before the hold; fully open
            // (noise without quieting ends the hold): 0.5 s, before the hold 0.4 s
            CHECK(worst <= (open ? 0.505 : 0.405), "%s: Funkgerät B nach 0,1/0,2 s Pause (ohne Ton, Nachbarton; 67,0 und 88,5 Hz): höchstens %.2f s hörbar (erlaubt %s s)",
                  open ? "Rauschsperre ganz offen" : "Rauschsperre gesetzt", worst, open ? "0,5" : "0,4");
            if (open) CHECK(worstLong < 0.05, "Rauschsperre ganz offen: Funkgerät B nach 0,5 s Pause nicht hörbar (%.2f s)", worstLong);
        }
        double lastA;
        double second = keyUp(8, -1, 0.4, true, sq, 3, lastA, nullptr);
        CHECK(lastA < 3.005 && second == 0, "Träger weg: Lautsprecher zu nach %.3f s (Träger aus bei 3,000 s), 0,4 s später Funkgerät ohne Ton: stumm (%.2f s)", lastA, second);
        // carrier squelch fully open: only the tone squelch; A ends, receiver noise
        std::vector<double> tail;
        for (int ta : {0, 31}) for (unsigned seed = 1; seed <= 6; seed++) { keyUp(ta, -1, 2.0, false, -200, seed, lastA, nullptr); tail.push_back(lastA - 3.0); }
        auto st = stats(tail);
        CHECK(st[2] <= 0.6, "Rauschsperre ganz offen, nur Rauschen nach dem Ende: Ton noch Median %.2f s, 90 %% %.2f s, max %.2f s", st[0], st[1], st[2]);
    }
    {
        // hum is no tone: a carrier with a pure sub-audible FM component of a few tens of Hz (mains
        // hum, 100 Hz; a train's 16.7 Hz harmonics 133.3 and 200 Hz). A CB survey (1.18.23) showed
        // 100.0 Hz and 136.5/199.5 Hz on such carriers; before the level gate these cases showed the
        // tone in every snapshot. A real tone of 100 Hz deviation and more is still found.
        // Narrow input (240 kS/s), carrier squelch open, the heard tone every 0.2 s for 20 s.
        const double fs = 240000, off = 40000;
        auto heard = [&](double levDb, std::vector<std::pair<double, double>> fm, double& share, int& which) {
            AudioOut ao; AnalogRx r(ao); r.setInputRate(240000); r.setOffset(off); r.setDemod(Demod::NFM, 12500); r.setSquelch(-200);
            std::mt19937 rng(1); std::normal_distribution<float> nd(0, 1.f); std::vector<uint8_t> buf(2 * 4800);
            const double amp = std::pow(10.0, levDb / 20) * std::sqrt(12500.0 / fs);
            double ph = 0; int snaps = 0, hit = 0; long bi = 0; which = -1;
            for (long i = 0; i < (long)(20 * fs); i++) {
                const double t = i / fs; double df = 0;
                for (auto& [f, d] : fm) df += d * std::sin(2 * M_PI * f * t);
                ph += 2 * M_PI * (off + df) / fs;
                buf[bi++] = (uint8_t)std::clamp((int)lrint(127.4 + 3 * (amp * std::cos(ph) + nd(rng))), 0, 255);
                buf[bi++] = (uint8_t)std::clamp((int)lrint(127.4 + 3 * (amp * std::sin(ph) + nd(rng))), 0, 255);
                if (bi == (long)buf.size()) {
                    r.onSamples(buf.data(), bi); bi = 0;
                    if ((i + 1) % 48000 == 0 && t > 1) { snaps++; if (r.heardCtcss() >= 0) { hit++; which = r.heardCtcss(); } }
                }
            }
            share = 100.0 * hit / snaps;
        };
        double h1, h2, h3, h4, real1, real2; int w;
        heard(20, {{100, 10}}, h1, w); heard(10, {{100, 30}}, h2, w); heard(20, {{100, 60}}, h3, w);
        heard(20, {{133.33, 60}, {200, 60}}, h4, w);
        heard(10, {{100, 150}}, real1, w); const bool right1 = w == 12;
        heard(10, {{254.1, 120}}, real2, w); const bool right2 = w == 49;
        CHECK(h1 == 0 && h2 == 0 && h3 == 0 && h4 == 0, "Brummen ist kein Ton: 100 Hz mit 10/30/60 Hz Hub, 133,3+200 Hz mit 60 Hz Hub: %.0f/%.0f/%.0f/%.0f %% der Momente mit Ton", h1, h2, h3, h4);
        CHECK(real1 > 90 && right1 && real2 > 90 && right2, "echter Ton ab 100 Hz Hub: 100,0 Hz mit 150 Hz %.0f %%, 254,1 Hz mit 120 Hz %.0f %%", real1, real2);
        // the limit itself: 90 Hz deviation is no tone, 110 Hz is one (low and high end of the tones,
        // strong carrier: the noise adds almost nothing)
        double b[4]; int wb[4];
        heard(20, {{67.0, 90}}, b[0], wb[0]); heard(20, {{67.0, 110}}, b[1], wb[1]);
        heard(20, {{254.1, 90}}, b[2], wb[2]); heard(20, {{254.1, 110}}, b[3], wb[3]);
        CHECK(b[0] == 0 && b[2] == 0 && b[1] > 90 && wb[1] == 0 && b[3] > 90 && wb[3] == 49,
              "Grenze 100 Hz Hub: 67,0 Hz mit 90/110 Hz %.0f/%.0f %%, 254,1 Hz mit 90/110 Hz %.0f/%.0f %%", b[0], b[1], b[2], b[3]);
    }
    {
        // the opening rule needs a carrier: a step that, like the one before, the receiver's noise
        // measurement did not see quieted (setQuiet(false)) does not count; one such step is a
        // fade. The detector alone, a pure 100.0 Hz tone of 500 Hz deviation (1.0 = 10 kHz, the
        // level gate of AnalogRx), quieting per 10 ms block.
        auto alone = [](int pattern) {  // 0 quiet all the time, 1 never, 2 not in one 0.1 s step of five
            ToneSquelch t; t.setMinTone(0.01f);
            int first = -1;
            for (int i = 0; i < 3 * 48000; i++) {
                if (i % 480 == 0) t.setQuiet(pattern == 0 || (pattern == 2 && (i / 4800) % 5 != 2));
                t.feed(0.05f * std::sin(2 * M_PI * 100.0 * i / 48000));
                if (first < 0 && t.ctcss() == 12) first = i;
            }
            return first < 0 ? -1.0 : first / 48000.0;
        };
        const double q0 = alone(0), q1 = alone(1), q2 = alone(2);
        CHECK(q0 > 0 && q0 < 0.6 && q1 < 0 && q2 > 0 && q2 < 0.8, "Öffnen nur mit Träger: Ton gefunden nach %.2f s mit Ruhe im Diskriminator, nie ohne (%s), mit einem Schritt ohne Ruhe in fünf nach %.2f s",
              q0, q1 < 0 ? "nie" : "gefunden", q2);

        // through AnalogRx (narrow input, 240 kS/s, carrier squelch open): what was heard belongs to
        // the station before a retune or start; until the new one is heard nothing is shown (a live
        // run showed 74.4 Hz in the first 0.6 s after a start, before samples came)
        const double fs = 240000, off = 40000;
        AudioOut ao; AnalogRx r(ao); r.setInputRate(240000); r.setOffset(off); r.setDemod(Demod::NFM, 12500); r.setSquelch(-200);
        std::mt19937 rng(5); std::normal_distribution<float> nd(0, 1.f);
        std::vector<uint8_t> buf(2 * 2400); double ph = 0; long bi = 0, n = 0;
        auto feed = [&](double secs, double levDb, double tone, double dev) {
            const double amp = levDb < -90 ? 0 : std::pow(10.0, levDb / 20) * std::sqrt(12500.0 / fs);
            for (long i = 0; i < (long)(secs * fs); i++, n++) {
                ph += 2 * M_PI * (off + dev * std::sin(2 * M_PI * tone * n / fs)) / fs;
                buf[bi++] = (uint8_t)std::clamp((int)lrint(127.4 + 3 * (amp * std::cos(ph) + nd(rng))), 0, 255);
                buf[bi++] = (uint8_t)std::clamp((int)lrint(127.4 + 3 * (amp * std::sin(ph) + nd(rng))), 0, 255);
                if (bi == (long)buf.size()) { r.onSamples(buf.data(), bi); bi = 0; }
            }
        };
        feed(2, 20, 74.4, 500);
        const int before = r.heardCtcss();
        r.setOffset(off);  // the app's analogTune on a start or retune
        const int afterTune = r.heardCtcss();
        feed(2, 20, 74.4, 500);
        r.setDemod(Demod::AM, 10000); r.setDemod(Demod::NFM, 12500);
        const int afterDemod = r.heardCtcss();
        CHECK(before == 3 && afterTune < 0 && afterDemod < 0, "nach Neustart/Umschalten kein alter Ton: vorher %.1f Hz, nach setOffset %d, nach AM und zurück zu NFM %d",
              before >= 0 ? ToneSquelch::kTones[before] : 0.f, afterTune, afterDemod);
        // receiver noise for a minute: no tone in any 0.2 s snapshot. Main's detector passes this
        // too (white noise never makes a line strong enough); it guards against the carrier rule
        // or the clearing above letting something through, the rule itself is checked by the
        // detector-alone case above (no quieting: never; main finds that tone)
        r.setOffset(off);
        int noisy = 0;
        for (int k = 0; k < 300; k++) { feed(0.2, -99, 0, 0); noisy += r.heardCtcss() >= 0; }
        CHECK(noisy == 0, "Rauschen 1 min: %d von 300 Momenten mit Ton", noisy);

        // real tones of 300/500/750 Hz deviation are still found: +4 dB (near the noise measurement's
        // limit: 4.3 dB quieting) and +6 dB, 20 s each, share of the 0.2 s snapshots with the right tone
        int toneIdx[] = {0, 12, 21, 49};
        double worst4 = 100, worst6 = 100;
        for (int ti : toneIdx) for (double dev : {300.0, 500.0, 750.0}) for (double lev : {4.0, 6.0}) {
            r.setOffset(off);
            int ok = 0, tot = 0;
            for (int k = 0; k < 100; k++) { feed(0.2, lev, ToneSquelch::kTones[ti], dev); if (k >= 5) { tot++; ok += r.heardCtcss() == ti; } }
            double share = 100.0 * ok / tot;
            if (lev > 5) worst6 = std::min(worst6, share);
            else if (dev > 400) worst4 = std::min(worst4, share);  // 300 Hz at +4 dB: the noise's limit, as before (254.1 Hz 0 %)
            printf("   %5.1f Hz, %3.0f Hz Hub, %+2.0f dB: %3.0f %%\n", ToneSquelch::kTones[ti], dev, lev, share);
        }
        CHECK(worst6 == 100 && worst4 >= 95, "echte Töne: 300-750 Hz Hub bei +6 dB mindestens %.0f %%, 500-750 Hz Hub bei +4 dB mindestens %.0f %% der Momente", worst6, worst4);
    }
    printf(fails ? "TONE TEST FAILED (%d)\n" : "tone: all checks passed\n", fails);
    return fails ? 1 : 0;
}
