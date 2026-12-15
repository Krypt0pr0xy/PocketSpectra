// dPMR host test: own transmitter (FS2 frame pairs: CCH with Hamming(12,8)/CRC7/interleave/
// scrambler carrying called ID 1234567 and calling ID 7654321, channel code, 8 AMBE frames per
// pair), 4FSK 2400 Bd at +-350/+-1050 Hz -> AnalogRx NFM -> DpmrDecoder. Checks the IDs and that
// all AMBE frames arrive bit-exact, with noise and a frequency offset.
#include "analog_rx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)
using Frame = std::array<std::array<char, 24>, 4>;
static std::mt19937 rng(21);

// air interface value of a 7-digit ID (digit weights as in the receiver: 1464100 ... 11, 1)
static uint32_t airId(const char* s) {
    static const uint32_t w[7] = {1464100, 146410, 14641, 1331, 121, 11, 1};
    uint32_t v = 0;
    for (int i = 0; i < 7; i++) v += w[i] * (uint32_t)(s[i] - '0');
    return v;
}

static std::vector<int> cch(int frameNo, uint32_t id12) {
    uint8_t data[48] = {0};
    data[0] = (frameNo >> 1) & 1; data[1] = frameNo & 1;
    for (int i = 0; i < 12; i++) data[2 + i] = (id12 >> (11 - i)) & 1;
    uint8_t c = DpmrDecoder::crc7(data, 41);
    for (int i = 0; i < 7; i++) data[41 + i] = (c >> (6 - i)) & 1;
    uint8_t d[72];
    for (int w = 0; w < 6; w++) { memcpy(&d[w * 12], &data[w * 8], 8); DpmrDecoder::hamming128(&data[w * 8], &d[w * 12 + 8]); }
    uint8_t b[72];
    for (int k = 0, i = 0; i < 12; i++) for (int j = 0; j < 6; j++) b[k++] = d[j * 12 + i];  // interleave
    DpmrDecoder::scramble(b, 72);
    std::vector<int> v;
    for (int i = 0; i < 72; i += 2) v.push_back(b[i] << 1 | b[i + 1]);
    return v;
}

static Frame randomFrame() {
    Frame f{};
    for (int t = 0; t < 36; t++) { f[DmrDecoder::rW[t]][DmrDecoder::rX[t]] = (char)(rng() & 1); f[DmrDecoder::rY[t]][DmrDecoder::rZ[t]] = (char)(rng() & 1); }
    return f;
}
static void tch(std::vector<int>& s, const Frame& f) {
    for (int t = 0; t < 36; t++) s.push_back(f[DmrDecoder::rW[t]][DmrDecoder::rX[t]] << 1 | f[DmrDecoder::rY[t]][DmrDecoder::rZ[t]]);
}

// symbols of one call: `pairs` FS2 frame pairs, the called ID in the even pairs and the calling ID
// in the odd ones (two 12-bit halves each), 8 AMBE frames per pair appended to `sent`
static std::vector<int> callSymbols(uint32_t called, uint32_t calling, int pairs, std::vector<Frame>& sent) {
    std::vector<int> sym;
    for (int pair = 0; pair < pairs; pair++) {
        for (char c : std::string(DpmrDecoder::kSyncFs2)) sym.push_back(c == '1' ? 1 : 3);
        bool ids = pair % 2 == 0;
        uint32_t id = ids ? called : calling;
        auto a = cch(ids ? 0 : 2, (id >> 12) & 0xFFF);
        sym.insert(sym.end(), a.begin(), a.end());
        for (int k = 0; k < 4; k++) { sent.push_back(randomFrame()); tch(sym, sent.back()); }
        for (int k = 0; k < 12; k++) sym.push_back(k & 1 ? 1 : (int)(rng() & 3));  // channel code
        auto b = cch(ids ? 1 : 3, id & 0xFFF);
        sym.insert(sym.end(), b.begin(), b.end());
        for (int k = 0; k < 4; k++) { sent.push_back(randomFrame()); tch(sym, sent.back()); }
    }
    return sym;
}
static void randomSymbols(std::vector<int>& sym, int n) { for (int i = 0; i < n; i++) sym.push_back((int)(rng() & 3)); }

