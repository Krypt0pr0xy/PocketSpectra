// RS41 host test: own radiosonde transmitter (status + GPS blocks with CRC, Reed-Solomon parity,
// XOR scrambling, LSB first, GFSK 4800 Bd BT 0.5, +-2.4 kHz) at 1.92 MS/s -> AnalogRx NFM ->
// Rs41Decoder. Checks serial, frame numbers, position, height and climb rate, with noise and a
// frequency offset. Reed-Solomon: two frames published with the decoder of rs1729/RS (the parity
// a real sonde sent), byte errors and bursts put into frames, and a noise sweep with and without
// the correction. The encoder here is the test's own (division by the generator polynomial) and
// shares no code with the decoder.
#include "analog_rx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

// Frames as received from real sondes, descrambled: github.com/rs1729/RS, ecc/ecc-rs_vaisala.c
// (320 bytes, serial K1930293, frame 5910; 518 bytes with extra data, serial K4020244, frame 5014)
static const char* kPublished320 =
    "8635f44093df1a602c87e0fa0521e8943d9cef4c7a67393f6d39fb546461f2111b6447ab79a746c80350cda5344157f8"
    "c0c12234f46902220f792816174b313933303239331a00000300000a00002f0007322ce53e31991abf12dada3eb68468"
    "c16755d51c7a2a15310216060245f302000d08a31607821e08bb210219060243f3020000000000000000000000000000"
    "00220d7c1e0807d03cdc071fd81ddb19d70a8d0eb602b60cb518d40692ff00ff00ff001c277d59b8d83301ff0f881f0f"
    "38f4fe18b283038735ff000000003eb8ff4947201e6e3aff55415f13fc6e005440440cf100009e9f7406f85800832b63"
    "1719d70010bebc172a8b00000000000000000000000000000000000000000000a48b7b15366181193ef05d07e1245b1b"
    "e0f721f801f60804107b0b76110000000000000000000000000000000000ecc7";
static const char* kPublished518 =
    "8635f44093df1a608f9b1025bf8ec9e28ad68413c31788307e9881c5cb2f37f754fa49b711c5c39977ed8fbf22377b3e"
    "5e1cee59bc644b19f0792896134b343032303234341c00000100000c00007a0007320f00000000008920bac200000000"
    "00000092697a2ae9030226fd015de502363208522a075f330874040228fd015de5020000000000000000000000000000"
    "00e7917c1e4d0750f1921703fb01f8068d1fd811f70bd604d50afa17f913d90c8b20f9a16a7d5921103501ff44000000"
    "6c1f00cd977e059ab7009566fd191d1affd82fbf143fb8ff5277180991faff9ca1d10d441b01927bf211dd190190999f"
    "0553a1ff9120b10c3847ff06eeee0e571301a2c0891c000000cddd1a0882d10011167b153c154217941930005fc50b1e"
    "b9fde107d2050902115a537ea6ed343030313030303120313037393020202033312e3720303637352030333439203037"
    "303020313238363620363030352031333933312036303134203134303832203538383020373831342038303237203130"
    "303920393039203935363135363220393530383932322034323838333931363338203239333538363620353934323820"
    "3335323439203636393920333738332034363837203637303120363930312037393939049a762d000000000000000000"
    "000000000000000000000000000000000000000000000000000000000000000000000000f35a";

static std::vector<uint8_t> unhex(const char* s) {
    std::vector<uint8_t> v;
    unsigned b;
    for (; s[0] && s[1] && sscanf(s, "%2x", &b) == 1; s += 2) v.push_back((uint8_t)b);
    return v;
}

