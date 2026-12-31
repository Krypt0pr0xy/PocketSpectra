// dPMR host test: own transmitter (FS2 frame pairs: CCH with Hamming(12,8)/CRC7/interleave/
// scrambler carrying called ID 1234567 and calling ID 7654321, channel code 577577, 8 AMBE frames
// per pair; optional header frame with FS1 and end frame with FS3), 4FSK 2400 Bd at +-350/+-1050 Hz
// -> AnalogRx NFM -> DpmrDecoder. Checks the IDs and that all AMBE frames arrive bit-exact, with
// noise and a frequency offset; the sensitivity at falling SNR; signals that are not dPMR (noise,
// analogue FM, DMR, D-STAR-like, random 4FSK) give no frame, no call.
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

// channel code 577577 (TS 102 490 table 6.1, the first channel of group A) as 12 symbols
static const int kCc[12] = {1, 1, 1, 3, 1, 3, 1, 1, 1, 3, 1, 3};
// header and end syncs (TS 102 490 V1.8.1 6.1.1, 6.1.3: 57FF5F75D577, 7DDFF5; '1' = +3, '3' = -3)
static const char* const kFs1 = "111333331133131131111313";
static const char* const kFs3 = "133131333311";
static void syncSymbols(std::vector<int>& s, const char* p) { for (; *p; p++) s.push_back(*p == '1' ? 1 : 3); }

// symbols of one call: `pairs` FS2 frame pairs, the called ID in the even pairs and the calling ID
// in the odd ones (two 12-bit halves each), 8 AMBE frames per pair appended to `sent`. With
// `header`, a header frame first (FS1, 60 symbols of header information, the channel code, 60
// more; its information is random here, the receiver only uses the sync and the channel code),
// with `end` the end frame (FS3 and 36 symbols of random end data) where the next FS2 would come.
static std::vector<int> callSymbols(uint32_t called, uint32_t calling, int pairs, std::vector<Frame>& sent, bool header = false, bool end = false) {
    std::vector<int> sym;
    auto rnd = [&](int n) { for (int i = 0; i < n; i++) sym.push_back((int)(rng() & 3)); };
    if (header) {
        syncSymbols(sym, kFs1);
        rnd(60);
        sym.insert(sym.end(), kCc, kCc + 12);
        rnd(60);
    }
    for (int pair = 0; pair < pairs; pair++) {
        syncSymbols(sym, DpmrDecoder::kSyncFs2);
        bool ids = pair % 2 == 0;
        uint32_t id = ids ? called : calling;
        auto a = cch(ids ? 0 : 2, (id >> 12) & 0xFFF);
        sym.insert(sym.end(), a.begin(), a.end());
        for (int k = 0; k < 4; k++) { sent.push_back(randomFrame()); tch(sym, sent.back()); }
        sym.insert(sym.end(), kCc, kCc + 12);
        auto b = cch(ids ? 1 : 3, id & 0xFFF);
        sym.insert(sym.end(), b.begin(), b.end());
        for (int k = 0; k < 4; k++) { sent.push_back(randomFrame()); tch(sym, sent.back()); }
    }
    if (end) {
        syncSymbols(sym, kFs3);
        rnd(36);
    }
    return sym;
}
static void randomSymbols(std::vector<int>& sym, int n) { for (int i = 0; i < n; i++) sym.push_back((int)(rng() & 3)); }