// frequency deviation in Hz at sample rate fs: 4FSK 2400 Bd, +-350/+-1050 Hz, raised cosine pulses
static std::vector<double> deviation(const std::vector<int>& sym, double fs) {
    const double sps = fs / 2400;
    size_t ns = (size_t)(sym.size() * sps);
    std::vector<double> dev(ns, 0.0);
    for (size_t s = 0; s < sym.size(); s++) {
        static const double lv[4] = {1, 3, -1, -3};
        double c = (s + 0.5) * sps;
        for (long i = (long)(c - 6 * sps); i <= (long)(c + 6 * sps); i++) {
            if (i < 0 || i >= (long)ns) continue;
            double t = (i - c) / sps, a = 0.2;
            double sinc = std::fabs(t) < 1e-9 ? 1 : sin(M_PI * t) / (M_PI * t);
            double den = 1 - 4 * a * a * t * t;
            double rc = std::fabs(den) < 1e-6 ? M_PI / 4 * sinc : sinc * cos(M_PI * a * t) / den;
            dev[i] += lv[sym[s]] * 350.0 * rc;
        }
    }
    return dev;
}

// what the NFM discriminator delivers at 48 kHz (1.0 = 10 kHz), with a little noise
static std::vector<float> discriminator(const std::vector<int>& sym, float noise = 0.003f) {
    std::normal_distribution<float> nd(0, noise);
    std::vector<float> x;
    for (double d : deviation(sym, 48000)) x.push_back((float)(d / 10000) + nd(rng));
    return x;
}

// the decoder alone on discriminator samples: voice frames and events
struct Heard {
    std::vector<Frame> frames;
    std::vector<DpmrDecoder::Event> ev;
};
static void listen(DpmrDecoder& d, const std::vector<float>& x, Heard& h) {
    d.setVoiceSink([&](int, const char f[4][24]) { Frame y{}; for (int r = 0; r < 4; r++) for (int c = 0; c < 24; c++) y[r][c] = f[r][c]; h.frames.push_back(y); });
    for (size_t i = 0; i < x.size(); i += 480) {
        d.feed(x.data() + i, std::min<size_t>(480, x.size() - i));
        for (auto& e : d.poll()) h.ev.push_back(e);
    }
}

// A call long after the decoder was switched on: after 2^25 and 2^27 samples (12 and 47 minutes; the
// symbol timing must not be computed in float) and across 2^31 and 2^32 (12 h 25 min, 24 h 51 min;
// 32-bit positions wrap there and write before the history buffer). run_all.sh builds this case once
// more with every `long` of the decoder made 32 bits and the sanitizers on (dpmr_test --wrap).
static int same(const std::vector<Frame>& a, const std::vector<Frame>& b) {
    int n = 0;
    for (size_t i = 0; i < std::min(a.size(), b.size()); i++) n += a[i] == b[i];
    return n;
}
static void wrapTest() {
    const uint32_t called = airId("1234567"), calling = airId("7654321");
    for (int e : {25, 27, 31, 32}) {
        const int64_t limit = (int64_t)1 << e;
        std::vector<Frame> sent;
        std::vector<int> sym;
        randomSymbols(sym, 200);
        auto c = callSymbols(called, calling, 6, sent);
        sym.insert(sym.end(), c.begin(), c.end());
        randomSymbols(sym, 2400);
        std::vector<float> x = discriminator(sym);
        DpmrDecoder d;
        d.reset();
        d.skipForTest(limit - (int64_t)x.size() / 2);
        Heard h;
        listen(d, x, h);
        std::string c1, c2;
        for (auto& e : h.ev) { if (!e.called.empty()) c1 = e.called; if (!e.calling.empty()) c2 = e.calling; }
        CHECK(h.frames == sent && c1 == "1234567" && c2 == "7654321" && !h.ev.empty() && h.ev.back().kind == DpmrDecoder::Event::VoiceEnd,
              "Zähler über 2^%d Abtastwerte: %d von %zu AMBE-Rahmen bitgenau, gerufen %s, rufend %s", e,
              same(h.frames, sent), sent.size(), c1.c_str(), c2.c_str());
    }
}

