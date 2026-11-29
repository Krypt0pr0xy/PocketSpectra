// DMR host test: own repeater transmitter (BS downlink, CACH, two time slots). Slot 1 carries a
// call (Voice LC header x2, two voice superframes A-F with random AMBE frames, terminator),
// slot 2 only idle data bursts. 4FSK 4800 Bd, raised cosine, at 1.92 MS/s -> AnalogRx NFM ->
// DmrDecoder. Checks talk group / source / colour code, call start and end, and that every AMBE
// frame arrives bit-exact in the right slot.
// Speech output (voice_out.h): every received frame becomes a synthetic 8 kHz "speech" frame
// (two tones under a syllable envelope, continuous across frames) and goes through
// AnalogRx::voicePcm like mbelib's output in the app. Checked on the 48 kHz audio: no gaps during
// the call, no clicks (curvature of the waveform), images above 4.5 kHz, delay. The former
// output (per-frame gain, linear interpolation, no buffer) is computed alongside for comparison.
#include "analog_rx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <deque>
#include <complex>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

using Frame = std::array<std::array<char, 24>, 4>;
static std::mt19937 rng(11);

static std::vector<int> syncDibits(int t) {
    std::vector<int> v;
    for (int k = 0; k < 24; k++) v.push_back(DmrDecoder::kSync[t][k] == '1' ? 1 : 3);
    return v;
}

// BPTC(196,96) encoder (inverse of DmrDecoder::bptcDecode)
static std::vector<uint8_t> bptc(const uint8_t data[96]) {
    uint8_t m[13][15] = {};
    int k = 0;
    for (int c = 3; c < 11; c++) m[0][c] = data[k++];
    for (int r = 1; r < 9; r++) for (int c = 0; c < 11; c++) m[r][c] = data[k++];
    for (int r = 0; r < 9; r++) DmrDecoder::hamming1511(m[r], &m[r][11]);
    for (int c = 0; c < 15; c++) {
        uint8_t col[9], p[4];
        for (int r = 0; r < 9; r++) col[r] = m[r][c];
        DmrDecoder::hamming139(col, p);
        for (int j = 0; j < 4; j++) m[9 + j][c] = p[j];
    }
    uint8_t d[196] = {0};
    for (int i = 1, r = 0; r < 13; r++) for (int c = 0; c < 15; c++) d[i++] = m[r][c];
    std::vector<uint8_t> out(196);
    for (int i = 0; i < 196; i++) out[i] = d[(13 * i) % 196];
    return out;
}

static std::vector<int> dataBurst(int cc, int dt, uint32_t dst, uint32_t src, bool errors) {
    uint8_t lc[96] = {0};
    uint8_t bytes[9] = {0x00, 0x00, 0x00, (uint8_t)(dst >> 16), (uint8_t)(dst >> 8), (uint8_t)dst, (uint8_t)(src >> 16), (uint8_t)(src >> 8), (uint8_t)src};
    for (int b = 0; b < 9; b++) for (int i = 0; i < 8; i++) lc[8 * b + i] = (bytes[b] >> (7 - i)) & 1;
    auto info = bptc(lc);
    if (errors) { info[17] ^= 1; info[120] ^= 1; }  // two bit errors, BPTC corrects them
    std::vector<int> st;  // slot type: cc, data type, parity (not checked by the receiver)
    int v = cc << 4 | dt;
    for (int i = 7; i >= 0; i--) st.push_back((v >> i) & 1);
    while (st.size() < 20) st.push_back(0);
    std::vector<int> b;
    for (int j = 0; j < 98; j += 2) b.push_back(info[j] << 1 | info[j + 1]);
    for (int j = 0; j < 10; j += 2) b.push_back(st[j] << 1 | st[j + 1]);
    for (int d : syncDibits(0)) b.push_back(d);
    for (int j = 10; j < 20; j += 2) b.push_back(st[j] << 1 | st[j + 1]);
    for (int j = 98; j < 196; j += 2) b.push_back(info[j] << 1 | info[j + 1]);
    return b;
}