// frequency deviation in Hz at sample rate fs: 4FSK 2400 Bd, +-350/+-1050 Hz, raised cosine pulses
// srrc: root raised cosine pulses (alpha 0.2) as TS 102 490 12.2.2.2 puts in the transmitter;
// otherwise raised cosine (what a receiver's matching filter would leave)
static std::vector<double> deviation(const std::vector<int>& sym, double fs, double baud = 2400, double step = 350, bool srrc = false) {
    const double sps = fs / baud, a = 0.2, norm = 1 - a + 4 * a / M_PI;
    size_t ns = (size_t)(sym.size() * sps);
    std::vector<double> dev(ns, 0.0);
    for (size_t s = 0; s < sym.size(); s++) {
        static const double lv[4] = {1, 3, -1, -3};
        double c = (s + 0.5) * sps;
        for (long i = (long)(c - 8 * sps); i <= (long)(c + 8 * sps); i++) {
            if (i < 0 || i >= (long)ns) continue;
            double t = (i - c) / sps, h;
            if (!srrc) {
                double sinc = std::fabs(t) < 1e-9 ? 1 : sin(M_PI * t) / (M_PI * t);
                double den = 1 - 4 * a * a * t * t;
                h = std::fabs(den) < 1e-6 ? M_PI / 4 * sinc : sinc * cos(M_PI * a * t) / den;
            } else if (std::fabs(t) < 1e-9) {
                h = 1;
            } else if (std::fabs(std::fabs(4 * a * t) - 1) < 1e-6) {
                h = a / std::sqrt(2.0) * ((1 + 2 / M_PI) * sin(M_PI / (4 * a)) + (1 - 2 / M_PI) * cos(M_PI / (4 * a))) / norm;
            } else {
                h = (sin(M_PI * t * (1 - a)) + 4 * a * t * cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - 16 * a * a * t * t)) / norm;
            }
            dev[i] += lv[sym[s]] * step * h;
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
    // channel A: a call that is cut off by tuning to channel B (half the 6.25 kHz spacing or more
    // away), where another call runs
    for (int move : {6250, -3125}) {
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
        d.retuned(446100000);
        Heard ha, hb;
        listen(d, discriminator(sa), ha);
        d.retuned(446100000 + move);
        listen(d, discriminator(sb), hb);
        bool good = true;
        bool endA = !hb.ev.empty() && hb.ev.front().kind == DpmrDecoder::Event::VoiceEnd && ok(hb.ev.front(), c1);
        if (endA) hb.ev.erase(hb.ev.begin());
        for (auto& e : hb.ev) good &= ok(e, c2);
        std::string gotB = hb.ev.empty() ? "-" : hb.ev.back().called + "/" + hb.ev.back().calling;
        CHECK(endA && good && gotB == "0000042/0999999", "Kanalwechsel mitten im Gespräch (%d Hz): Ende gemeldet, danach nur die Nummern des neuen Kanals (%s)", move, gotB.c_str());
    }
    // fine tuning in a call (less than half the channel spacing): the call goes on, one start and one end
    {
        std::vector<Frame> sent;
        std::vector<int> s;
        randomSymbols(s, 200);
        auto a = callSymbols(airId(c1.called), airId(c1.calling), 8, sent);
        s.insert(s.end(), a.begin(), a.end());
        randomSymbols(s, 2400);
        const std::vector<float> x = discriminator(s);
        const size_t cut = (200 + a.size() / 2) * (x.size() / s.size());  // in the middle of the call
        DpmrDecoder d;
        d.reset();
        d.retuned(446100000);
        Heard ha, hb;
        listen(d, std::vector<float>(x.begin(), x.begin() + (long)cut), ha);
        d.retuned(446100000 + 3124);
        const size_t atRetune = d.poll().size();
        listen(d, std::vector<float>(x.begin() + (long)cut, x.end()), hb);
        int starts = 0, ends = 0;
        bool good = true;
        for (auto* h : {&ha, &hb}) for (auto& e : h->ev) { starts += e.kind == DpmrDecoder::Event::VoiceStart; ends += e.kind == DpmrDecoder::Event::VoiceEnd; good &= ok(e, c1); }
        const bool running = !ha.ev.empty() && ha.ev.front().kind == DpmrDecoder::Event::VoiceStart;
        const bool whole = ha.frames.size() + hb.frames.size() == sent.size();
        CHECK(running && atRetune == 0 && starts == 1 && ends == 1 && good && whole && !hb.ev.empty() && hb.ev.back().kind == DpmrDecoder::Event::VoiceEnd,
              "Feinabstimmung um 3,124 kHz mitten im Gespräch: kein Ereignis beim Umstimmen (%zu), %d Beginn, %d Ende, %zu von %zu Sprachrahmen",
              atRetune, starts, ends, ha.frames.size() + hb.frames.size(), sent.size());
    }
}

// Other signals into the decoder alone, 60 s each: a two-level 4800 bit/s signal (what D-STAR's GMSK
// looks like after the discriminator: every 2400 Bd symbol at +-3, so the 12-symbol sync matches
// about once a second), random 4FSK at 2400 Bd, noise. No call, no voice frame, no counted frame.
// Then dPMR frames whose CCHs are all damaged (below).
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
        // invert 8 symbols of every CCH (positions as in callSymbols): more than Hamming corrects,
        // CRC-7 fails; the sync stays. With a channel code that changes from frame to frame (a sync
        // alone): never a call. With the same code in every frame: a call from the third frame on,
        // its voice, but no ID and no CCH counted as passed.
        for (int sameCode = 0; sameCode < 2; sameCode++) {
            std::vector<Frame> sent;
            std::vector<int> sym = callSymbols(airId("1234567"), airId("7654321"), 20, sent);
            for (size_t pair = 0; pair < 20; pair++) {
                const size_t at = pair * 384 + 12;
                for (int k = 4; k < 12; k++) { sym[at + k] ^= 3; sym[at + 36 + 144 + 12 + k] ^= 3; }
                if (!sameCode) for (int k = 0; k < 12; k++) sym[at + 36 + 144 + k] = (int)(rng() & 1) ? 1 : 3;
            }
            randomSymbols(sym, 2400);
            DpmrDecoder d;
            d.reset();
            Heard h;
            listen(d, discriminator(sym), h);
            bool ids = false;
            for (auto& e : h.ev) ids |= !e.called.empty() || !e.calling.empty();
            if (!sameCode)
                CHECK(h.ev.empty() && h.frames.empty() && d.syncs() == 0, "dPMR-Rahmen mit beschädigten CCH, Kanalcode wechselt: %zu Ereignisse, %zu Sprachrahmen", h.ev.size(), h.frames.size());
            else
                CHECK(h.ev.size() == 2 && h.frames.size() == 18 * 8 && !ids && d.stats().crc == 0 && same(h.frames, std::vector<Frame>(sent.begin() + 16, sent.end())) == 18 * 8,
                      "dPMR-Rahmen mit beschädigten CCH, gleicher Kanalcode: Gespräch ab dem 3. Rahmen, %zu Sprachrahmen, keine Nummer, %lld CCH bestanden",
                      h.frames.size(), (long long)d.stats().crc);
        }
    }
}

