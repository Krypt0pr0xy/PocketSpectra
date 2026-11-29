// DMR host test: own repeater transmitter (BS downlink, CACH, two time slots). Slot 1 carries a
// call (Voice LC header x2, five voice superframes A-F with random AMBE frames, terminator),
// slot 2 only idle data bursts. 4FSK 4800 Bd, raised cosine, at 1.92 MS/s -> AnalogRx NFM ->
// DmrDecoder. The bursts follow ETSI TS 102 361-1: slot type with Golay(20,8) parity, Full LC with
// the RS(12,9) checksum under the data type mask, BPTC(196,96), CACH with the TACT word. Not to
// the standard: the 48 bits between the halves of voice bursts B-F are random (no EMB, no
// embedded LC; the decoder does not read them) and the idle bursts carry zeros. Checks talk group / source / colour code, call start and end, and that every AMBE
// frame arrives bit-exact in the right slot.
// Further cases: headers and terminators with bit errors, noise, handhelds without CACH (MS
// sourced, TDMA direct mode in either slot and in both at once, carrier only during the bursts),
// a CACH with bit errors.
// dmr_test --samples <dir> writes sample recordings for dmr_file.cpp instead of testing.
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

// Golay(20,8,7) generator matrix, ETSI TS 102 361-1 table B.11 (8 data bits, 12 parity bits)
static const char* const kGolay[8] = {
    "10000000001111011010", "01000000110110011001", "00100000011011001101", "00010000001101100111",
    "00001000110111000110", "00000100101010010111", "00000010100100111110", "00000001100011101011",
};
// slot type: colour code, data type and their Golay parity (table 9.4), first bit first
static std::vector<int> slotType(int cc, int dt) {
    std::vector<int> st(20, 0);
    int v = cc << 4 | dt;
    for (int i = 0; i < 8; i++)
        if ((v >> (7 - i)) & 1) for (int j = 0; j < 20; j++) st[j] ^= kGolay[i][j] - '0';
    return st;
}

// GF(2^8) with x^8 + x^4 + x^3 + x^2 + 1 (TS 102 361-1 formula B.14)
static uint8_t gfMul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1) r ^= a;
        b >>= 1;
        a = (uint8_t)((a << 1) ^ ((a & 0x80) ? 0x1D : 0));
    }
    return r;
}
// parity columns of the Reed-Solomon (12,9) generator matrix, table B.18
static const uint8_t kRs[9][3] = {{0x1C, 0xBC, 0xFD}, {0x89, 0x31, 0x08}, {0xAD, 0x41, 0x36}, {0x7D, 0x71, 0x16}, {0xF3, 0xA6, 0x3A},
                                  {0x08, 0x83, 0x7B}, {0x3F, 0x6F, 0x02}, {0x6C, 0x0D, 0xA7}, {0x0E, 0x38, 0x40}};
// Data Type CRC Mask of the LC checksum, table B.21 (0 = this test sends no checksum for the type)
static uint8_t crcMask(int dt) { return dt == 1 ? 0x96 : dt == 2 ? 0x99 : 0; }

// Full LC (TS 102 361-2 tables 7.1/7.2: FLCO, FID 0, service options 0, target, source) with the
// RS(12,9) checksum under the data type's mask, as 96 bits
static void fullLc(int dt, int flco, uint32_t dst, uint32_t src, uint8_t lc[96]) {
    uint8_t bytes[12] = {(uint8_t)flco, 0x00, 0x00, (uint8_t)(dst >> 16), (uint8_t)(dst >> 8), (uint8_t)dst, (uint8_t)(src >> 16), (uint8_t)(src >> 8), (uint8_t)src, 0, 0, 0};
    if (crcMask(dt))
        for (int j = 0; j < 3; j++) {
            for (int i = 0; i < 9; i++) bytes[9 + j] ^= gfMul(bytes[i], kRs[i][j]);
            bytes[9 + j] ^= crcMask(dt);
        }
    for (int b = 0; b < 12; b++) for (int i = 0; i < 8; i++) lc[8 * b + i] = (bytes[b] >> (7 - i)) & 1;
}