// Two calls with other IDs on one channel, 3 s apart; then a call cut off by retuning to a channel
// with another call. No event may carry an ID of the call before, or a pair joined from halves of
// two calls (the IDs come in 12-bit halves, one per frame).
static void idTest() {
    struct Ids { const char* called; const char* calling; };
    const Ids c1 = {"1234567", "7654321"}, c2 = {"0000042", "0999999"};
    auto ok = [](const DpmrDecoder::Event& e, const Ids& c) {
        return (e.called.empty() || e.called == c.called) && (e.calling.empty() || e.calling == c.calling);
    };
    {
        std::vector<Frame> sent;
        std::vector<int> sym;
        randomSymbols(sym, 200);
        auto a = callSymbols(airId(c1.called), airId(c1.calling), 6, sent);
        sym.insert(sym.end(), a.begin(), a.end());
        randomSymbols(sym, 3 * 2400);
        const size_t secondAt = sym.size() * 20;
        auto b = callSymbols(airId(c2.called), airId(c2.calling), 6, sent);
        sym.insert(sym.end(), b.begin(), b.end());
        randomSymbols(sym, 2400);
        std::vector<float> x = discriminator(sym);
        DpmrDecoder d;
        d.reset();
        Heard h1, h2;
        listen(d, std::vector<float>(x.begin(), x.begin() + (long)secondAt), h1);
        listen(d, std::vector<float>(x.begin() + (long)secondAt, x.end()), h2);
        bool good = true;
        for (auto& e : h1.ev) good &= ok(e, c1);
        for (auto& e : h2.ev) good &= ok(e, c2);
        std::string got2 = h2.ev.empty() ? "-" : h2.ev.back().called + "/" + h2.ev.back().calling;
        CHECK(good && !h2.ev.empty() && h2.ev.front().kind == DpmrDecoder::Event::VoiceStart && got2 == "0000042/0999999",
              "zweites Gespräch mit anderen Nummern: keine Nummer des ersten, keine gemischte, am Ende %s", got2.c_str());
    }
    {
        // channel A: a call that is cut off by tuning to channel B, where another call runs
        std::vector<Frame> sent;
        std::vector<int> sa, sb;
        randomSymbols(sa, 200);
        auto a = callSymbols(airId(c1.called), airId(c1.calling), 4, sent);
        sa.insert(sa.end(), a.begin(), a.end());
        auto b = callSymbols(airId(c2.called), airId(c2.calling), 8, sent);
        sb.insert(sb.end(), b.begin(), b.end());
        randomSymbols(sb, 2400);
        DpmrDecoder d;
        d.reset();
        Heard ha, hb;
        listen(d, discriminator(sa), ha);
        d.retuned();
        listen(d, discriminator(sb), hb);
        bool good = true;
        bool endA = !hb.ev.empty() && hb.ev.front().kind == DpmrDecoder::Event::VoiceEnd && ok(hb.ev.front(), c1);
        if (endA) hb.ev.erase(hb.ev.begin());
        for (auto& e : hb.ev) good &= ok(e, c2);
        std::string gotB = hb.ev.empty() ? "-" : hb.ev.back().called + "/" + hb.ev.back().calling;
        CHECK(endA && good && gotB == "0000042/0999999", "Kanalwechsel mitten im Gespräch: Ende gemeldet, danach nur die Nummern des neuen Kanals (%s)", gotB.c_str());
    }
}

// Other signals into the decoder alone, 60 s each: a two-level 4800 bit/s signal (what D-STAR's GMSK
// looks like after the discriminator: every 2400 Bd symbol at +-3, so the 12-symbol sync matches
// about once a second), random 4FSK at 2400 Bd, noise. No call, no voice frame, no counted frame.
// Then dPMR frames whose CCHs are all damaged: synced, but never a call.
static void falseTest() {
    struct Case { const char* name; std::vector<float> x; } cases[3];
    {
        std::vector<float> x;
        std::normal_distribution<float> nd(0, 0.003f);
        float y = 0;
        for (int b = 0; b < 60 * 4800; b++) {
            const float level = (rng() & 1) ? 0.105f : -0.105f;
            for (int k = 0; k < 10; k++) { y += 0.35f * (level - y); x.push_back(y + nd(rng)); }  // smoothed like GMSK
        }
        cases[0] = {"zweistufig 4800 bit/s (wie D-STAR)", x};
    }
    {
        std::vector<int> sym;
        randomSymbols(sym, 60 * 2400);
        cases[1] = {"4FSK 2400 Bd, Zufall", discriminator(sym)};
    }
    {
        std::normal_distribution<float> nd(0, 0.1f);
        std::vector<float> x(60 * 48000);
        for (auto& v : x) v = nd(rng);
        cases[2] = {"Rauschen", x};
    }
    for (auto& c : cases) {
        DpmrDecoder d;
        d.reset();
        Heard h;
        listen(d, c.x, h);
        CHECK(h.ev.empty() && h.frames.empty() && d.syncs() == 0, "%s, 60 s: %zu Ereignisse, %zu Sprachrahmen, %lld geprüfte Rahmen",
              c.name, h.ev.size(), h.frames.size(), (long long)d.syncs());
    }
    {
        std::vector<Frame> sent;
        std::vector<int> sym = callSymbols(airId("1234567"), airId("7654321"), 20, sent);
        // invert 8 symbols of every CCH (positions as in callSymbols): more than Hamming corrects,
        // CRC-7 fails; the sync stays
        for (size_t pair = 0; pair < 20; pair++) {
            const size_t at = pair * 384 + 12;
            for (int k = 4; k < 12; k++) { sym[at + k] ^= 3; sym[at + 36 + 144 + 12 + k] ^= 3; }
        }
        DpmrDecoder d;
        d.reset();
        Heard h;
        listen(d, discriminator(sym), h);
        CHECK(h.ev.empty() && h.frames.empty(), "dPMR-Rahmen mit beschädigten CCH: %zu Ereignisse, %zu Sprachrahmen", h.ev.size(), h.frames.size());
    }
}