// --- Reed-Solomon encoder RS(255,231), GF(2^8) polynomial 0x11D, roots a^0..a^23 ---
static uint8_t gmul(uint8_t a, uint8_t b) {  // shift and add, no tables
    uint8_t r = 0;
    for (; b; b >>= 1) {
        if (b & 1) r ^= a;
        a = (uint8_t)((a << 1) ^ ((a & 0x80) ? 0x1D : 0));
    }
    return r;
}
// parity = remainder of msg(x) x^24 by g(x); msg[i] is the coefficient of x^(24+i)
static void rsParity(const uint8_t* msg, uint8_t* par) {
    uint8_t g[25] = {1}, root = 1;  // g(x) = (x - a^0) ... (x - a^23)
    for (int k = 0; k < 24; k++, root = gmul(root, 2))
        for (int i = k + 1; i >= 0; i--) g[i] = (uint8_t)((i ? g[i - 1] : 0) ^ gmul(g[i], root));
    memset(par, 0, 24);
    for (int i = 230; i >= 0; i--) {
        uint8_t fb = msg[i] ^ par[23];
        for (int k = 23; k > 0; k--) par[k] = par[k - 1] ^ gmul(fb, g[k]);
        par[0] = gmul(fb, g[0]);
    }
}
// writes the 48 parity bytes of a descrambled frame (320 or 518 bytes)
static void addParity(std::vector<uint8_t>& f) {
    for (int w = 0; w < 2; w++) {
        uint8_t msg[231] = {0};
        for (size_t i = 0; 56 + 2 * i + w < f.size(); i++) msg[i] = f[56 + 2 * i + w];
        rsParity(msg, &f[8 + 24 * w]);
    }
}
static void scramble(std::vector<uint8_t>& f) { for (size_t i = 0; i < f.size(); i++) f[i] ^= Rs41Decoder::kMask[i % 64]; }