// general data burst (TS 102 361-1 clause 6.2): info 98 bits | slot type 10 | sync 48 | slot type 10 | info 98
static std::vector<int> dataBits(const std::vector<uint8_t>& info, const std::vector<int>& st, int sync) {
    std::vector<int> b;
    for (int j = 0; j < 98; j += 2) b.push_back(info[j] << 1 | info[j + 1]);
    for (int j = 0; j < 10; j += 2) b.push_back(st[j] << 1 | st[j + 1]);
    for (int d : syncDibits(sync)) b.push_back(d);
    for (int j = 10; j < 20; j += 2) b.push_back(st[j] << 1 | st[j + 1]);
    for (int j = 98; j < 196; j += 2) b.push_back(info[j] << 1 | info[j + 1]);
    return b;
}

static std::vector<int> dataBurst(int cc, int dt, uint32_t dst, uint32_t src, bool errors, int sync = 0) {
    uint8_t lc[96];
    fullLc(dt, 0, dst, src, lc);
    auto info = bptc(lc);
    if (errors) { info[17] ^= 1; info[120] ^= 1; }  // two bit errors, BPTC corrects them
    return dataBits(info, slotType(cc, dt), sync);
}

static Frame randomFrame() {
    Frame f{};
    for (int t = 0; t < 36; t++) {
        f[DmrDecoder::rW[t]][DmrDecoder::rX[t]] = (char)(rng() & 1);
        f[DmrDecoder::rY[t]][DmrDecoder::rZ[t]] = (char)(rng() & 1);
    }
    return f;
}

static std::vector<int> voiceBurst(bool sync, const Frame& a, const Frame& b, const Frame& c, int syncType = 1) {
    auto enc = [](const Frame& f, int t) { return f[DmrDecoder::rW[t]][DmrDecoder::rX[t]] << 1 | f[DmrDecoder::rY[t]][DmrDecoder::rZ[t]]; };
    std::vector<int> v;
    for (int t = 0; t < 36; t++) v.push_back(enc(a, t));
    for (int t = 0; t < 18; t++) v.push_back(enc(b, t));
    if (sync) for (int d : syncDibits(syncType)) v.push_back(d);
    else for (int i = 0; i < 24; i++) v.push_back((int)(rng() & 3));  // embedded signalling
    for (int t = 18; t < 36; t++) v.push_back(enc(b, t));
    for (int t = 0; t < 36; t++) v.push_back(enc(c, t));
    return v;
}

// voice superframes A-F with random AMBE frames; the frames are appended to `sent`
static std::vector<std::vector<int>> voiceCall(int superframes, std::vector<Frame>& sent, int syncType = 1) {
    std::vector<std::vector<int>> bursts;
    for (int sf = 0; sf < superframes; sf++)
        for (int b = 0; b < 6; b++) {
            Frame x = randomFrame(), y = randomFrame(), z = randomFrame();
            sent.push_back(x); sent.push_back(y); sent.push_back(z);
            bursts.push_back(voiceBurst(b == 0, x, y, z, syncType));
        }
    return bursts;
}

// CACH (TS 102 361-1 clause 6.3): TACT (AT, TC = slot of the following burst, LCSS, Hamming(7,4))
// + 17 random payload bits; `flip` = TACT bits sent wrong (bit 0 = AT ... bit 6 = last parity bit)
static void cach(std::vector<int>& sym, int slot, unsigned flip = 0) {
    uint8_t c[24];
    for (auto& v : c) v = rng() & 1;
    c[0] = 1; c[1] = (uint8_t)(slot - 1); c[2] = 0; c[3] = 0;
    DmrDecoder::hamming74(c, &c[4]);
    for (int i = 0; i < 7; i++) c[i] ^= (flip >> i) & 1;
    for (int i = 0; i < 12; i++) sym.push_back(c[DmrDecoder::kCachInterleave[2 * i]] << 1 | c[DmrDecoder::kCachInterleave[2 * i + 1]]);
}

// repeater downlink: 300 random symbols, then CACH + slot 1 burst + CACH + slot 2 burst for every
// pair, 300 random symbols; `flip2` = pair -> TACT bits sent wrong in the CACH before its slot 2 burst
static std::vector<int> bsSymbols(const std::vector<std::vector<int>>& slot1, const std::vector<std::vector<int>>& slot2,
                                  const std::vector<std::pair<size_t, unsigned>>& flip2 = {}) {
    std::vector<int> sym;
    for (int i = 0; i < 300; i++) sym.push_back((int)(rng() & 3));  // carrier with noise data
    for (size_t i = 0; i < slot1.size(); i++) {
        cach(sym, 1);
        for (int d : slot1[i]) sym.push_back(d);
        unsigned flip = 0;
        for (auto& f : flip2) if (f.first == i) flip = f.second;
        cach(sym, 2, flip);
        for (int d : slot2[i]) sym.push_back(d);
    }
    for (int i = 0; i < 300; i++) sym.push_back((int)(rng() & 3));
    return sym;
}