// FM at 240 kS/s (the stick's rate on a fixed channel) through AnalogRx (NFM, 8 kHz filter as the
// app uses for dPMR) into the dPMR decoder. devHz: deviation per sample; snr: in 6 kHz (dB), the
// carrier off where devHz is NaN; -1: no carrier at all, receiver noise only.
struct Rx {
    std::vector<Frame> frames;
    std::vector<DpmrDecoder::Event> ev;
    std::vector<double> evAt;  // seconds
    int64_t syncs = 0;
    float dcHz = 0;  // syncDc() in Hz: the carrier's offset at the last counted frame
    DpmrDecoder::Stats st;
};
static Rx receive(const std::vector<double>& devHz, double snr, unsigned seed, double txOff = 0) {
    const double fs = 240000, off = -40000, A = 20;
    const double sigma = snr < 0 ? 8 : A / std::sqrt(0.05 * std::pow(10, snr / 10));
    std::mt19937 r(seed);
    std::normal_distribution<double> nd(0, sigma);
    std::vector<uint8_t> cu8(2 * devHz.size());
    double ph = 0;
    for (size_t i = 0; i < devHz.size(); i++) {
        const bool on = snr >= 0 && !std::isnan(devHz[i]);
        ph += 2 * M_PI * (off + txOff + (on ? devHz[i] : 0)) / fs;
        cu8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + (on ? A : 0) * cos(ph) + nd(r)), 0, 255);
        cu8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + (on ? A : 0) * sin(ph) + nd(r)), 0, 255);
    }
    AudioOut ao;
    AnalogRx rx(ao);
    rx.setInputRate(240000);
    rx.setOffset(off);
    rx.setDemod(Demod::NFM, 8000);
    rx.setSquelch(-200);
    Rx out;
    rx.dpmr.setVoiceSink([&](int, const char f[4][24]) { Frame x{}; for (int k = 0; k < 4; k++) for (int c = 0; c < 24; c++) x[k][c] = f[k][c]; out.frames.push_back(x); });
    rx.setDpmrDecoder(true);
    for (size_t i = 0; i + 9600 <= cu8.size(); i += 9600) {
        rx.onSamples(cu8.data() + i, 9600);
        for (auto& e : rx.dpmr.poll()) { out.ev.push_back(e); out.evAt.push_back((double)(i + 9600) / 2 / fs); }
    }
    out.syncs = rx.dpmr.syncs();
    out.dcHz = rx.dpmr.syncDc() * 10000.f;
    out.st = rx.dpmr.stats();
    return out;
}

