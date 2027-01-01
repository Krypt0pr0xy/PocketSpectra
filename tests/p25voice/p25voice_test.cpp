// SPDX-License-Identifier: GPL-2.0-or-later
// P25 phase 1 voice: the standard's own test patterns and calls of a transmitter written here
// (matrix encoders, C4FM as the standard filters it) -> P25VoiceDecoder; the speech through mbelib.
#include "p25_voice.h"
#include "p25_ldus.h"
#include "p25.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
extern "C" {
#include "mbelib.h"
}
using Bits = std::vector<int>;
static int bad = 0;
static void check(bool ok, const std::string& s) { printf("   %s   %s\n", ok ? "OK" : "FEHLER", s.c_str()); bad += !ok; }

static Bits hexBits(const char* h) {
    Bits b;
    for (; *h; h++) { const int v = *h <= '9' ? *h - '0' : *h - 'A' + 10; for (int k = 3; k >= 0; k--) b.push_back(v >> k & 1); }
    return b;
}
static void put(Bits& b, uint64_t v, int n) { for (int k = n - 1; k >= 0; k--) b.push_back((int)(v >> k & 1)); }
// ---- encoders from the generator matrices' definition
static int mul(int a, int b) { int r = 0; for (int i = 0; i < 6; i++) { if (b >> i & 1) r ^= a; a <<= 1; if (a & 64) a ^= 0x43; } return r; }
static std::vector<int> rs(std::vector<int> d, int r) {
    std::vector<int> g{1};  // lowest power first: product of (x + 2^i)
    int a = 1;
    for (int i = 1; i <= r; i++) { a = mul(a, 2); std::vector<int> n(g.size() + 1); for (size_t j = 0; j < g.size(); j++) { n[j + 1] ^= g[j]; n[j] ^= mul(g[j], a); } g = n; }
    std::vector<int> m = d;
    m.resize(d.size() + (size_t)r);
    for (size_t i = 0; i < d.size(); i++) { const int c = m[i]; for (int j = 0; j <= r; j++) m[i + (size_t)j] ^= mul(c, g[(size_t)(r - j)]); }
    d.insert(d.end(), m.end() - r, m.end());
    return d;
}
static const int kG[12] = {06165, 03073, 07550, 03664, 01732, 06631, 03315, 01547, 06706, 05227, 04476, 04353};
static int golayPar(int d) { int p = 0; for (int i = 0; i < 12; i++) if (d >> (11 - i) & 1) p ^= kG[i]; return p; }
static int ham(int d) { static const int r[6] = {14, 13, 11, 7, 3, 12}; int p = 0; for (int i = 0; i < 6; i++) if (d >> (5 - i) & 1) p ^= r[i]; return d << 4 | p; }
static std::vector<int> hexbits(const Bits& b) { std::vector<int> h; for (size_t i = 0; i < b.size(); i += 6) { int v = 0; for (int k = 0; k < 6; k++) v = v << 1 | b[i + (size_t)k]; h.push_back(v); } return h; }
static Bits status(const Bits& b) { Bits o; for (size_t i = 0; i < b.size(); i++) { o.push_back(b[i]); if (i % 70 == 69) { o.push_back(1); o.push_back(0); } } return o; }
static Bits head(int nac, int duid) { Bits b; put(b, 0x5575F5FF77FFULL, 48); put(b, P25Decoder::nidEncode(nac, duid), 63); b.push_back(duid == 5 || duid == 10); return b; }
static Bits lc(int lcf, int svc, int dst, int src) { Bits b; put(b, (uint64_t)lcf, 8); put(b, 0, 8); put(b, (uint64_t)svc, 8); put(b, (uint64_t)dst, 24); put(b, (uint64_t)src, 24); return b; }
static Bits hdu(int nac, int alg, int key, int tg) {
    Bits i; put(i, 0x123456789ULL, 72 - 8); put(i, 0x5A, 8); put(i, 0, 8); put(i, (uint64_t)alg, 8); put(i, (uint64_t)key, 16); put(i, (uint64_t)tg, 16);
    Bits b = head(nac, 0);
    for (int h : rs(hexbits(i), 16)) put(b, (uint64_t)(h << 12 | golayPar(h)), 18);
    put(b, 0, 10);
    return status(b);
}
static Bits tdulc(int nac, const Bits& l) {
    Bits b = head(nac, 15);
    auto h = rs(hexbits(l), 12);
    for (size_t i = 0; i < 24; i += 2) { const int d = h[i] << 6 | h[i + 1]; put(b, (uint64_t)(d << 12 | golayPar(d)), 24); }
    put(b, 0, 20);
    return status(b);
}
static Bits tdu(int nac) { Bits b = head(nac, 3); put(b, 0, 28); return status(b); }
// one LDU: the speech of the printed tone pattern, own NAC and signalling
static Bits ldu(int nac, bool one, const Bits& info) {
    const Bits t = hexBits(one ? kTone1 : kTone2);
    Bits p;
    for (size_t i = 0; i < t.size(); i++) if (i % 72 < 70) p.push_back(t[i]);
    const Bits h = head(nac, one ? 5 : 10);
    std::copy(h.begin(), h.end(), p.begin());
    auto w = rs(hexbits(info), one ? 12 : 8);
    for (int i = 0; i < 24; i++) { Bits x; put(x, (uint64_t)ham(w[(size_t)i]), 10); std::copy(x.begin(), x.end(), p.begin() + 400 + 184 * (i / 4) + 10 * (i % 4)); }
    return status(p);
}
static Bits es(int alg, int key) { Bits b; put(b, 0, 64); put(b, alg == 0x80 ? 0 : 0x77, 8); put(b, (uint64_t)alg, 8); put(b, (uint64_t)key, 16); return b; }
static void add(Bits& a, const Bits& b) { a.insert(a.end(), b.begin(), b.end()); }