static Frame randomFrame() {
    Frame f{};
    for (int t = 0; t < 36; t++) {
        f[DmrDecoder::rW[t]][DmrDecoder::rX[t]] = (char)(rng() & 1);
        f[DmrDecoder::rY[t]][DmrDecoder::rZ[t]] = (char)(rng() & 1);
    }
    return f;
}

static std::vector<int> voiceBurst(bool sync, const Frame& a, const Frame& b, const Frame& c) {
    auto enc = [](const Frame& f, int t) { return f[DmrDecoder::rW[t]][DmrDecoder::rX[t]] << 1 | f[DmrDecoder::rY[t]][DmrDecoder::rZ[t]]; };
    std::vector<int> v;
    for (int t = 0; t < 36; t++) v.push_back(enc(a, t));
    for (int t = 0; t < 18; t++) v.push_back(enc(b, t));
    if (sync) for (int d : syncDibits(1)) v.push_back(d);
    else for (int i = 0; i < 24; i++) v.push_back((int)(rng() & 3));  // embedded signalling
    for (int t = 18; t < 36; t++) v.push_back(enc(b, t));
    for (int t = 0; t < 36; t++) v.push_back(enc(c, t));
    return v;
}

int main() {
    for (int variant = 0; variant < 4; variant++) {
        // variant 2: reduced input (240 kS/s, AnalogRx::kNarrowRate) as used on a fixed channel;
        // same SNR in the channel as variant 1 (noise per sample / sqrt(8));
        // variant 3: like 2 with the squelch above the signal level: silent, still decoded
        const bool narrow = variant >= 2;
        const bool closed = variant == 3;
        const double fs = narrow ? AnalogRx::kNarrowRate : 1920000, off = narrow ? -50000 : 220000, sps = fs / 4800;
        float noise = variant == 0 ? 0.005f : variant == 1 ? 0.06f : 0.06f / std::sqrt(8.f);  // 2, 3
        double ferr = variant ? 300 : 0;
        std::vector<std::vector<int>> slot1, slot2;
        std::vector<Frame> sent;
        slot1.push_back(dataBurst(5, 1, 262, 2621234, variant == 1));
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (int sf = 0; sf < 5; sf++)
            for (int b = 0; b < 6; b++) {
                Frame x = randomFrame(), y = randomFrame(), z = randomFrame();
                sent.push_back(x); sent.push_back(y); sent.push_back(z);
                slot1.push_back(voiceBurst(b == 0, x, y, z));
            }
        slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(dataBurst(5, 9, 0, 0, false));
        std::vector<int> sym;
        for (int i = 0; i < 300; i++) sym.push_back((int)(rng() & 3));  // carrier with noise data
        // CACH: TACT (AT, TC = slot of the next burst, LCSS, Hamming(7,4)) + 17 random bits
        auto cach = [&](int slot) {
            uint8_t c[24];
            for (auto& v : c) v = rng() & 1;
            c[0] = 1; c[1] = (uint8_t)(slot - 1); c[2] = 0; c[3] = 0;
            DmrDecoder::hamming74(c, &c[4]);
            for (int i = 0; i < 12; i++) sym.push_back(c[DmrDecoder::kCachInterleave[2 * i]] << 1 | c[DmrDecoder::kCachInterleave[2 * i + 1]]);
        };
        for (size_t i = 0; i < slot1.size(); i++) {
            cach(1);
            for (int d : slot1[i]) sym.push_back(d);
            cach(2);
            for (int d : slot2[i]) sym.push_back(d);
        }
        for (int i = 0; i < 300; i++) sym.push_back((int)(rng() & 3));
        // dibit -> deviation, raised cosine (alpha 0.2, +-6 symbols)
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
                dev[i] += lv[sym[s]] * 648.0 * rc;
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
        if (narrow) rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(off);
        rx.setDemod(Demod::NFM, 12500);
        rx.setSquelch(closed ? 0.f : -200.f);
        std::vector<std::pair<int, Frame>> got;
        long pcmFrames = 0;
        std::vector<std::pair<size_t, std::vector<float>>> pushes;  // output position, frame
        std::vector<size_t> blocks;  // output length after every onSamples
        rx.dmr.setVoiceSink([&](int slot, const char f[4][24]) {
            Frame x{};
            for (int r = 0; r < 4; r++) for (int c = 0; c < 24; c++) x[r][c] = f[r][c];
            got.push_back({slot, x});
            if (slot != 1) return;
            float pcm[160];
            for (int i = 0; i < 160; i++) {
                double t = (pcmFrames * 160 + i) / 8000.0;
                double env = 0.3 + 0.7 * std::fabs(std::sin(2 * M_PI * 1.3 * t));
                pcm[i] = (float)(2000 * env * (0.6 * std::sin(2 * M_PI * 300 * t) + 0.4 * std::sin(2 * M_PI * 1100 * t)));
            }
            pcmFrames++;
            pushes.push_back({ao.L.size(), std::vector<float>(pcm, pcm + 160)});
            rx.voicePcm(slot, pcm);
        });
        rx.setDmrDecoder(true);
        std::vector<DmrDecoder::Event> ev;
        for (size_t i = 0; i < cu8.size(); i += 65536) {
            rx.onSamples(cu8.data() + i, std::min<size_t>(65536, cu8.size() - i));
            blocks.push_back(ao.L.size());
            for (auto& e : rx.dmr.poll()) ev.push_back(e);
        }
        int match = 0, otherSlot = 0;
        size_t j = 0;
        for (auto& g : got) {
            if (g.first != 1) { otherSlot++; continue; }
            if (j < sent.size() && g.second == sent[j]) match++;
            j++;
        }
        bool hdr = false, start = false, end = false;
        for (auto& e : ev) {
            if (e.kind == DmrDecoder::Event::Header && e.dst == 262 && e.src == 2621234 && e.colorCode == 5 && e.group && e.slot == 1) hdr = true;
            if (e.kind == DmrDecoder::Event::VoiceStart && e.slot == 1) start = true;
            if (e.kind == DmrDecoder::Event::VoiceEnd && e.slot == 1 && e.src == 2621234) end = true;
        }
        CHECK(match == (int)sent.size() && otherSlot == 0 && hdr && start && end,
              "%sRauschen %.3f, Ablage %.0f Hz: %d von %zu AMBE-Rahmen bitgenau, %d im falschen Zeitschlitz, Kopf TG 262/ID 2621234/CC 5: %s, Beginn %s, Ende %s",
              narrow ? "240 kS/s, " : "", noise, ferr, match, sent.size(), otherSlot, hdr ? "ja" : "nein", start ? "ja" : "nein", end ? "ja" : "nein");
        if (closed) {
            float peak = 0; for (float v : ao.L) peak = std::max(peak, std::fabs(v));
            CHECK(peak == 0.f && !pushes.empty(), "Squelch 0 dB über dem Signal: Ton stumm (Spitze %.3f), Decoder lief weiter (%zu Sprachrahmen)", peak, pushes.size());
        }
        if (variant == 0) {
            // former output: per-frame peak gain (instant down, +5 %/frame up), linear 8->48 kHz,
            // played as soon as it is there
            std::vector<float> old(ao.L.size(), 0.f);
            {
                std::deque<float> q; float gain = 1e-4f, last = 0; size_t pi = 0, from = 0;
                for (size_t b : blocks) {
                    for (size_t o = from; o < b; o++) { if (!q.empty()) { old[o] = q.front(); q.pop_front(); } }
                    while (pi < pushes.size() && pushes[pi].first <= b) {
                        const auto& a = pushes[pi++].second;
                        float peak = 1e-6f; for (float v : a) peak = std::max(peak, std::fabs(v));
                        float target = 0.5f / peak;
                        gain = target < gain ? target : gain + 0.05f * (target - gain);
                        gain = std::min(gain, 0.5f / 50.f);
                        for (int k = 0; k < 160; k++) { float v = a[k] * gain; for (int u = 1; u <= 6; u++) q.push_back(last + (v - last) * u / 6.f); last = v; }
                    }
                    from = b;
                }
            }
            struct M { int gaps; double click, image, delayMs; };
            auto measure = [&](const std::vector<float>& y) {
                M m{0, 0, 0, 0};
                size_t a = 0, e = y.size();
                while (a < e && y[a] == 0.f) a++;
                while (e > a && y[e - 1] == 0.f) e--;
                m.delayMs = pushes.empty() ? -1 : ((double)a - (double)pushes[0].first) / 48.0;
                for (size_t i = a, run = 0; i < e; i++) { run = y[i] == 0.f ? run + 1 : 0; if (run == 48) m.gaps++; }
                float peak = 1e-9f; for (size_t i = a; i < e; i++) peak = std::max(peak, std::fabs(y[i]));
                for (size_t i = a + 2; i < e; i++) m.click = std::max(m.click, (double)std::fabs(y[i] - 2 * y[i - 1] + y[i - 2]) / peak);
                // share of the energy above 4.5 kHz (DFT over 2048-sample pieces, Hann)
                double hi = 0, all = 0; const int N = 2048;
                for (size_t s0 = a; s0 + N <= e; s0 += N) {
                    for (int k = 1; k < N / 2; k++) {
                        std::complex<double> acc = 0;
                        for (int n = 0; n < N; n += 1) acc += (double)y[s0 + n] * (0.5 - 0.5 * std::cos(2 * M_PI * n / N)) * std::polar(1.0, -2 * M_PI * k * n / N);
                        double p = std::norm(acc); all += p; if (k * 48000.0 / N > 4500) hi += p;
                    }
                    if (s0 > a + 4 * N) break;  // a few pieces are enough
                }
                m.image = 10 * std::log10(hi / std::max(all, 1e-30) + 1e-30);
                return m;
            };
            M nw = measure(ao.L), od = measure(old);
            printf("   Sprachausgabe vorher: %d Lücken, Knick %.3f, Spiegelfrequenzen %.0f dB\n", od.gaps, od.click, od.image);
            CHECK(nw.gaps == 0 && nw.click < 0.02 && nw.image < -50 && nw.delayMs < 250 && rx.voiceUnderruns() == 0,
                  "Sprachausgabe jetzt: %d Lücken, Knick %.3f, Spiegelfrequenzen %.0f dB, Verzögerung %.0f ms, %ld Pufferleerläufe",
                  nw.gaps, nw.click, nw.image, nw.delayMs, rx.voiceUnderruns());
        }
    }
    {
        // A burst right after reset(): its sync is found before a whole burst with CACH is in the
        // history, so the decoder would read before sample 0. It must be left out; the same
        // burst later is decoded. Discriminator samples straight into the decoder (10 per symbol).
        Frame f[6];
        for (auto& x : f) x = randomFrame();
        std::vector<int> sym = voiceBurst(true, f[0], f[1], f[2]);
        sym.insert(sym.end(), 100, 0);
        for (int d : voiceBurst(true, f[3], f[4], f[5])) sym.push_back(d);
        sym.insert(sym.end(), 30, 0);
        std::vector<float> x;
        static const float lv[4] = {1 / 3.f, 1, -1 / 3.f, -1};
        for (int d : sym) x.insert(x.end(), 10, lv[d]);
        DmrDecoder dec;
        std::vector<Frame> got;
        dec.setVoiceSink([&](int, const char fr[4][24]) {
            Frame y{};
            for (int r = 0; r < 4; r++) for (int c = 0; c < 24; c++) y[r][c] = fr[r][c];
            got.push_back(y);
        });
        dec.reset();
        dec.feed(x.data(), x.size());
        CHECK(got.size() == 3 && got[0] == f[3] && got[1] == f[4] && got[2] == f[5],
              "Burst direkt nach dem Reset ausgelassen, der nächste bitgenau (%zu Sprachrahmen, %ld Sync)", got.size(), dec.syncs());
    }
    printf(fails ? "DMR TEST FAILED (%d)\n" : "dmr: all checks passed\n", fails);
    return fails ? 1 : 0;
}