// A call of the test transmitter at falling SNR (in 6 kHz), 6 frame pairs (about 1 s), 8 calls
// each: without header, with header and end frame, and without header with root raised cosine
// pulses as real radios send them. Before this decoder searched the sync on correlation alone and
// tracked the call, the same chain needed 19-21 dB (no frame at 17.5 dB in a host run).
static void snrTest() {
    printf("Empfindlichkeit (Testsender, 240 kS/s durch AnalogRx, je 8 Gespräche zu 6 Rahmenpaaren):\n");
    printf("     SNR  Art   Beginn  CCH ok  Rahmen  Sprache bitgenau  Bitfehler vor FEC  Ende < 0,2 s\n");
    struct Row { double snr; int started, cch, frames, exact, fs3; double ber; };
    std::vector<Row> rows[3];
    for (int var = 0; var < 3; var++) {
        const bool hdr = var == 1, srrc = var == 2;
        for (double snr : {20.0, 14.0, 12.0, 10.0, 8.0}) {
            Row row{snr, 0, 0, 0, 0, 0, 0};
            long bitErr = 0, bits = 0;
            for (int c = 0; c < 8; c++) {
                rng.seed(1000 + c);
                std::vector<Frame> sent;
                std::vector<int> sym;
                randomSymbols(sym, 600);
                auto call = callSymbols(airId("1234567"), airId("7654321"), 6, sent, hdr, hdr);
                const size_t on = 300, offAt = sym.size() + call.size();
                sym.insert(sym.end(), call.begin(), call.end());
                randomSymbols(sym, 2400);
                std::vector<double> dev = deviation(sym, 240000, 2400, 350, srrc);
                for (size_t i = 0; i < dev.size(); i++) if (i / 100 < on || i / 100 >= offAt) dev[i] = NAN;  // carrier from 300 symbols before
                // the first call of the strongest row 400 Hz above the channel: the decoder measures that offset
                const double txOff = c == 0 && snr == 20 ? 400 : 0;
                Rx r = receive(dev, snr, 77 + c, txOff);
                if (txOff != 0)
                    CHECK(r.syncs > 0 && std::fabs(r.dcHz - txOff) <= 150, "Ablage %+.0f Hz: der Decoder misst %+.0f Hz (freie Kanalsuche)", txOff, r.dcHz);
                bool st = false;
                for (size_t k = 0; k < r.ev.size(); k++) {
                    st |= r.ev[k].kind == DpmrDecoder::Event::VoiceStart;
                    if (r.ev[k].kind == DpmrDecoder::Event::VoiceEnd && r.evAt[k] - offAt / 2400.0 < 0.2) row.fs3++;
                }
                row.started += st;
                row.cch += (int)r.st.crc;
                row.frames += (int)r.syncs;
                for (auto& g : r.frames) {
                    int best = 1 << 30;
                    for (auto& x : sent) { int d = 0; for (int k = 0; k < 4; k++) for (int b = 0; b < 24; b++) d += g[k][b] != x[k][b]; best = std::min(best, d); }
                    row.exact += best == 0;
                    bitErr += best;
                    bits += 72;
                }
            }
            row.ber = bits ? (double)bitErr / (double)bits : 0;
            printf("   %5.1f  %-4s  %4d/8  %3d/48  %3d/48  %5d/384         %5.1f %%           %d/8\n", snr, hdr ? "Kopf" : srrc ? "RRC" : "-", row.started, row.cch, row.frames, row.exact, 100 * row.ber, row.fs3);
            rows[var].push_back(row);
        }
    }
    auto at = [&](int hdr, double snr) { for (auto& r : rows[hdr]) if (r.snr == snr) return r; return Row{}; };
    CHECK(at(0, 14).started == 8 && at(0, 14).cch >= 40 && at(0, 14).exact >= 200, "14 dB: alle Gespräche, %d von 48 CCH, %d AMBE-Rahmen bitgenau", at(0, 14).cch, at(0, 14).exact);
    CHECK(at(0, 12).started == 8 && at(0, 12).cch >= 30, "12 dB: alle Gespräche, %d von 48 CCH", at(0, 12).cch);
    CHECK(at(0, 10).started == 8 && at(0, 10).cch >= 15 && at(0, 10).frames >= 36, "10 dB: alle Gespräche, %d von 48 CCH, %d von 48 Rahmen", at(0, 10).cch, at(0, 10).frames);
    CHECK(at(1, 8).started >= 7 && at(1, 8).frames >= 40, "8 dB mit Kopf: %d von 8 Gespräche, %d von 48 Rahmen", at(1, 8).started, at(1, 8).frames);
    CHECK(at(1, 20).fs3 == 8 && at(1, 12).fs3 == 8, "Ende über FS3 (statt 0,5 s Pause): %d/8 bei 20 dB, %d/8 bei 12 dB", at(1, 20).fs3, at(1, 12).fs3);
    CHECK(at(2, 20).exact >= 370 && at(2, 12).started == 8 && at(2, 12).cch >= 30, "Wurzel-Kosinus-Impulse: 20 dB %d AMBE-Rahmen bitgenau, 12 dB alle Gespräche, %d von 48 CCH",
          at(2, 20).exact, at(2, 12).cch);
}