// dpmr_test --samples <dir>: writes dpmr_call.f32 (discriminator samples at 48 kHz, float32, 1.0 =
// 10 kHz) of two calls with noise around them, for the other decoders' tests (NXDN: no call from
// it), instead of testing
static int writeSamples(const std::string& dir) {
    std::vector<Frame> sent;
    std::vector<int> sym;
    randomSymbols(sym, 2400);
    auto a = callSymbols(airId("1234567"), airId("7654321"), 20, sent);
    sym.insert(sym.end(), a.begin(), a.end());
    randomSymbols(sym, 2400);
    auto b = callSymbols(airId("0000042"), airId("0999999"), 20, sent);
    sym.insert(sym.end(), b.begin(), b.end());
    randomSymbols(sym, 2400);
    std::vector<float> x = discriminator(sym, 0.01f);
    FILE* f = fopen((dir + "/dpmr_call.f32").c_str(), "wb");
    if (!f) return 1;
    fwrite(x.data(), 4, x.size(), f);
    fclose(f);
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--samples") return writeSamples(argv[2]);
    wrapTest();
    idTest();
    falseTest();
    if (argc == 2 && std::string(argv[1]) == "--wrap") {
        printf(fails ? "DPMR TEST FAILED (%d)\n" : "dpmr --wrap: all checks passed\n", fails);
        return fails ? 1 : 0;
    }
    const double fs = 1920000, off = -180000;
    const uint32_t called = airId("1234567"), calling = airId("7654321");
    for (int variant = 0; variant < 2; variant++) {
        float noise = variant ? 0.06f : 0.005f;
        double ferr = variant ? 200 : 0;
        std::vector<int> sym;
        std::vector<Frame> sent;
        randomSymbols(sym, 200);
        auto call = callSymbols(called, calling, 6, sent);
        sym.insert(sym.end(), call.begin(), call.end());
        randomSymbols(sym, 2400);  // 1 s after the call: end by timeout
        std::vector<double> dev = deviation(sym, fs);
        size_t ns = dev.size();
        std::normal_distribution<float> nd(0, noise);
        std::vector<uint8_t> cu8(2 * ns);
        double ph = 0;
        for (size_t i = 0; i < ns; i++) {
            ph += 2 * M_PI * (off + ferr + dev[i]) / fs;
            cu8[2 * i] = std::clamp((int)lrint(127.4 + 100 * (0.5 * cos(ph) + nd(rng))), 0, 255);
            cu8[2 * i + 1] = std::clamp((int)lrint(127.4 + 100 * (0.5 * sin(ph) + nd(rng))), 0, 255);
        }
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setOffset(off);
        rx.setDemod(Demod::NFM, 8000);
        rx.setSquelch(-200);
        std::vector<Frame> got;
        rx.dpmr.setVoiceSink([&](int, const char f[4][24]) { Frame x{}; for (int r = 0; r < 4; r++) for (int c = 0; c < 24; c++) x[r][c] = f[r][c]; got.push_back(x); });
        rx.setDpmrDecoder(true);
        std::vector<DpmrDecoder::Event> ev;
        for (size_t i = 0; i < cu8.size(); i += 65536) {
            rx.onSamples(cu8.data() + i, std::min<size_t>(65536, cu8.size() - i));
            for (auto& e : rx.dpmr.poll()) ev.push_back(e);
        }
        int match = 0;
        for (size_t i = 0; i < std::min(got.size(), sent.size()); i++) match += got[i] == sent[i];
        std::string c1, c2;
        for (auto& e : ev) { if (!e.called.empty()) c1 = e.called; if (!e.calling.empty()) c2 = e.calling; }
        bool ended = !ev.empty() && ev.back().kind == DpmrDecoder::Event::VoiceEnd;
        CHECK(match == (int)sent.size() && got.size() == sent.size() && c1 == "1234567" && c2 == "7654321" && ended,
              "Rauschen %.3f, Ablage %.0f Hz: %d von %zu AMBE-Rahmen bitgenau (%zu empfangen), gerufen %s, rufend %s, Ende %s",
              noise, ferr, match, sent.size(), got.size(), c1.c_str(), c2.c_str(), ended ? "ja" : "nein");
    }
    printf(fails ? "DPMR TEST FAILED (%d)\n" : "dpmr: all checks passed\n", fails);
    return fails ? 1 : 0;
}