// dibit -> deviation in Hz at `sps` samples per symbol, raised cosine (alpha 0.2, +-6 symbols)
static std::vector<double> shape(const std::vector<int>& sym, double sps) {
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
    return dev;
}

// what the NFM discriminator of AnalogRx delivers at 48 kHz for these symbols (1.0 = 10 kHz)
static std::vector<float> discriminator(const std::vector<int>& sym, float noise = 0.003f) {
    std::normal_distribution<float> nd(0, noise);
    std::vector<float> x;
    for (double d : shape(sym, 10)) x.push_back((float)(d / 10000) + nd(rng));
    return x;
}

// what a decoder makes of discriminator samples
struct Heard {
    std::vector<std::pair<int, Frame>> frames;
    std::vector<DmrDecoder::Event> ev;
    long syncs = 0;
    // frames of `slot` that are, in their order, the sent ones
    int exact(int slot, const std::vector<Frame>& sent) const {
        int match = 0;
        size_t j = 0;
        for (auto& g : frames) {
            if (g.first != slot) continue;
            if (j < sent.size() && g.second == sent[j]) match++;
            j++;
        }
        return match;
    }
    int inSlot(int slot) const { int n = 0; for (auto& g : frames) n += g.first == slot; return n; }
    int count(DmrDecoder::Event::Kind k) const { int n = 0; for (auto& e : ev) n += e.kind == k; return n; }
};
struct Listener {
    DmrDecoder dec;
    Heard h;
    Listener() {
        dec.setVoiceSink([this](int slot, const char fr[4][24]) {
            Frame y{};
            for (int r = 0; r < 4; r++) for (int c = 0; c < 24; c++) y[r][c] = fr[r][c];
            h.frames.push_back({slot, y});
        });
        dec.reset();
    }
    void feed(const std::vector<float>& x) {
        for (size_t i = 0; i < x.size(); i += 4800) {
            dec.feed(x.data() + i, std::min<size_t>(4800, x.size() - i));
            for (auto& e : dec.poll()) h.ev.push_back(e);
        }
        h.syncs = dec.syncs();
    }
};
static Heard hear(const std::vector<float>& x) {
    Listener l;
    l.feed(x);
    return l.h;
}

// Handhelds (MS sourced or TDMA direct mode) as u8 I/Q: each sends one burst of 132 symbols per
// 60 ms frame in its 30 ms time slot, with 1.25 ms guard time before and after it (TS 102 361-1
// figure 4.4), and no carrier in between. There is no CACH. `slot` = 1: first, 2: second half of
// the frame.
struct Handheld {
    std::vector<std::vector<int>> bursts;
    int slot;
    double ferr, amp;
};
static std::vector<uint8_t> keyed(const std::vector<Handheld>& hh, double fs, double off, float noise) {
    const double sps = fs / 4800;
    size_t frames = 0;
    for (auto& h : hh) frames = std::max(frames, h.bursts.size());
    const size_t nsym = 60 + frames * 288 + 60, ns = (size_t)(nsym * sps);
    std::vector<std::complex<double>> iq(ns);
    for (auto& h : hh) {
        std::vector<int> sym(nsym, 0);
        std::vector<double> gate(ns, 0.0);
        for (size_t f = 0; f < h.bursts.size(); f++) {
            size_t at = 60 + f * 288 + (h.slot - 1) * 144 + 6;
            for (int k = 0; k < 132; k++) sym[at + k] = h.bursts[f][k];
            // power on 4 symbols before the burst and off 4 after it, raised cosine ramps of 2 symbols
            for (long i = (long)((at - 4) * sps); i < (long)((at + 136) * sps); i++) {
                double in = (i - (at - 4) * sps) / (2 * sps), out = ((at + 136) * sps - i) / (2 * sps);
                double e = std::min(1.0, std::min(in, out));
                gate[i] = 0.5 - 0.5 * cos(M_PI * e);
            }
        }
        std::vector<double> dev = shape(sym, sps);
        double ph = 0;
        for (size_t i = 0; i < ns; i++) {
            ph += 2 * M_PI * (off + h.ferr + dev[i]) / fs;
            iq[i] += h.amp * gate[i] * std::polar(1.0, ph);
        }
    }
    std::normal_distribution<float> nd(0, noise);
    std::vector<uint8_t> cu8(2 * ns);
    for (size_t i = 0; i < ns; i++) {
        cu8[2 * i] = std::clamp((int)lrint(127.4 + 100 * (iq[i].real() + nd(rng))), 0, 255);
        cu8[2 * i + 1] = std::clamp((int)lrint(127.4 + 100 * (iq[i].imag() + nd(rng))), 0, 255);
    }
    return cu8;
}