// Signals that are not dPMR through the receiver, 60 s each: receiver noise without a carrier,
// analogue FM speech with CTCSS, DMR (4FSK 4800 Bd, +-648/+-1944 Hz, base station voice sync every
// 30 ms). The sync search hands frames out many times a second here; none may pass its CCH, none
// may be counted, no call.
static void falseRxTest() {
    const double fs = 240000;
    const size_t n = (size_t)(60 * fs);
    std::mt19937 r(5);
    std::vector<double> noise(n, 0.0), voice(n), dmr;
    double ph[8] = {}, pc = 0;
    for (size_t i = 0; i < n; i++) {
        double t = i / fs, f0 = 140 + 80 * std::sin(2 * M_PI * 0.37 * t) + 30 * std::sin(2 * M_PI * 2.3 * t);
        double env = std::pow(std::fabs(std::sin(2 * M_PI * 1.7 * t)), 0.5), v = 0;
        for (int h = 0; h < 8; h++) { ph[h] += 2 * M_PI * f0 * (h + 2) / fs; v += std::sin(ph[h]) / (h + 1); }
        pc += 2 * M_PI * 88.5 / fs;
        voice[i] = 1500 * env * v + 300 * std::sin(pc);
    }
    {
        std::vector<int> sym;
        const char* sync = "755FD7DF75F7";  // BS voice sync, TS 102 361-1 table 9.2, as hex dibits
        while (sym.size() < 60 * 4800) {
            for (int k = 0; k < 54; k++) sym.push_back((int)(r() & 3));
            for (const char* p = sync; *p; p++) { int h = *p <= '9' ? *p - '0' : *p - 'A' + 10; sym.push_back(h >> 2); sym.push_back(h & 3); }
            for (int k = 0; k < 66; k++) sym.push_back((int)(r() & 3));
        }
        dmr = deviation(sym, fs, 4800, 648);
        dmr.resize(n);
    }
    struct Case { const char* name; const std::vector<double>* dev; double snr; } cases[] = {
        {"Empfängerrauschen ohne Träger", &noise, -1}, {"analoges FM, Sprache mit CTCSS, 20 dB", &voice, 20}, {"DMR 4800 Bd, 20 dB", &dmr, 20}};
    for (auto& c : cases) {
        Rx x = receive(*c.dev, c.snr, 3);
        CHECK(x.ev.empty() && x.frames.empty() && x.syncs == 0 && x.st.crc == 0,
              "%s, 60 s: %.0f Syncs/s gefunden, %lld CCH zufällig bestanden, %lld Rahmen gezählt, %zu Ereignisse", c.name, x.st.syncs / 60.0,
              (long long)x.st.crc, (long long)x.syncs, x.ev.size());
    }
    // 2400 Bd signals that repeat every 80 or 160 ms: a sync-like stretch and a channel-code-like
    // stretch 181 symbols later recur at the same place in every period (what a start on channel
    // codes alone looks for). 30 variants of 2 s each per kind, 0.2 s carrier off between them:
    // an NXDN48-like carrier (FSW and LICH every 80 ms, idle: the same payload, voice: random),
    // a block of data repeated every 80 or 160 ms, and a dPMR call with another channel code
    // (group B) 6.25 kHz beside the tuned channel.
    const int fsw[10] = {3, 0, 3, 1, 3, 3, 1, 1, 2, 1};  // NXDN FSW CDF59 (dibit indices: +3 = 1, +1 = 0, -1 = 2, -3 = 3)
    const int ccB[12] = {3, 3, 1, 3, 1, 1, 1, 3, 1, 1, 1, 3};  // channel code F75757
    const char* names[] = {"NXDN48-artig, Leerlauf (gleiche Nutzdaten)", "NXDN48-artig, Sprache", "Daten, alle 80 ms gleich", "Daten, alle 160 ms gleich",
                           "dPMR mit anderem Kanalcode, 6,25 kHz daneben"};
    for (int kind = 0; kind < 5; kind++) {
        std::vector<double> dev;
        for (int v = 0; v < 30; v++) {
            std::vector<int> sym, block;
            auto rnd = [&](std::vector<int>& out, int k) { for (int i = 0; i < k; i++) out.push_back((int)(r() & 3)); };
            if (kind <= 1) {
                std::vector<int> lich, pay;
                for (int i = 0; i < 8; i++) lich.push_back((r() & 1) ? 1 : 3);
                rnd(pay, 174);
                for (int f = 0; f < 25; f++) {
                    sym.insert(sym.end(), fsw, fsw + 10);
                    sym.insert(sym.end(), lich.begin(), lich.end());
                    if (kind == 1) rnd(sym, 174); else sym.insert(sym.end(), pay.begin(), pay.end());
                }
            } else if (kind <= 3) {
                rnd(block, kind == 2 ? 192 : 384);
                while (sym.size() < 4800) sym.insert(sym.end(), block.begin(), block.end());
            } else {
                std::vector<Frame> sent;
                sym = callSymbols(airId("1234567"), airId("7654321"), 12, sent, true, true);
                for (int k = 0; k < 12; k++) sym[84 + k] = ccB[k];
                for (int p = 0; p < 12; p++) for (int k = 0; k < 12; k++) sym[156 + p * 384 + 192 + k] = ccB[k];
            }
            std::vector<double> d = deviation(sym, fs);
            dev.insert(dev.end(), d.begin(), d.end());
            dev.insert(dev.end(), (size_t)(0.2 * fs), NAN);
        }
        Rx x = receive(dev, 25, 9, kind == 4 ? 6250 : 0);
        CHECK(x.ev.empty() && x.frames.empty() && x.syncs == 0, "%s, 25 dB, 30 x 2 s: %zu Ereignisse, %lld Rahmen gezählt, %lld CCH bestanden", names[kind],
              x.ev.size(), (long long)x.syncs, (long long)x.st.crc);
    }
}