// ---- C4FM: raised cosine (1920..2880 Hz) x (pi f/4800)/sin(pi f/4800); output 1.0 = 10 kHz.
// clock: ppm, dc: carrier offset, noise: rms of white noise on the discriminator
static std::vector<float> modulate(const Bits& b, double ppm = 0, double dc = 0, double noise = 0, unsigned seed = 1, int lead = 2400) {
    static std::vector<double> pulse;  // 1/40 symbol steps, +-8 symbols
    if (pulse.empty())
        for (int i = -320; i <= 320; i++) {
            double s = 0;
            for (int f = 5; f < 2880; f += 10) {
                const double h = f < 1920 ? 1 : 0.5 + 0.5 * std::cos(M_PI * (f - 1920) / 960), x = M_PI * f / 4800;
                s += h * x / std::sin(x) * std::cos(2 * M_PI * f * i / 40 / 4800) * 10 * 2 / 4800;
            }
            pulse.push_back(s);
        }
    std::mt19937 g(seed);
    std::normal_distribution<float> N(0, 1);
    const int n = (int)b.size() / 2;
    std::vector<float> o((size_t)(lead + n * 10 + 7200));
    for (size_t i = 0; i < o.size(); i++) {
        const double t = ((double)i - lead) / 10 * (1 + ppm * 1e-6);
        double v = 0;
        for (int k = std::max(0, (int)t - 7); k <= std::min(n - 1, (int)t + 7); k++) {
            const double a = b[(size_t)(2 * k)] ? -1 : 1, s = a * (b[(size_t)(2 * k + 1)] ? 3 : 1), u = (t - k) * 40 + 320;
            if (u < 0 || u >= 640) continue;
            const int j = (int)u;
            v += s * (pulse[(size_t)j] * (1 - (u - j)) + pulse[(size_t)j + 1] * (u - j));
        }
        o[i] = (float)(0.06 * v + dc + noise * N(g));
    }
    return o;
}
struct Got { std::vector<P25VoiceDecoder::Event> ev; std::vector<std::vector<char>> v; int firsts = 0; int64_t syncs = 0; float dc = 0; };
static Got run(const std::vector<float>& x) {
    P25VoiceDecoder d;
    Got g;
    d.setVoiceSink([&](const char f[8][23], bool first) { g.v.emplace_back(&f[0][0], &f[0][0] + 184); g.firsts += first; });
    d.reset();
    for (size_t i = 0; i < x.size(); i += 777) d.feed(x.data() + i, std::min<size_t>(777, x.size() - i));
    g.ev = d.poll(); g.syncs = d.syncs(); g.dc = d.syncDc();
    return g;
}
// mbelib: words after error correction and descrambling; returns the errors corrected
static int words(const std::vector<char>& v, unsigned u[8]) {
    char f[8][23], d[88];
    memcpy(f, v.data(), 184);
    int e = mbe_eccImbe7200x4400C0(f);
    mbe_demodulateImbe7200x4400Data(f);
    e += mbe_eccImbe7200x4400Data(f, d);
    static const int len[8] = {12, 12, 12, 12, 11, 11, 11, 7};
    for (int w = 0, p = 0; w < 8; w++) { u[w] = 0; for (int k = 0; k < len[w]; k++) u[w] = u[w] << 1 | (unsigned)d[p++]; }
    return e;
}
static std::string kinds(const Got& g) { std::string s; for (auto& e : g.ev) s += e.kind == 0 ? 'S' : e.kind == 1 ? 'U' : 'E'; return s; }

