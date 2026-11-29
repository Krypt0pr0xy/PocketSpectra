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

int main() {
    const double fs = 1920000, off = -180000, sps = fs / 2400;
    const uint32_t called = airId("1234567"), calling = airId("7654321");
    for (int variant = 0; variant < 2; variant++) {
        float noise = variant ? 0.06f : 0.005f;
        double ferr = variant ? 200 : 0;
        std::vector<int> sym;
        std::vector<Frame> sent;
        for (int i = 0; i < 200; i++) sym.push_back((int)(rng() & 3));
        for (int pair = 0; pair < 6; pair++) {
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
        for (int i = 0; i < 2400; i++) sym.push_back((int)(rng() & 3));  // 1 s after the call: end by timeout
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