// A start that waits for its second frame must always end. One frame pair whose CCH passes, then a
// sync d samples from where the next frame must be (the blind search and the expectation both
// find it, at different places), then 2 s later a whole call: the call must be heard for every d.
// The decoder used to keep the first start waiting for good when d put the two finds just beyond
// each other's reach (about -50..-40 samples) and heard nothing after it.
static void staleStartTest() {
    const uint32_t called = airId("1234567"), calling = airId("7654321");
    int heard = 0, n = 0;
    std::string missed;
    for (int d = -90; d <= 90; d += 5) for (int seed = 0; seed < 2; seed++) {
        rng.seed(500 + seed);
        std::vector<Frame> s1, s2;
        std::vector<int> a, b;
        randomSymbols(a, 200);
        auto p = callSymbols(called, calling, 1, s1);
        a.insert(a.end(), p.begin(), p.end());
        randomSymbols(a, 40);
        syncSymbols(b, DpmrDecoder::kSyncFs2);
        randomSymbols(b, 372 + 4800);
        auto c = callSymbols(called, calling, 8, s2);
        b.insert(b.end(), c.begin(), c.end());
        randomSymbols(b, 2400);
        std::vector<float> xa = discriminator(a), xb = discriminator(b);
        const long cut = 4230 + 7680 + d - 230;  // the second FS2 ends d samples from one period after the first
        std::vector<float> x(xa.begin(), xa.begin() + cut);
        x.insert(x.end(), xb.begin(), xb.end());
        DpmrDecoder dec;
        dec.reset();
        Heard h;
        listen(dec, x, h);
        int starts = 0;
        for (auto& e : h.ev) starts += e.kind == DpmrDecoder::Event::VoiceStart;
        n++;
        if (starts >= 1 && h.frames.size() >= 64) heard++;
        else missed += " " + std::to_string(d);
    }
    CHECK(heard == n, "Sync neben der erwarteten Stelle (-90..+90 Abtastwerte), danach ein Gespräch: %d von %d gehört%s%s", heard, n,
          missed.empty() ? "" : ", verpasst bei", missed.c_str());
}