int main() {
    char b[300];
    unsigned u[8];
    {   // the printed patterns
        Bits t;
        for (int i = 0; i < 6; i++) { add(t, hexBits(kTone1)); add(t, hexBits(kTone2)); }
        Got g = run(modulate(t));
        bool same = g.v.size() == 12 * 9 - 16;  // joined without a header: silent until the first encryption sync
        int errs = 0;
        static const unsigned want[7] = {0x09B, 0x088, 0x0CC, 0x621, 0x7B4, 0x02A, 0x04C};
        for (auto& v : g.v) { errs += words(v, u); for (int k = 0; k < 7; k++) same = same && u[k] == want[k]; }
        const auto e = g.ev.empty() ? P25VoiceDecoder::Event() : g.ev.back();
        snprintf(b, sizeof b, "Normton der TIA: %zu Sprachrahmen, Bitfehler %d, NAC %03X, Gruppe %u, von %u, Alg %02X, %s", g.v.size(), errs, e.nac, e.dst, e.src, e.algorithm, kinds(g).c_str());
        check(same && errs == 0 && e.nac == 0x293 && e.group && e.dst == 1 && e.src == 1 && e.algorithm == 0x80 && g.syncs == 12, b);
        // through the codec: a tone of 1011 Hz
        mbe_parms c, p, n;
        mbe_initMbeParms(&c, &p, &n);
        std::vector<float> a;
        for (auto& v : g.v) {
            char f[8][23], d[88], es[64];
            float s[160];
            int e1, e2;
            memcpy(f, v.data(), 184);
            mbe_processImbe7200x4400Framef(s, &e1, &e2, es, f, d, &c, &p, &n, 3);
            a.insert(a.end(), s, s + 160);
        }
        double best = 0, all = 0; int at = 0;
        for (int f = 100; f < 3900; f += 5) { double re = 0, im = 0; for (size_t i = 1600; i < a.size(); i++) { re += a[i] * std::cos(2 * M_PI * f * (double)i / 8000); im += a[i] * std::sin(2 * M_PI * f * (double)i / 8000); } const double q = re * re + im * im; all += q; if (q > best) { best = q; at = f; } }
       
        snprintf(b, sizeof b, "Normton durch den Sprachcodec: stärkster Ton %d Hz (soll 1011)", at);
        check(std::abs(at - 1011) <= 25, b);
        Bits q;
        for (int i = 0; i < 3; i++) { add(q, hexBits(kNoise1)); add(q, hexBits(kNoise2)); }
        g = run(modulate(q));
        errs = 0; for (auto& v : g.v) errs += words(v, u);
        snprintf(b, sizeof b, "Stoermuster der TIA (NAC 8A2): %zu Rahmen, Bitfehler %d, %s", g.v.size(), errs, kinds(g).c_str());
        check(g.v.size() == 38 && errs == 0 && g.ev[0].nac == 0x8A2, b);
    }
    auto call = [](int nac, int alg, int lcf, int dst, int src, int svc, bool header, int pairs, int end) {
        Bits t;
        if (header) add(t, hdu(nac, alg, alg == 0x80 ? 0 : 0x1234, lcf == 0 ? dst : 0));
        for (int i = 0; i < pairs; i++) { add(t, ldu(nac, true, lc(lcf, svc, dst, src))); add(t, ldu(nac, false, es(alg, alg == 0x80 ? 0 : 0x1234))); }
        if (end == 15) add(t, tdulc(nac, lc(lcf, svc, dst, src)));
        if (end == 3) add(t, tdu(nac));
        return t;
    };
    {
        Got g = run(modulate(call(0x123, 0x80, 0, 4711, 2620001, 0x84, true, 3, 3), 30, 0.05));
        auto e = g.ev.back();
        snprintf(b, sizeof b, "Gruppenruf mit Kopf, 30 ppm, 500 Hz daneben: %zu Rahmen, %u -> %u, Notruf %d, DC %.3f, %s", g.v.size(), e.src, e.dst, e.emergency, g.dc, kinds(g).c_str());
        check(g.v.size() == 54 && g.firsts == 1 && e.dst == 4711 && e.src == 2620001 && e.emergency && e.kind == 2 && std::fabs(g.dc - 0.05) < 0.005, b);
        g = run(modulate(call(0x123, 0x80, 3, 1234567, 7654321, 4, true, 2, 15), -30));
        e = g.ev.back();
        check(g.v.size() == 36 && !e.group && e.dst == 1234567 && e.src == 7654321 && !e.emergency && e.kind == 2, "Einzelruf, Ende mit Link Control: " + kinds(g));
        g = run(modulate(tdulc(5, lc(0, 0, 1, 1))));
        check(g.ev.empty() && g.v.empty(), "Endzeichen allein: kein Gespraech");
        for (bool h : {true, false}) {
            g = run(modulate(call(0x123, 0x84, 0, 9, 8, 0x40, h, 3, 3)));
            e = g.ev.back();
            check(g.v.empty() && e.encrypted && e.algorithm == 0x84 && e.key == 0x1234 && e.dst == 9, std::string("verschluesselt: stumm und angezeigt, ") + (h ? "mit" : "ohne") + " Kopf: " + kinds(g));
        }
        Bits two = call(0x123, 0x80, 0, 1, 2, 0, true, 1, 3);
        add(two, call(0x123, 0x80, 0, 3, 4, 0, true, 1, 3));
        g = run(modulate(two));
        check(g.firsts == 2 && g.v.size() == 36 && g.ev.back().dst == 3, "zwei Gespraeche: " + kinds(g));
        g = run(modulate(call(0x123, 0x80, 0, 1, 2, 0, true, 2, 0)));  // carrier drops
        check(g.ev.back().kind != 2, "Ende ohne Endzeichen: zunaechst noch offen, " + kinds(g));
        auto x = modulate(call(0x123, 0x80, 0, 1, 2, 0, true, 2, 0)); x.resize(x.size() + 48000);
        g = run(x);
        check(g.ev.back().kind == 2 && g.v.size() == 36, "Ende ohne Endzeichen: nach der Wartezeit zu");
        // a fade over the sync and NID of one LDU: its speech is read all the same
        x = modulate(call(0x123, 0x80, 0, 1, 2, 0, true, 3, 3), 0, 0, 0.02);
        const size_t at = 2400 + (396 + 864 * 2) * 10;
        for (size_t i = at + 240; i < at + 600; i++) x[i] = (float)std::sin((double)i * i) * 0.2f;
        g = run(x);
        check(g.v.size() == 54, "NID eines Rahmens gestoert: " + std::to_string(g.v.size()) + " von 54 Rahmen");
    }
    {   // retune and noise, other signals
        P25VoiceDecoder d;
        d.reset();
        auto x = modulate(call(0x123, 0x80, 0, 1, 2, 0, true, 2, 3));
        d.retuned(145000000);
        d.feed(x.data(), 12000);
        d.retuned(145002000);
        const bool still = d.poll().back().kind != 2;
        d.retuned(145100000);
        auto e = d.poll();
        check(still && e.size() == 1 && e[0].kind == 2, "Abstimmen: Feinabstimmung haelt, anderer Kanal beendet das Gespraech");
        std::mt19937 g(5);
        std::normal_distribution<float> N(0, 0.3f);
        std::vector<float> z(48000 * 60);
        for (auto& v : z) v = N(g);
        Got r = run(z);
        Bits rnd;
        for (int i = 0; i < 4800 * 2 * 20; i++) rnd.push_back((int)(g() & 1));
        Got q = run(modulate(rnd));
        check(r.ev.empty() && q.ev.empty() && r.syncs == 0 && q.syncs == 0, "Rauschen (1 min) und zufaellige 4FSK (20 s): nichts");
        std::vector<float> nan(20000, NAN);
        run(nan);
    }
    {   // Reed-Solomon to its limit, and beyond it
        std::mt19937 g(3);
        bool ok = true; int wrong = 0;
        static const int nk[3][2] = {{24, 12}, {24, 8}, {36, 16}};
        for (auto& c : nk)
            for (int t = 0; t < 3000; t++) {
                std::vector<int> d;
                for (int i = 0; i < c[0] - c[1]; i++) d.push_back((int)(g() & 63));
                const auto w = rs(d, c[1]);
                uint8_t r[36];
                for (int i = 0; i < c[0]; i++) r[i] = (uint8_t)w[(size_t)i];
                const int e = t % (c[1] / 2 + 3);
                std::vector<int> pos;
                while ((int)pos.size() < e) { const int p = (int)(g() % (unsigned)c[0]); if (std::find(pos.begin(), pos.end(), p) == pos.end()) { pos.push_back(p); r[p] ^= (uint8_t)(1 + g() % 63); } }
                const int n = P25VoiceDecoder::rsDecode(r, c[0], c[1]);
                bool eq = true;
                for (int i = 0; i < c[0]; i++) eq = eq && r[i] == w[(size_t)i];
                if (e <= c[1] / 2) ok = ok && n == e && eq; else wrong += n >= 0;
            }
        check(ok && wrong < 15, "Reed-Solomon: bis zur Grenze korrigiert, darueber abgelehnt (falsch angenommen " + std::to_string(wrong) + ")");
    }
    printf("   Rauschen am Diskriminator (Symbolstufe 0,06): Bitfehler der Sprache, Rahmen von 180, IDs\n");
    for (double n : {0.05, 0.08, 0.10, 0.12, 0.14}) {
        Got g = run(modulate(call(0x123, 0x80, 0, 4711, 99, 0, true, 10, 3), 10, 0, n, 7));
        int e = 0;
        for (auto& v : g.v) e += words(v, u);
        const bool ids = !g.ev.empty() && std::any_of(g.ev.begin(), g.ev.end(), [](auto& x) { return x.dst == 4711 && x.src == 99; });
        snprintf(b, sizeof b, "%.2f: %.1f je Rahmen (%.1f %%), %zu Rahmen, IDs %s, %s", n, (double)e / std::max<size_t>(1, g.v.size()), 100.0 * e / 144 / (double)std::max<size_t>(1, g.v.size()), g.v.size(), ids ? "ja" : "nein", kinds(g).c_str());
        if (n <= 0.10) check(g.v.size() == 180 && ids, b); else printf("        %s\n", b);
    }
    printf("   %s\n", bad ? "P25-Sprache FEHLER" : "P25-Sprache OK");
    return bad != 0;
}