static void put16(uint8_t* p, int v) { p[0] = v & 255; p[1] = (v >> 8) & 255; }
static void put32(uint8_t* p, int32_t v) { for (int i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 255; }

static size_t block(uint8_t* f, size_t pos, uint8_t id, const uint8_t* d, int len) {
    f[pos] = id;
    f[pos + 1] = (uint8_t)len;
    memcpy(f + pos + 2, d, len);
    put16(f + pos + 2 + len, Rs41Decoder::crc16(d, len));
    return pos + 2 + len + 2;
}

// one frame of 320 or 518 bytes, scrambled as sent
static std::vector<uint8_t> frame(int fn, double lat, double lon, double alt, double vE, double vN, double vU, size_t size = 320) {
    std::vector<uint8_t> f(size, 0);
    for (int i = 0; i < 8; i++) f[i] = Rs41Decoder::kHeader[i] ^ Rs41Decoder::kMask[i];
    f[56] = size == 320 ? 0x0F : 0xF0;
    uint8_t st[40] = {0};
    put16(st, fn);
    memcpy(st + 2, "T1234567", 8);
    st[10] = 29;
    size_t pos = block(f.data(), 57, 0x79, st, 40);
    const double a = 6378137.0, e2 = 6.69437999014e-3;
    double la = lat * M_PI / 180, lo = lon * M_PI / 180, n = a / sqrt(1 - e2 * sin(la) * sin(la));
    double x = (n + alt) * cos(la) * cos(lo), y = (n + alt) * cos(la) * sin(lo), z = (n * (1 - e2) + alt) * sin(la);
    double vx = -sin(lo) * vE - sin(la) * cos(lo) * vN + cos(la) * cos(lo) * vU;
    double vy = cos(lo) * vE - sin(la) * sin(lo) * vN + cos(la) * sin(lo) * vU;
    double vz = cos(la) * vN + sin(la) * vU;
    uint8_t gp[21] = {0};
    put32(gp, lrint(x * 100)); put32(gp + 4, lrint(y * 100)); put32(gp + 8, lrint(z * 100));
    put16(gp + 12, lrint(vx * 100)); put16(gp + 14, lrint(vy * 100)); put16(gp + 16, lrint(vz * 100));
    gp[18] = 9;
    pos = block(f.data(), pos, 0x7B, gp, 21);
    // the rest: extra data blocks with a pattern (long frame), then one empty block
    uint8_t fill[200];
    for (int i = 0; i < 200; i++) fill[i] = (uint8_t)(i * 7 + fn);
    while (size - pos - 4 > 200) pos = block(f.data(), pos, 0x7E, fill, 90);
    memset(fill, 0, sizeof fill);
    block(f.data(), pos, 0x76, fill, (int)(size - pos - 4));
    addParity(f);
    scramble(f);
    return f;
}

// the test flight: frame k of the series
static std::vector<uint8_t> flight(int k, size_t size = 320) { return frame(1000 + k, 48.1 + 0.001 * k, 11.5, 12000 + 5 * k, 3, -4, 5, size); }
// a reported frame carries only values of the test flight (a frame without position is allowed)
static bool truth(const Rs41Decoder::Frame& f) {
    int k = f.frame - 1000;
    if (f.serial != "T1234567" || k < 0 || k >= 1000 || std::fabs(f.batteryV - 2.9f) > 0.01f) return false;
    if (!f.hasPos) return true;
    return f.sats == 9 && std::fabs(f.lat - (48.1 + 0.001 * k)) < 1e-5 && std::fabs(f.lon - 11.5) < 1e-5 &&
           std::fabs(f.alt - (12000 + 5 * k)) < 0.5 && std::fabs(f.vU - 5) < 0.05 && std::fabs(f.vE - 3) < 0.05 && std::fabs(f.vN + 4) < 0.05;
}

// --- frames straight into the decoder: ideal discriminator samples, 10 per bit ---
static void feedFrame(Rs41Decoder& d, const std::vector<uint8_t>& f) {
    std::vector<float> x;
    auto put = [&](int b) { x.insert(x.end(), 10, b ? 1.f : -1.f); };
    for (int i = 0; i < 320; i++) put(i & 1);  // preamble
    for (uint8_t b : f) for (int i = 0; i < 8; i++) put((b >> i) & 1);
    for (int i = 0; i < 1700; i++) put(1);  // idle carrier, longer than the rest of a long frame
    d.feed(x.data(), x.size());
}

static std::mt19937 rng(7);
static int rnd(int n) { return (int)(rng() % (uint32_t)n); }
// n wrong bytes in codeword w of a 320- or 518-byte frame (parity or message, each byte once)
static void hitCodeword(std::vector<uint8_t>& f, int w, int n) {
    int msg = (int)(f.size() - 56) / 2;
    std::vector<int> at(24 + msg);
    for (int i = 0; i < 24 + msg; i++) at[i] = i < 24 ? 8 + 24 * w + i : 56 + 2 * (i - 24) + w;
    std::shuffle(at.begin(), at.end(), rng);
    for (int i = 0; i < n; i++) f[at[i]] ^= (uint8_t)(1 + rnd(255));
}
static void burst(std::vector<uint8_t>& f, int from, int len) { for (int i = 0; i < len; i++) f[from + i] ^= (uint8_t)(1 + rnd(255)); }

struct Tally { int sent = 0, reported = 0, withPos = 0, wrong = 0; long corrected = 0, bytes = 0, uncorrectable = 0, syncs = 0; float afc = 0; };
// sends `trials` frames, each damaged by `damage`, and counts what the decoder reports
template <class F> static Tally trial(int trials, bool correction, size_t size, F damage) {
    Rs41Decoder d;
    d.setCorrection(correction);
    Tally t;
    for (int i = 0; i < trials; i++) {
        auto f = flight(i, size);
        damage(f);
        feedFrame(d, f);
        t.sent++;
        for (auto& r : d.poll()) { t.reported++; t.withPos += r.hasPos; t.wrong += !truth(r) || r.frame != 1000 + i; }
    }
    t.corrected = d.framesCorrected(); t.bytes = d.bytesCorrected(); t.uncorrectable = d.framesUncorrectable();
    return t;
}

static void reedSolomonChecks() {
    // 1. frames of real sondes: the parity they sent is a codeword in our layout, our encoder gives the same bytes
    struct { const char* hex; size_t size; const char* serial; int frame; } pub[] = {
        {kPublished320, 320, "K1930293", 5910}, {kPublished518, 518, "K4020244", 5014}};
    for (auto& p : pub) {
        auto f = unhex(p.hex);
        bool ok = f.size() == p.size;
        int syn = 0, msg = ok ? (int)(f.size() - 56) / 2 : 0;
        for (int w = 0; ok && w < 2; w++) {
            uint8_t cw[255] = {0};
            memcpy(cw, &f[8 + 24 * w], 24);
            for (int i = 0; i < msg; i++) cw[24 + i] = f[56 + 2 * i + w];
            syn += Rs41Decoder::rsCorrect(cw, 24 + msg) != 0;
        }
        auto own = f;
        if (ok) { memset(&own[8], 0, 48); addParity(own); }
        // through the decoder: clean, and with 12 wrong bytes in each codeword
        Rs41Decoder d;
        std::vector<Rs41Decoder::Frame> got;
        for (int pass = 0; ok && pass < 2; pass++) {
            auto s = f;
            if (pass) { hitCodeword(s, 0, 12); hitCodeword(s, 1, 12); }
            scramble(s);
            feedFrame(d, s);
            for (auto& r : d.poll()) got.push_back(r);
        }
        ok &= syn == 0 && own == f && got.size() == 2 && d.framesCorrected() == 1 && d.bytesCorrected() == 24;
        for (auto& r : got) ok &= r.serial == p.serial && r.frame == p.frame && r.hasPos == got[0].hasPos && r.lat == got[0].lat && r.alt == got[0].alt;
        CHECK(ok, "veröffentlichter Rahmen %zu Byte: Parität der Sonde %s, eigener Encoder %s, dekodiert %zu von 2 (Serie %s, Rahmen %d%s), mit 2x12 Fehlern korrigiert %ld Byte",
              p.size, syn ? "passt nicht" : "gültig", own == f ? "gleich" : "anders", got.size(), got.empty() ? "-" : got[0].serial.c_str(),
              got.empty() ? -1 : got[0].frame, !got.empty() && got[0].hasPos ? ", Position" : "", d.bytesCorrected());
    }

    // 2. 1..12 wrong bytes in each codeword: every frame complete; without the correction for comparison
    {
        Tally on, off;
        bool ok = true;
        for (int e = 1; e <= 12; e++) {
            auto dmg = [e](std::vector<uint8_t>& f) { hitCodeword(f, 0, e); hitCodeword(f, 1, e); };
            Tally a = trial(50, true, 320, dmg), b = trial(50, false, 320, dmg);
            ok &= a.withPos == 50 && a.reported == 50 && a.wrong == 0 && a.corrected == 50 && a.bytes == 100 * e && a.uncorrectable == 0 && b.wrong == 0;
            on.withPos += a.withPos; on.sent += a.sent; on.bytes += a.bytes; off.withPos += b.withPos; off.reported += b.reported;
        }
        CHECK(ok, "1-12 Fehler je Codewort: %d von %d Rahmen vollständig, %ld Byte korrigiert (ohne Korrektur: %d vollständig, %d teilweise)",
              on.withPos, on.sent, on.bytes, off.withPos, off.reported - off.withPos);
        Tally x = trial(50, true, 518, [](std::vector<uint8_t>& f) { hitCodeword(f, 0, 12); hitCodeword(f, 1, 12); });
        CHECK(x.withPos == 50 && x.wrong == 0 && x.bytes == 1200, "langer Rahmen (518 Byte), 12 Fehler je Codewort: %d von %d vollständig, %ld Byte korrigiert", x.withPos, x.sent, x.bytes);
    }

    // 3. 13..40 wrong bytes in each codeword: nothing is corrected into a wrong frame; what is reported are blocks left intact
    {
        Tally sum;
        for (int e = 13; e <= 40; e++) {
            Tally a = trial(100, true, 320, [e](std::vector<uint8_t>& f) { hitCodeword(f, 0, e); hitCodeword(f, 1, e); });
            sum.sent += a.sent; sum.reported += a.reported; sum.withPos += a.withPos; sum.wrong += a.wrong; sum.corrected += a.corrected; sum.uncorrectable += a.uncorrectable;
        }
        CHECK(sum.wrong == 0 && sum.corrected == 0 && sum.uncorrectable == sum.sent,
              "13-40 Fehler je Codewort: %d Rahmen, %ld als nicht korrigierbar erkannt, %d falsche Werte gemeldet (%d mit heilem Statusblock gemeldet, %d davon mit Position)",
              sum.sent, sum.uncorrectable, sum.wrong, sum.reported, sum.withPos);
        // one codeword beyond repair, the other with 12 errors: still no wrong values
        Tally h = trial(300, true, 320, [](std::vector<uint8_t>& f) { hitCodeword(f, 0, 12); hitCodeword(f, 1, 13 + rnd(20)); });
        CHECK(h.wrong == 0 && h.uncorrectable == 300, "ein Codewort mit 12, das andere mit 13-32 Fehlern: %d Rahmen, %d falsche Werte, %d gemeldet", h.sent, h.wrong, h.reported);
    }

    // 4. bursts: the message bytes alternate between the codewords (24 bytes in a row = 12 + 12),
    //    the parity bytes do not (12 in a row)
    {
        bool ok = true;
        int n = 0, full = 0, fullOff = 0;
        for (int len = 2; len <= 24; len += 2) {
            auto dmg = [len](std::vector<uint8_t>& f) { burst(f, 56 + rnd(320 - 56 - len + 1), len); };
            Tally a = trial(50, true, 320, dmg), b = trial(50, false, 320, dmg);
            ok &= a.withPos == 50 && a.wrong == 0 && a.bytes == 50 * len;
            n += a.sent; full += a.withPos; fullOff += b.withPos;
        }
        CHECK(ok, "Bündelfehler 2-24 Byte in den Daten: %d von %d Rahmen vollständig (ohne Korrektur %d)", full, n, fullOff);
        Tally p = trial(100, true, 320, [](std::vector<uint8_t>& f) { int len = 1 + rnd(12); burst(f, 8 + rnd(48 - len + 1), len); });
        // a burst over the border of the two parity parts stays within 12 per codeword
        CHECK(p.withPos == 100 && p.wrong == 0, "Bündelfehler 1-12 Byte in der Parität: %d von %d Rahmen vollständig", p.withPos, p.sent);
        Tally l = trial(600, true, 320, [](std::vector<uint8_t>& f) { int len = 26 + rnd(60); burst(f, 8 + rnd(320 - 8 - len + 1), len); });
        CHECK(l.wrong == 0 && l.corrected == 0, "Bündelfehler 26-85 Byte: %d Rahmen, %ld nicht korrigierbar, %d falsche Werte, %d mit heilem Statusblock gemeldet", l.sent, l.uncorrectable, l.wrong, l.reported);
    }
}

// --- the radio path: GFSK (Gaussian-shaped frequency, BT 0.5) at 1.92 MS/s -> AnalogRx NFM -> decoder ---
struct Radio {
    static constexpr double fs = 1920000, off = 200000;
    static constexpr int spb = 400;  // samples per bit
    std::vector<float> pulse;        // frequency answer of one bit, from 2 bits before to 3 bits after its start
    Radio() : pulse(5 * spb) {
        int half = 2 * spb;
        std::vector<double> g(2 * half + 1);
        double sigma = sqrt(log(2.0)) / (2 * M_PI * 0.5) * spb, gs = 0;
        for (int i = -half; i <= half; i++) gs += g[i + half] = exp(-(double)i * i / (2 * sigma * sigma));
        for (int t = -half; t < 3 * spb; t++) {
            double s = 0;
            for (int u = 0; u < spb; u++) if (std::abs(t - u) <= half) s += g[t - u + half];
            pulse[t + half] = (float)(s / gs);
        }
    }
    // sends the bits with noise (per I/Q sample, full scale 1.27) and a frequency error
    // fine tuning on (as the sonde function runs); a second sonde `otherAt` Hz beside the first
    // with `otherAmp` times its level, sending the bits `other`
    bool afc = false;
    std::vector<int> other;
    double otherAt = 0, otherAmp = 0;
    // A bit of 2 = carrier off (an RS41 sends nothing between its frames).
    // `tuned`: where the receiver listens, relative to the sonde (the frequency search looks at other channels)
    std::vector<Rs41Decoder::Frame> run(const std::vector<int>& bits, float noise, double ferr, bool correction, Tally* t = nullptr, double amp = 0.5, double tuned = 0) {
        std::mt19937 gen(3);
        std::normal_distribution<float> nd(0, noise);
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setOffset(off + tuned);
        rx.setDemod(Demod::NFM, 15000);
        rx.setSquelch(-200);
        rx.setSondeDecoder(true);
        rx.setAfc(afc);
        rx.sonde.setCorrection(correction);
        std::vector<Rs41Decoder::Frame> got;
        std::vector<uint8_t> cu8(65536);
        double ph = 0, ph2 = 0;
        long nb = (long)bits.size();
        auto level = [&](const std::vector<int>& v, long b, int m) {  // frequency of the shaped bits, -1..1
            float s = 0;
            for (int j = -2; j <= 2; j++)
                if (b + j >= 0 && b + j < (long)v.size() && v[b + j] != 2) s += (v[b + j] ? 1.f : -1.f) * pulse[m - j * spb + 2 * spb];
            return s;
        };
        for (long b = 0, fill = 0; b < nb; b++) {
            for (int m = 0; m < spb; m++) {
                ph += 2 * M_PI * (off + ferr + 2400 * level(bits, b, m)) / fs;
                if (ph > M_PI) ph -= 2 * M_PI;
                const double on = bits[b] == 2 ? 0 : amp;
                double i = on * cos(ph), q = on * sin(ph);
                if (b < (long)other.size() && other[b] != 2) {
                    ph2 += 2 * M_PI * (off + otherAt + 2400 * level(other, b, m)) / fs;
                    if (ph2 > M_PI) ph2 -= 2 * M_PI;
                    i += amp * otherAmp * cos(ph2);
                    q += amp * otherAmp * sin(ph2);
                }
                cu8[fill++] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (i + nd(gen))), 0, 255);
                cu8[fill++] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (q + nd(gen))), 0, 255);
                if (fill == (long)cu8.size() || (b == nb - 1 && m == spb - 1)) {
                    rx.onSamples(cu8.data(), fill);
                    fill = 0;
                    for (auto& f : rx.sonde.poll()) got.push_back(f);
                }
            }
        }
        if (t) {
            t->reported = (int)got.size();
            for (auto& f : got) { t->withPos += f.hasPos; t->wrong += !truth(f); }
            t->corrected = rx.sonde.framesCorrected(); t->bytes = rx.sonde.bytesCorrected(); t->uncorrectable = rx.sonde.framesUncorrectable();
            t->syncs = rx.sondeSyncs();
            t->afc = rx.afcHz();
        }
        return got;
    }
};