// u8 I/Q at 240 kS/s -> AnalogRx NFM as on a fixed channel in the app -> its decoder
static Heard hearIq(const std::vector<uint8_t>& cu8, double off) {
    AudioOut ao;
    AnalogRx rx(ao);
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(off);
    rx.setDemod(Demod::NFM, 12500);
    rx.setSquelch(-200.f);
    Heard h;
    rx.dmr.setVoiceSink([&](int slot, const char fr[4][24]) {
        Frame y{};
        for (int r = 0; r < 4; r++) for (int c = 0; c < 24; c++) y[r][c] = fr[r][c];
        h.frames.push_back({slot, y});
    });
    rx.setDmrDecoder(true);
    for (size_t i = 0; i < cu8.size(); i += 16384) {
        rx.onSamples(cu8.data() + i, std::min<size_t>(16384, cu8.size() - i));
        for (auto& e : rx.dmr.poll()) h.ev.push_back(e);
    }
    h.syncs = rx.dmr.syncs();
    return h;
}

// bit `bit` (0-195) of the BPTC block / (0-19) of the slot type of a data burst, sent wrong
static void flipInfo(std::vector<int>& burst, int bit) { burst[(bit < 98 ? 0 : 34) + bit / 2] ^= bit % 2 ? 1 : 2; }
static void flipSlotType(std::vector<int>& burst, int bit) { burst[(bit < 10 ? 49 : 73) + bit / 2] ^= bit % 2 ? 1 : 2; }
// `n` different info bits sent wrong, chosen by `seed`
static void garble(std::vector<int>& burst, unsigned seed, int n) {
    std::mt19937 r(seed);
    std::vector<int> bits(196);
    for (int i = 0; i < 196; i++) bits[i] = i;
    for (int i = 0; i < n; i++) {
        std::swap(bits[i], bits[i + r() % (196 - i)]);
        flipInfo(burst, bits[i]);
    }
}
// A header or terminator whose BPTC block is a code word, but of an LC with another source ID
// (last bit sent wrong) than the checksum was made for: what a few bit errors at the wrong
// places turn a block into. Only the RS(12,9) checksum can tell.
static std::vector<int> otherCodeWord(int cc, int dt, uint32_t dst, uint32_t src, int* errors = nullptr) {
    uint8_t lc[96];
    fullLc(dt, 0, dst, src, lc);
    auto good = bptc(lc);
    lc[71] ^= 1;
    auto info = bptc(lc);
    if (errors) { *errors = 0; for (int i = 0; i < 196; i++) *errors += good[i] != info[i]; }
    return dataBits(info, slotType(cc, dt), 0);
}

