// Tone squelch (tone_squelch.h): CTCSS tones and DCS codes in front of "speech" (harmonics
// 300-3000 Hz under a syllable envelope, as radios filter the voice above 300 Hz when signalling)
// and noise. First the detector alone on a discriminator-like signal (every tone incl. the
// closest neighbours, DCS normal/inverted, false alarms on speech, noise and the other kind),
// then the whole NFM path through AnalogRx: audio only with the right tone/code, the tone itself
// removed from the speaker signal.
#include "analog_rx.h"
#include <cstdio>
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
    rx(-1, 0, 0, 0, 0.05, rms, part, ht, hd);
    CHECK(rms > 0.05 && ht < 0 && hd == 0, "Squelch-Typ Rauschen: Ton offen (%.3f), nichts gehört", rms);
    rx(8, 0, 1, 8, 0.25, rms, part, ht, hd);
    CHECK(rms > 0.05 && ht == 8, "CTCSS bei schwachem Signal (Rauschen 0,25): offen (%.3f)", rms);
    printf(fails ? "TONE TEST FAILED (%d)\n" : "tone: all checks passed\n", fails);
    return fails ? 1 : 0;
}