// n frames of the test flight, each after an alternating preamble, `gap` bits of idle carrier between
static std::vector<int> transmission(int n, int preamble, int period) {
    std::vector<int> bits;
    for (int k = 0; k < n; k++) {
        for (int i = 0; i < preamble; i++) bits.push_back(i & 1);
        for (uint8_t b : flight(k)) for (int i = 0; i < 8; i++) bits.push_back((b >> i) & 1);
        while (bits.size() % period) bits.push_back(1);  // rest of the period: idle carrier
    }
    return bits;
}

int main(int argc, char** argv) {
    reedSolomonChecks();
    Radio radio;
    for (int variant = 0; variant < 2; variant++) {
        float noise = variant ? 0.12f : 0.01f;
        double ferr = variant ? 1500 : 0;
        // 5 frames one second apart with a short preamble
        auto got = radio.run(transmission(5, 1200, 4800), noise, ferr, true);
        bool ok = got.size() >= 4;
        double maxPosErr = 0, maxAltErr = 0, maxVuErr = 0;
        for (auto& f : got) {
            int k = f.frame - 1000;
            ok &= f.serial == "T1234567" && k >= 0 && k < 5 && f.hasPos && f.sats == 9;
            maxPosErr = std::max({maxPosErr, std::fabs(f.lat - (48.1 + 0.001 * k)), std::fabs(f.lon - 11.5)});
            maxAltErr = std::max(maxAltErr, std::fabs(f.alt - (12000 + 5 * k)));
            maxVuErr = std::max({maxVuErr, std::fabs(f.vU - 5), std::fabs(f.vE - 3), std::fabs(f.vN + 4)});
        }
        ok &= maxPosErr < 1e-5 && maxAltErr < 0.5 && maxVuErr < 0.05;
        CHECK(ok, "Rauschen %.2f, Ablage %.0f Hz: %zu von 5 Rahmen, Serie %s, Positionsfehler %.1e°, Höhe %.2f m, Geschwindigkeit %.3f m/s",
              noise, ferr, got.size(), got.empty() ? "-" : got[0].serial.c_str(), maxPosErr, maxAltErr, maxVuErr);
    }
    // noise sweep: the same signal with and without the correction (--sweep: more frames and levels).
    // Noise 0.3 per I/Q sample, the carrier level sets the ratio to the noise in the 15 kHz channel.
    bool wide = argc > 1 && !strcmp(argv[1], "--sweep");
    std::vector<double> levels = wide ? std::vector<double>{16, 14, 13, 12, 11, 10, 9, 8} : std::vector<double>{13, 11, 10};
    int n = wide ? 100 : 20, sumOn = 0, sumOff = 0;
    auto bits = transmission(n, 240, 2880);
    bool ok = true;
    printf("   Träger/Rauschen   ohne Korrektur          mit Korrektur\n");
    printf("   in 15 kHz         gemeldet vollständig    gemeldet vollständig  korrigiert  Byte  nicht korrigierbar\n");
    for (double db : levels) {
        const float noise = 0.3f;
        double amp = noise * sqrt(2 * pow(10, db / 10) * 15000 / Radio::fs);
        Tally off, on;
        radio.run(bits, noise, 0, false, &off, amp);
        radio.run(bits, noise, 0, true, &on, amp);
        printf("   %4.0f dB           %4d     %4d           %4d     %4d         %4ld      %5ld  %4ld         von %d\n", db, off.reported, off.withPos, on.reported, on.withPos,
               on.corrected, on.bytes, on.uncorrectable, n);
        ok &= on.wrong == 0 && off.wrong == 0 && on.withPos >= off.withPos && on.reported >= off.reported;
        sumOn += on.withPos; sumOff += off.withPos;
    }
    CHECK(ok && sumOn > sumOff, "Rauschreihe: mit Korrektur %d vollständige Rahmen, ohne %d, kein falscher Wert", sumOn, sumOff);
    // frequency search: the counter of frame headers says "a sonde is on this channel". One header
    // per frame on the channel, none on noise, on a bare carrier and on the channels of the raster
    // around the sonde (they are above the threshold too and must not count as a second sonde).
    {
        const float noise = 0.3f;
        auto amp = [&](double db) { return noise * sqrt(2 * pow(10, db / 10) * 15000 / Radio::fs); };
        auto five = transmission(5, 320, 4800);
        Tally on, weak, none, carrier;
        radio.run(five, noise, 0, true, &on, amp(20));
        radio.run(five, noise, 0, true, &weak, amp(9));
        radio.run(five, noise, 0, true, &none, 0);
        radio.run(std::vector<int>(5 * 4800, 1), noise, 0, true, &carrier, amp(20));
        CHECK(on.syncs == 5 && on.reported == 5 && none.syncs == 0 && carrier.syncs == 0,
              "Suche: Rahmenköpfe auf dem Kanal %ld von 5, nur Rauschen %ld, Träger ohne Daten %ld; schwache Sonde (9 dB, kein Rahmen lesbar: %d) %ld",
              on.syncs, none.syncs, carrier.syncs, weak.reported, weak.syncs);
        long near[4];
        int k = 0;
        bool ok = true;
        for (double d : {-20000.0, -10000.0, 10000.0, 20000.0}) {
            Tally t;
            radio.run(five, noise, 0, true, &t, amp(30), d);
            near[k++] = t.syncs;
            ok &= t.syncs == 0 && t.reported == 0;
        }
        CHECK(ok, "Suche: starke Sonde (30 dB) auf den Nachbarkanälen -20/-10/+10/+20 kHz: %ld/%ld/%ld/%ld Rahmenköpfe", near[0], near[1], near[2], near[3]);
    }
    // fine tuning of the sonde function: a sonde (or the stick) is often some kHz beside the raster.
    // The receiver has to find its centre from the frames alone: an RS41 sends nothing between them.
    {
        const float noise = 0.3f;
        auto amp = [&](double db) { return noise * sqrt(2 * pow(10, db / 10) * 15000 / Radio::fs); };
        // as a sonde sends: preamble, frame, then the carrier off for the rest of the second
        auto bursts = [](int n, int first) {
            std::vector<int> bits;
            for (int k = 0; k < n; k++) {
                for (int i = 0; i < 320; i++) bits.push_back(i & 1);
                for (uint8_t b : flight(first + k)) for (int i = 0; i < 8; i++) bits.push_back((b >> i) & 1);
                while (bits.size() % 4800) bits.push_back(2);
            }
            return bits;
        };
        auto six = bursts(6, 0);
        Radio tuning;
        bool ok = true, without = true;
        char line[256] = "";
        for (double beside : {-7000.0, -5000.0, -3000.0, 3000.0, 5000.0, 7000.0}) {
            Tally off, on;
            tuning.afc = false;
            tuning.run(six, noise, 0, true, &off, amp(20), beside);
            tuning.afc = true;
            tuning.run(six, noise, 0, true, &on, amp(20), beside);
            ok &= on.withPos >= 4 && on.wrong == 0 && std::fabs(on.afc + beside) < 300;
            // the comparison: without the fine tuning a sonde 5 kHz and more beside the channel is
            // lost but for a frame now and then (which ones depends on the noise: 0 with one
            // random generator, 1 of 6 with another)
            without &= off.withPos <= 2 || std::fabs(beside) < 4000;
            snprintf(line + strlen(line), sizeof line - strlen(line), " %+.0f kHz: %d/%d (%+.0f Hz)", beside / 1000, off.withPos, on.withPos, on.afc);
        }
        CHECK(ok && without, "Feinabstimmung, Empfänger neben der Sonde, Rahmen von 6 ohne/mit (Ablage gefunden):%s", line);
        // nothing there, and a sonde that fades: the value does not move
        Tally none, faded;
        tuning.run(std::vector<int>(60 * 4800, 2), noise, 0, true, &none, amp(20));
        auto gone = bursts(4, 0);
        gone.insert(gone.end(), 15 * 4800, 2);
        tuning.run(gone, noise, 0, true, &faded, amp(20), 4000);
        CHECK(none.afc == 0 && std::fabs(faded.afc + 4000) < 300 && faded.withPos >= 2,
              "Feinabstimmung: 60 s Rauschen %+.0f Hz, nach 15 s ohne Signal noch %+.0f Hz (Sonde bei -4000)", none.afc, faded.afc);
        // a second sonde 20 kHz above, 10 dB stronger: the receiver stays with its own
        Tally two;
        tuning.other = bursts(6, 500);
        tuning.otherAt = 20000;
        tuning.otherAmp = sqrt(10.0);
        auto got = tuning.run(six, noise, 0, true, &two, amp(20), -3000);
        int own = 0, foreign = 0;
        for (auto& f : got) (f.frame < 1500 ? own : foreign)++;
        CHECK(own >= 4 && foreign == 0 && std::fabs(two.afc - 3000) < 300, "Feinabstimmung mit einer 10 dB stärkeren Sonde 20 kHz daneben: %d von 6 eigenen Rahmen, %d fremde, Ablage %+.0f Hz (Sonde bei +3000)", own, foreign, two.afc);
    }
    printf(fails ? "SONDE TEST FAILED (%d)\n" : "sonde: all checks passed\n", fails);
    return fails ? 1 : 0;
}