// Sample recordings for tests/dmr/dmr_file.cpp, written into `dir`:
//   dmr_repeater.f32 / .wav  discriminator audio (48 kHz mono, float32 / 16 bit) of a repeater:
//       slot 1 a call (TG 262 from 2621234) whose second header has 30 bit errors, with a burst
//       before the terminator that is a foreign BPTC code word and one with a broken slot type;
//       slot 2 a second call (TG 9 from 2635678) that starts while the first one runs
//   PS_DIGIVOICE_438450000_240000_438400000_20260101-120000.cu8  raw I/Q as the app records it:
//       one handheld (MS sourced, TG 9 from 2621234), carrier only during its bursts
static int writeSamples(const std::string& dir) {
    const auto idle = [] { return dataBurst(5, 9, 0, 0, false); };
    std::vector<std::vector<int>> slot1, slot2;
    std::vector<Frame> sent;
    slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
    slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
    garble(slot1.back(), 1, 30);
    for (auto& b : voiceCall(2, sent)) slot1.push_back(b);
    slot1.push_back(otherCodeWord(5, 2, 262, 2621234));
    slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
    for (int b : {0, 3, 9, 15, 17}) flipSlotType(slot1.back(), b);
    slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
    for (int i = 0; i < 6; i++) slot2.push_back(idle());
    slot2.push_back(dataBurst(5, 1, 9, 2635678, false));
    for (auto& b : voiceCall(1, sent)) slot2.push_back(b);
    slot2.push_back(dataBurst(5, 2, 9, 2635678, false));
    while (slot2.size() < slot1.size()) slot2.push_back(idle());
    std::vector<float> x = discriminator(bsSymbols(slot1, slot2));
    FILE* f = fopen((dir + "/dmr_repeater.f32").c_str(), "wb");
    if (!f) return 1;
    fwrite(x.data(), 4, x.size(), f);
    fclose(f);
    f = fopen((dir + "/dmr_repeater.wav").c_str(), "wb");
    if (!f) return 1;
    const uint32_t bytes = (uint32_t)(2 * x.size()), hdr[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16, 0x00010001, 48000, 96000, 0x00100002, 0x61746164, bytes};
    fwrite(hdr, 4, 11, f);
    for (float v : x) { int16_t w = (int16_t)lrintf(v * 3 * 32767); fwrite(&w, 2, 1, f); }
    fclose(f);
    Handheld hh{{}, 1, 300, 0.5};
    hh.bursts.push_back(dataBurst(7, 1, 9, 2621234, false, 2));
    for (auto& b : voiceCall(2, sent, 3)) hh.bursts.push_back(b);
    hh.bursts.push_back(dataBurst(7, 2, 9, 2621234, false, 2));
    std::vector<uint8_t> cu8 = keyed({hh}, AnalogRx::kNarrowRate, -50000, 0.06f / std::sqrt(8.f));
    cu8.resize(std::max<size_t>(cu8.size(), 2 * AnalogRx::kNarrowRate), 127);  // the app plays files from 65536 bytes
    f = fopen((dir + "/PS_DIGIVOICE_438450000_240000_438400000_20260101-120000.cu8").c_str(), "wb");
    if (!f) return 1;
    fwrite(cu8.data(), 1, cu8.size(), f);
    fclose(f);
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--samples") return writeSamples(argv[2]);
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
        for (auto& b : voiceCall(5, sent)) slot1.push_back(b);
        slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(dataBurst(5, 9, 0, 0, false));
        std::vector<int> sym = bsSymbols(slot1, slot2);
        std::vector<double> dev = shape(sym, sps);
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
    // ---- Headers and terminators only with the protocol's error checks (decoder alone, fed with
    // discriminator samples; repeater downlink, call in slot 1, idle bursts in slot 2)
    const auto idle = [] { return dataBurst(5, 9, 0, 0, false); };
    {
        // Both headers and the terminator hit by 30 bit errors each (of 196, far beyond what the
        // BPTC corrects). The patterns are ones where every column of the block still looked
        // correctable: seeds 1 and 14 fail the check of the corrected block, seed 20 corrects
        // into a foreign code word that only the RS checksum exposes. The call must appear
        // without IDs and end by the timeout, not with made-up IDs.
        std::vector<std::vector<int>> slot1, slot2;
        std::vector<Frame> sent;
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        garble(slot1.back(), 1, 30);
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        garble(slot1.back(), 20, 30);
        for (auto& b : voiceCall(2, sent)) slot1.push_back(b);
        slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
        garble(slot1.back(), 14, 30);
        for (int i = 0; i < 12; i++) slot1.push_back(idle());  // 0.7 s: the call times out
        for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(idle());
        Heard h = hear(discriminator(bsSymbols(slot1, slot2)));
        int ids = 0;
        for (auto& e : h.ev) ids += e.src != 0 || e.dst != 0;
        CHECK(h.count(DmrDecoder::Event::Header) == 0 && ids == 0 && h.count(DmrDecoder::Event::VoiceStart) == 1 && h.count(DmrDecoder::Event::VoiceEnd) == 1 &&
              h.exact(1, sent) == (int)sent.size() && h.inSlot(2) == 0,
              "Kopf, Kopf und Ende mit je 30 Bitfehlern: %d Köpfe, %d Meldungen mit Kennungen, %d Beginn, %d Ende, %d von %zu AMBE-Rahmen bitgenau",
              h.count(DmrDecoder::Event::Header), ids, h.count(DmrDecoder::Event::VoiceStart), h.count(DmrDecoder::Event::VoiceEnd), h.exact(1, sent), sent.size());
    }
    {
        // First header and a burst before the real terminator are BPTC code words of an LC with
        // another source ID than their checksum belongs to (a handful of bit errors at the
        // wrong places). Neither may be believed: the header comes from the second, intact
        // burst, the call ends with the real terminator and the right IDs.
        std::vector<std::vector<int>> slot1, slot2;
        std::vector<Frame> sent;
        int errors = 0;
        slot1.push_back(otherCodeWord(5, 1, 262, 2621234, &errors));
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (auto& b : voiceCall(2, sent)) slot1.push_back(b);
        slot1.push_back(otherCodeWord(5, 2, 262, 2621234));
        slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(idle());
        Heard h = hear(discriminator(bsSymbols(slot1, slot2)));
        int right = 0, wrong = 0, ends = 0;
        for (auto& e : h.ev) {
            if (e.kind == DmrDecoder::Event::VoiceStart) continue;
            bool ok = e.slot == 1 && e.dst == 262 && e.src == 2621234 && e.colorCode == 5;
            (ok ? right : wrong)++;
            ends += e.kind == DmrDecoder::Event::VoiceEnd;
        }
        CHECK(right == 2 && wrong == 0 && ends == 1 && h.exact(1, sent) == (int)sent.size(),
              "Kopf und Ende als fremdes BPTC-Codewort (%d Bitfehler, Prüfsumme falsch): %d Meldungen mit richtigen, %d mit falschen Kennungen, %d Ende, %d von %zu AMBE-Rahmen bitgenau",
              errors, right, wrong, ends, h.exact(1, sent), sent.size());
    }
    {
        // Slot type with three bit errors, one of them in the colour code (5 read as 4 without
        // the Golay code), and one with five bit errors: the first is corrected, the second
        // burst is left out although its BPTC block is intact.
        std::vector<std::vector<int>> slot1, slot2;
        std::vector<Frame> sent;
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (int b : {3, 9, 15}) flipSlotType(slot1.back(), b);
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (int b : {0, 3, 9, 15, 17}) flipSlotType(slot1.back(), b);
        for (auto& b : voiceCall(1, sent)) slot1.push_back(b);
        slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(idle());
        Heard h = hear(discriminator(bsSymbols(slot1, slot2)));
        int cc5 = 0, other = 0;
        for (auto& e : h.ev) if (e.kind == DmrDecoder::Event::Header) (e.colorCode == 5 && e.src == 2621234 ? cc5 : other)++;
        CHECK(cc5 == 1 && other == 0, "Slot-Typ mit 3 und mit 5 Bitfehlern: %d Kopf mit Farbcode 5, %d andere Köpfe", cc5, other);
    }
    {
        // Nothing from noise. (1) 60 s without any signal through AnalogRx at 240 kS/s: the time
        // of 2000 bursts. (2) 20000 bursts (10 minutes of one slot) with a perfect data sync but
        // random slot type and payload, as a foreign or collided signal delivers them.
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(-50000);
        rx.setDemod(Demod::NFM, 12500);
        rx.setSquelch(-200.f);
        rx.setDmrDecoder(true);
        std::normal_distribution<float> nd(0, 0.06f);
        std::vector<uint8_t> cu8(65536);
        int events1 = 0;
        for (long left = 60L * AnalogRx::kNarrowRate * 2; left > 0; left -= (long)cu8.size()) {
            for (auto& v : cu8) v = (uint8_t)std::clamp((int)lrint(127.4 + 100 * nd(rng)), 0, 255);
            rx.onSamples(cu8.data(), cu8.size());
            events1 += (int)rx.dmr.poll().size();
            ao.L.clear(); ao.R.clear();
        }
        long syncs1 = rx.dmr.syncs();
        Listener l;
        static const float lv[4] = {1 / 3.f, 1, -1 / 3.f, -1};
        const int kBursts = 20000;
        for (int n = 0; n < kBursts; n++) {
            std::vector<int> sym;
            for (int i = 0; i < 12 + 54; i++) sym.push_back((int)(rng() & 3));
            for (int d : syncDibits(0)) sym.push_back(d);
            for (int i = 0; i < 54; i++) sym.push_back((int)(rng() & 3));
            std::vector<float> x;
            for (int d : sym) x.insert(x.end(), 10, lv[d]);
            l.feed(x);
        }
        int ids = 0;
        for (auto& e : l.h.ev) ids += e.kind != DmrDecoder::Event::VoiceStart;
        CHECK(events1 == 0 && l.h.syncs == kBursts && ids == 0 && l.h.frames.empty(),
              "Nur Rauschen, 60 s: %ld Sync, %d Meldungen; %d Bursts mit Daten-Sync und Zufallsinhalt: %ld Sync, %d Köpfe/Enden",
              syncs1, events1, kBursts, l.h.syncs, ids);
    }
    // ---- Handhelds: no CACH. Voice bursts B-F belong to the slot of their burst A.
    {
        // call of one handheld: header, three superframes, terminator; `dataSync` = index of its
        // data sync word in DmrDecoder::kSync (voice = the next one)
        struct Call { Handheld hh; std::vector<Frame> sent; uint32_t tg, id; };
        auto call = [](int dataSync, int slot, uint32_t tg, uint32_t id, double ferr, double amp) {
            Call c{{{}, slot, ferr, amp}, {}, tg, id};
            c.hh.bursts.push_back(dataBurst(7, 1, tg, id, false, dataSync));
            for (auto& b : voiceCall(3, c.sent, dataSync + 1)) c.hh.bursts.push_back(b);
            c.hh.bursts.push_back(dataBurst(7, 2, tg, id, false, dataSync));
            return c;
        };
        // every frame of the call bit-exact in `slot` and nowhere else, header, one start, one end
        auto good = [](const Heard& h, const Call& c, int slot) {
            int hdr = 0, start = 0, end = 0;
            for (auto& e : h.ev) {
                if (e.slot != slot) continue;
                hdr += e.kind == DmrDecoder::Event::Header && e.dst == c.tg && e.src == c.id && e.colorCode == 7 && e.group;
                start += e.kind == DmrDecoder::Event::VoiceStart;
                end += e.kind == DmrDecoder::Event::VoiceEnd && e.src == c.id;
            }
            return h.exact(slot, c.sent) == (int)c.sent.size() && h.inSlot(slot) == (int)c.sent.size() && hdr == 1 && start == 1 && end == 1;
        };
        const double fs = AnalogRx::kNarrowRate, off = -50000;
        const float noise = 0.06f / std::sqrt(8.f);
        struct Mode { const char* name; int dataSync, slot; };
        for (const Mode& m : {Mode{"Handfunkgerät (MS-Sync)", 2, 1}, Mode{"TDMA-Direktmodus Zeitschlitz 1", 4, 1}, Mode{"TDMA-Direktmodus Zeitschlitz 2", 6, 2}}) {
            Call c = call(m.dataSync, m.slot, 9, 2621234, 300, 0.5);
            Heard h = hearIq(keyed({c.hh}, fs, off, noise), off);
            CHECK(good(h, c, m.slot) && h.inSlot(3 - m.slot) == 0 && (int)h.ev.size() == 3,
                  "%s, Träger nur während der Bursts: %d von %zu AMBE-Rahmen bitgenau in Zeitschlitz %d, %d im anderen, %zu Meldungen",
                  m.name, h.exact(m.slot, c.sent), c.sent.size(), m.slot, h.inSlot(3 - m.slot), h.ev.size());
        }
        // two handhelds at once, one per slot: 6 dB apart in level, 900 Hz apart in frequency
        Call a = call(4, 1, 9, 2621234, 400, 0.5), b = call(6, 2, 20, 2635678, -500, 0.25);
        Heard h = hearIq(keyed({a.hh, b.hh}, fs, off, noise), off);
        CHECK(good(h, a, 1) && good(h, b, 2) && (int)h.ev.size() == 6,
              "TDMA-Direktmodus, zwei Geräte (6 dB und 900 Hz auseinander): %d von %zu in Zeitschlitz 1, %d von %zu in Zeitschlitz 2 bitgenau, %zu Meldungen",
              h.exact(1, a.sent), a.sent.size(), h.exact(2, b.sent), b.sent.size(), h.ev.size());
    }
    {
        // Repeater: call in slot 1, slot 2 sends terminators (hang time of another call). The
        // TACT word before one of them has two bit errors (AT and a parity bit) and "corrects"
        // into slot 1. The rhythm of the bursts says slot 2: the call in slot 1 must go on.
        std::vector<std::vector<int>> slot1, slot2;
        std::vector<Frame> sent;
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (auto& b : voiceCall(2, sent)) slot1.push_back(b);
        slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(dataBurst(5, 2, 20, 2635678, false));
        Heard h = hear(discriminator(bsSymbols(slot1, slot2, {{3, 1u << 0 | 1u << 5}})));
        int foreign = 0, ends = 0;
        for (auto& e : h.ev) {
            foreign += e.src == 2635678;
            ends += e.kind == DmrDecoder::Event::VoiceEnd && e.slot == 1 && e.src == 2621234;
        }
        CHECK(h.exact(1, sent) == (int)sent.size() && h.inSlot(2) == 0 && foreign == 0 && ends == 1 && h.count(DmrDecoder::Event::VoiceStart) == 1,
              "Ende im anderen Zeitschlitz, CACH davor mit 2 Bitfehlern: %d von %zu AMBE-Rahmen bitgenau, %d Meldungen mit fremder Kennung, %d Beginn, %d Ende",
              h.exact(1, sent), sent.size(), foreign, h.count(DmrDecoder::Event::VoiceStart), ends);
    }
    {
        // The constants of this transmitter against the standard (ETSI TS 102 361-1): sync words
        // of table 9.2 as hex, the minimum distance of the Golay(20,8) matrix (table B.11: 8, as it
        // is cut from the extended (24,12,8) code; three bit errors can be corrected), and
        // the RS(12,9) matrix (table B.18) as remainders of x^(11-i) by g(x) = x^3 + 0e x^2 + 38 x + 40
        // (formula B.10), whose roots are alpha, alpha^2, alpha^3 (B.9).
        static const char* const hex[8] = {"DFF57D75DF5D", "755FD7DF75F7", "D5D7F77FD757", "7F7D5DD57DFD",
                                           "F7FDD5DDFD55", "5D577F7757FF", "D7557F5FF7F5", "7DFFD5F55D5F"};
        bool sync = true;
        for (int t = 0; t < 8; t++)
            for (int k = 0; k < 24; k++) {
                int nib = (int)strtol(std::string(1, hex[t][k / 2]).c_str(), nullptr, 16);
                int dibit = (nib >> (k % 2 ? 0 : 2)) & 3;  // 01 = +3, 11 = -3
                sync &= dibit == (DmrDecoder::kSync[t][k] == '1' ? 1 : 3);
            }
        int dmin = 20;
        bool by4 = true;  // rows of the extended Golay(24,12,8) code: every weight is a multiple of 4
        for (int v = 1; v < 256; v++) {
            int w = 0;
            for (int b : slotType(v >> 4, v & 15)) w += b;
            dmin = std::min(dmin, w);
            by4 &= w % 4 == 0;
        }
        const uint8_t g[3] = {0x0E, 0x38, 0x40};
        bool rs = true;
        for (int i = 0; i < 9; i++) {
            uint8_t r[3] = {0, 0, 0};  // remainder of x^(11-i), highest power first
            uint8_t poly[12] = {0};
            poly[i] = 1;
            for (int k = 0; k < 9; k++) {
                uint8_t f = poly[k];
                if (!f) continue;
                poly[k] = 0;
                for (int j = 0; j < 3; j++) poly[k + 1 + j] ^= gfMul(f, g[j]);
            }
            for (int j = 0; j < 3; j++) r[j] = poly[9 + j];
            rs &= r[0] == kRs[i][0] && r[1] == kRs[i][1] && r[2] == kRs[i][2];
        }
        for (uint8_t a = 2, k = 0; k < 3; k++, a = gfMul(a, 2))
            rs &= (uint8_t)(gfMul(gfMul(gfMul(a, a), a), 1) ^ gfMul(gfMul(a, a), g[0]) ^ gfMul(a, g[1]) ^ g[2]) == 0;
        CHECK(sync && dmin == 8 && by4 && rs, "Tabellen des Senders gegen die Norm: Sync-Wörter %s, Golay(20,8) Mindestabstand %d, RS(12,9) %s",
              sync ? "ja" : "nein", dmin, rs ? "ja" : "nein");
    }
    printf(fails ? "DMR TEST FAILED (%d)\n" : "dmr: all checks passed\n", fails);
    return fails ? 1 : 0;
}