// Inside a call the next sync is looked for where it must be: a frame whose sync is damaged (two
// of its twelve symbols wrong, under the search threshold) still counts by its CCH.
static void trackTest() {
    std::vector<Frame> sent;
    std::vector<int> sym;
    randomSymbols(sym, 200);
    auto c = callSymbols(airId("1234567"), airId("7654321"), 6, sent);
    for (int k : {2, 7}) c[3 * 384 + k] ^= 2;  // the fourth FS2: +3 <-> -3
    sym.insert(sym.end(), c.begin(), c.end());
    randomSymbols(sym, 2400);
    DpmrDecoder d;
    d.reset();
    Heard h;
    listen(d, discriminator(sym), h);
    CHECK(h.frames == sent && d.syncs() == 6, "Gespräch mit beschädigtem Sync im 4. Rahmen: %zu von 48 AMBE-Rahmen, %lld Rahmen gezählt", h.frames.size(), (long long)d.syncs());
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

// The transmitter above takes CRC and scrambler from the decoder: a mistake there would cancel on
// both sides. So both against values published outside this project: the CRC x^7 + x^3 + 1 from zero
// (CRC-7/MMC in the CRC catalogues) over "123456789" is 0x75; the scrambler x^9 + x^5 + 1 from all
// ones is the PN9 sequence FF 83 DF 17 32 09 4E D1 (first bit first in each octet).
static void knownAnswers() {
    const char* m = "123456789";
    uint8_t bits[72];
    for (int i = 0; i < 9; i++) for (int k = 0; k < 8; k++) bits[8 * i + k] = (uint8_t)((m[i] >> (7 - k)) & 1);
    const uint8_t crc = DpmrDecoder::crc7(bits, 72);
    CHECK(crc == 0x75, "CRC-7 gegen den veröffentlichten Prüfwert: %02X (75)", crc);
    static const uint8_t pn9[8] = {0xFF, 0x83, 0xDF, 0x17, 0x32, 0x09, 0x4E, 0xD1};
    uint8_t z[64] = {0};
    DpmrDecoder::scramble(z, 64);
    int same = 0;
    for (int i = 0; i < 64; i++) same += z[i] == ((pn9[i / 8] >> (7 - i % 8)) & 1);
    CHECK(same == 64, "Verwürfler gegen die veröffentlichte PN9-Folge: %d von 64 Bits", same);
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--samples") return writeSamples(argv[2]);
    knownAnswers();
    wrapTest();
    idTest();
    falseTest();
    trackTest();
    staleStartTest();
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
    falseRxTest();
    snrTest();
    printf(fails ? "DPMR TEST FAILED (%d)\n" : "dpmr: all checks passed\n", fails);
    return fails ? 1 : 0;
}
