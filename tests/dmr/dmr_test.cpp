// DMR host test: own repeater transmitter (BS downlink, CACH, two time slots). Slot 1 carries a
// call (Voice LC header x2, five voice superframes A-F with random AMBE frames, terminator),
// slot 2 only idle data bursts. 4FSK 4800 Bd, root raised cosine pulses, at 1.92 MS/s -> AnalogRx NFM ->
// DmrDecoder. The bursts follow ETSI TS 102 361-1: slot type with Golay(20,8) parity, Full LC with
// the RS(12,9) checksum under the data type mask, BPTC(196,96), CACH with the TACT word, voice
// bursts B-F with the EMB field and the embedded LC (QR(16,7,6), BPTC with Hamming(16,11,4)
// rows, 5-bit checksum). Not to the standard: the idle bursts carry zeros, the CACH payload
// and the reverse channel payload of burst F are random. Checks talk group / source / colour
// code, call start and end, and that every AMBE frame arrives bit-exact in the right slot.
// Further cases: headers and terminators with bit errors, noise, handhelds without CACH (MS
// sourced, TDMA direct mode in either slot and in both at once, carrier only during the bursts),
// a CACH with bit errors; late entry (no header: colour code and IDs from the embedded
// signalling), embedded LCs that fail a check, voice bursts without embedded signalling;
// calls announced as encrypted (Privacy bit, PI header): flagged, no voice frames; 20 s calls
// with a burst A that cannot be found, a transmitter clock 50 and 100 ppm off, noise, a data
// burst in place of a voice burst, a transmitter that goes without terminator; talker alias
// in its four formats and GPS Info in the embedded LC. Motorola Capacity Plus status and
// neighbour CSBKs (made-up values): rest channel, site, neighbours, busy logical slots of single and
// joined statuses (fragments lost, both slots at once); not from a wrong CRC, another
// feature set or opcode, a single CSBK, two of another colour code or 30 s apart, nor from a
// conventional repeater.
// dmr_test --measure [calls] prints lost bursts and bit error rate against noise and clock
// offset (to compare two versions of the decoder).
// dmr_test --samples <dir> writes sample recordings for dmr_file.cpp instead of testing.
// dmr_test --capacity-plus runs only the Capacity Plus checks.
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

// Full LC (TS 102 361-2 tables 7.1/7.2: FLCO, FID 0, service options, target, source) with the
// RS(12,9) checksum under the data type's mask, as 96 bits
static void fullLc(int dt, int flco, uint32_t dst, uint32_t src, uint8_t lc[96], uint8_t options = 0) {
    uint8_t bytes[12] = {(uint8_t)flco, 0x00, options, (uint8_t)(dst >> 16), (uint8_t)(dst >> 8), (uint8_t)dst, (uint8_t)(src >> 16), (uint8_t)(src >> 8), (uint8_t)src, 0, 0, 0};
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

static std::vector<int> dataBurst(int cc, int dt, uint32_t dst, uint32_t src, bool errors, int sync = 0, uint8_t options = 0) {
    uint8_t lc[96];
    fullLc(dt, 0, dst, src, lc, options);
    auto info = bptc(lc);
    if (errors) { info[17] ^= 1; info[120] ^= 1; }  // two bit errors, BPTC corrects them
    return dataBits(info, slotType(cc, dt), sync);
}

// Privacy bit of the service options (TS 102 361-2 table 7.11)
static const uint8_t kPrivacy = 0x40;
// PI header (TS 102 361-1 clause 5.1.2.1; data type 0, table 9.22): 10 octets whose meaning
// the standard leaves open (here: 21 01 02 and a counter, as a manufacturer might put
// algorithm, key number and initialisation vector) and the CRC-CCITT of clause B.3.8 under
// the mask 6969 (table B.21); `crcOff` is added to the CRC
static std::vector<int> piHeader(int cc, int sync = 0, int crcOff = 0) {
    uint8_t bytes[12] = {0x21, 0x01, 0x02, 0x00, 0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x01, 0, 0};
    // FH(x) = (x^16 M(x) mod GH(x)) + IH(x), bit by bit: GH = x^16 + x^12 + x^5 + 1 (B.18)
    unsigned rem = 0;
    for (int i = 0; i < 80 + 16; i++) {
        const unsigned in = i < 80 ? (bytes[i / 8] >> (7 - i % 8)) & 1u : 0u;
        rem = rem << 1 | in;
        if (rem & 0x10000) rem ^= 0x11021;
    }
    const unsigned crc = ((rem ^ 0xFFFF) ^ 0x6969) + (unsigned)crcOff;
    bytes[10] = (uint8_t)(crc >> 8);
    bytes[11] = (uint8_t)crc;
    uint8_t d[96];
    for (int b = 0; b < 12; b++) for (int i = 0; i < 8; i++) d[8 * b + i] = (bytes[b] >> (7 - i)) & 1;
    return dataBits(bptc(d), slotType(cc, 0), sync);
}

static Frame randomFrame() {
    Frame f{};
    for (int t = 0; t < 36; t++) {
        f[DmrDecoder::rW[t]][DmrDecoder::rX[t]] = (char)(rng() & 1);
        f[DmrDecoder::rY[t]][DmrDecoder::rZ[t]] = (char)(rng() & 1);
    }
    return f;
}

// ---- Embedded signalling of voice bursts B-F (TS 102 361-1 clauses 6.1, 7.1.3)
// Quadratic residue (16,7,6) generator matrix, table B.12 (7 EMB bits, 9 parity bits)
static const char* const kQr[7] = {"1000000001001111", "0100000100011110", "0010000110110111", "0001000111100010",
                                   "0000100111001001", "0000010011100101", "0000001001110011"};
// Hamming (16,11,4) generator matrix, table B.16
static const char* const kH1611[11] = {"1000000000010011", "0100000000011010", "0010000000011111", "0001000000011100",
                                       "0000100000001110", "0000010000010101", "0000001000001011", "0000000100010110",
                                       "0000000010011001", "0000000001001101", "0000000000100111"};
// the 16 EMB bits (table 9.3): colour code, PI, LCSS and their parity, first bit first
static std::vector<int> embBits(int cc, int pi, int lcss) {
    std::vector<int> e(16, 0);
    int v = cc << 3 | pi << 2 | lcss;
    for (int i = 0; i < 7; i++)
        if ((v >> (6 - i)) & 1) for (int j = 0; j < 16; j++) e[j] ^= kQr[i][j] - '0';
    return e;
}
// 9 octets of Full LC (TS 102 361-2 tables 7.1/7.2): FLCO, FID 0, service options, target, source
using Lc9 = std::array<uint8_t, 9>;
static Lc9 lc9(int flco, uint32_t dst, uint32_t src, uint8_t options = 0) {
    return {(uint8_t)flco, 0, options, (uint8_t)(dst >> 16), (uint8_t)(dst >> 8), (uint8_t)dst, (uint8_t)(src >> 16), (uint8_t)(src >> 8), (uint8_t)src};
}
// Embedded LC (clause B.2.1, figure B.3): 72 LC bits and the 5-bit checksum (formula B.26, plus
// `csOff` to send a wrong one) in 7 rows with Hamming(16,11,4) parity, a row of column parity,
// read out column by column: 128 bits, 32 per burst B-E
static std::array<uint8_t, 128> embLc(const Lc9& lc, int csOff = 0) {
    int sum = 0;
    uint8_t bits[72], m[8][16] = {};
    for (int i = 0; i < 9; i++) { sum += lc[i]; for (int j = 0; j < 8; j++) bits[8 * i + j] = (lc[i] >> (7 - j)) & 1; }
    const int cs = (sum % 31 + csOff) % 32;
    for (int r = 0, k = 0; r < 7; r++) {
        uint8_t info[11];
        for (int c = 0; c < 11; c++) info[c] = (r >= 2 && c == 10) ? (cs >> (6 - r)) & 1 : bits[k++];
        for (int c = 0; c < 11; c++) if (info[c]) for (int j = 0; j < 16; j++) m[r][j] ^= kH1611[c][j] - '0';
    }
    for (int c = 0; c < 16; c++) for (int r = 0; r < 7; r++) m[7][c] ^= m[r][c];
    std::array<uint8_t, 128> out;
    for (int c = 0; c < 16; c++) for (int r = 0; r < 8; r++) out[8 * c + r] = m[r][c];
    return out;
}
// the 24 dibits between the halves of a voice burst: EMB (8 bits) | payload (32) | EMB (8), figure 6.4
static std::vector<int> centre(int cc, int pi, int lcss, const uint8_t* payload) {
    std::vector<int> e = embBits(cc, pi, lcss), bits(e.begin(), e.begin() + 8), d;
    for (int i = 0; i < 32; i++) bits.push_back(payload ? payload[i] : 0);
    bits.insert(bits.end(), e.begin() + 8, e.end());
    for (int i = 0; i < 48; i += 2) d.push_back(bits[i] << 1 | bits[i + 1]);
    return d;
}
// bit `bit` (0-47) of the centre field of a voice burst sent wrong: 0-7 and 40-47 EMB, 8-39 payload
static void flipCentre(std::vector<int>& burst, int bit) { burst[54 + bit / 2] ^= bit % 2 ? 1 : 2; }

// What the voice bursts of a call carry where burst A has its sync
struct Emb {
    int cc;
    Lc9 lc;
    // Burst F: false = Null message (annex D.1; MS sourced, clause 7.1.3.2), true = reverse
    // channel signalling for the other slot (PI = 1, random payload; BS sourced, 7.1.3.1)
    bool rc = false;
    int csOff = 0;        // added to the checksum of the embedded LC
    bool single = false;  // bursts B-E: single fragments (LCSS 0) with random payload instead of the LC
    // further LCs sent in turn with `lc`, one per superframe (talker alias, GPS Info): the
    // first superframe carries `lc`, the next more[0] ...
    std::vector<Lc9> more;
};
// Talker alias LCs (TS 102 361-2 tables 7.4, 7.5): header with format, length in code units
// and the first data bits, then as many blocks as the code units need; `units` are 7-bit
// characters (format 0), octets (1 = ISO 8859, 2 = UTF-8) or 16-bit units (3 = UTF-16BE)
static std::vector<Lc9> aliasLcs(int format, const std::vector<unsigned>& units) {
    std::vector<uint8_t> bits;
    auto put = [&](unsigned v, int n) { for (int i = n - 1; i >= 0; i--) bits.push_back((v >> i) & 1); };
    put((unsigned)format, 2);
    put((unsigned)units.size(), 5);
    if (format != 0) put(0, 1);  // reserved
    for (unsigned u : units) put(u, format == 0 ? 7 : format == 3 ? 16 : 8);
    while (bits.size() % 56) bits.push_back(0);
    std::vector<Lc9> out;
    for (size_t p = 0; p < bits.size() / 56; p++) {
        Lc9 lc = {(uint8_t)(4 + p), 0};
        for (int i = 0; i < 56; i++) lc[2 + i / 8] |= (uint8_t)(bits[56 * p + i] << (7 - i % 8));
        out.push_back(lc);
    }
    return out;
}
static std::vector<unsigned> unitsOf(const std::string& s) {
    std::vector<unsigned> u;
    for (char ch : s) u.push_back((uint8_t)ch);
    return u;
}
// GPS Info LC (table 7.3): position error (table 7.24), longitude in 360/2^25 degrees, latitude
// in 180/2^24 degrees, two's complement
static Lc9 gpsLc(int error, double lat, double lon) {
    const uint32_t lo = (uint32_t)lround(lon / 360 * 33554432) & 0x1FFFFFF, la = (uint32_t)lround(lat / 180 * 16777216) & 0xFFFFFF;
    return {8, 0, (uint8_t)(error << 1 | lo >> 24), (uint8_t)(lo >> 16), (uint8_t)(lo >> 8), (uint8_t)lo, (uint8_t)(la >> 16), (uint8_t)(la >> 8), (uint8_t)la};
}
static Emb emb(int cc, uint32_t dst, uint32_t src, int flco = 0, uint8_t options = 0) { return {cc, lc9(flco, dst, src, options)}; }

// `centre` = the 24 dibits in place of the sync; without it they are random (no valid EMB)
static std::vector<int> voiceBurst(bool sync, const Frame& a, const Frame& b, const Frame& c, int syncType = 1, const std::vector<int>* centre = nullptr) {
    auto enc = [](const Frame& f, int t) { return f[DmrDecoder::rW[t]][DmrDecoder::rX[t]] << 1 | f[DmrDecoder::rY[t]][DmrDecoder::rZ[t]]; };
    std::vector<int> v;
    for (int t = 0; t < 36; t++) v.push_back(enc(a, t));
    for (int t = 0; t < 18; t++) v.push_back(enc(b, t));
    if (sync) for (int d : syncDibits(syncType)) v.push_back(d);
    else for (int i = 0; i < 24; i++) { int r = (int)(rng() & 3); v.push_back(centre ? (*centre)[i] : r); }  // embedded signalling
    for (int t = 18; t < 36; t++) v.push_back(enc(b, t));
    for (int t = 0; t < 36; t++) v.push_back(enc(c, t));
    return v;
}

// Voice superframes A-F with random AMBE frames; the frames are appended to `sent`. With `e`
// bursts B-E carry the embedded LC and burst F a single fragment; without it the 48 bits are
// random as in a transmitter that sends no embedded signalling at all.
static std::vector<std::vector<int>> voiceCall(int superframes, std::vector<Frame>& sent, int syncType = 1, const Emb* e = nullptr) {
    std::vector<std::vector<int>> bursts;
    std::mt19937 r2(77);  // payload of single fragments: not from rng, the frames stay those of the earlier tests
    for (int sf = 0; sf < superframes; sf++)
        for (int b = 0; b < 6; b++) {
            Frame x = randomFrame(), y = randomFrame(), z = randomFrame();
            sent.push_back(x); sent.push_back(y); sent.push_back(z);
            std::vector<int> c;
            if (e && b > 0) {
                uint8_t rnd[32];
                for (auto& v : rnd) v = r2() & 1;
                static const int kLcss[6] = {0, 1, 3, 3, 2, 0};  // table 9.20
                if (b == 5) c = centre(e->cc, e->rc, 0, e->rc ? rnd : nullptr);
                else if (e->single) c = centre(e->cc, 0, 0, rnd);
                else {
                    const size_t turn = (size_t)sf % (1 + e->more.size());
                    c = centre(e->cc, 0, kLcss[b], embLc(turn ? e->more[turn - 1] : e->lc, e->csOff).data() + 32 * (b - 1));
                }
            }
            bursts.push_back(voiceBurst(b == 0, x, y, z, syncType, e && b > 0 ? &c : nullptr));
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

// Pulse of the transmitter. ETSI TS 102 361-1 clause 10.2.2.2: the impulses of the symbols go
// through a square root raised cosine filter (formula 14: flat to 1920 Hz, zero from 2880 Hz,
// i.e. roll-off 0.2 at 4800 Bd) before the frequency modulator; the other root is the
// receiver's. gPulse = 1 sends the whole raised cosine instead, as this test did before the
// decoder had its filter (a signal that needs no receive filter; dmr_test --measure n rc).
static int gPulse = 0;
// root raised cosine of roll-off a, t in symbols; its own convolution is the raised cosine with peak 1
static double rrc(double t, double a = 0.2) {
    if (std::fabs(t) < 1e-9) return 1 - a + 4 * a / M_PI;
    if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-9)
        return a / std::sqrt(2.0) * ((1 + 2 / M_PI) * sin(M_PI / (4 * a)) + (1 - 2 / M_PI) * cos(M_PI / (4 * a)));
    return (sin(M_PI * t * (1 - a)) + 4 * a * t * cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - 16 * a * a * t * t));
}
// dibit -> deviation in Hz at `sps` samples per symbol (pulses of +-8 symbols); `lead` and
// `trail` symbols without deviation around them
static std::vector<double> shape(const std::vector<int>& sym, double sps, int lead = 0, int trail = 0) {
    size_t ns = (size_t)((sym.size() + lead + trail) * sps);
    std::vector<double> dev(ns, 0.0);
    for (size_t s = 0; s < sym.size(); s++) {
        static const double lv[4] = {1, 3, -1, -3};
        double c = (s + lead + 0.5) * sps;
        for (long i = (long)(c - 8 * sps); i <= (long)(c + 8 * sps); i++) {
            if (i < 0 || i >= (long)ns) continue;
            double t = (i - c) / sps, a = 0.2, p;
            if (gPulse == 0) {
                p = rrc(t);
            } else {
                double sinc = std::fabs(t) < 1e-9 ? 1 : sin(M_PI * t) / (M_PI * t);
                double den = 1 - 4 * a * a * t * t;
                p = std::fabs(den) < 1e-6 ? M_PI / 4 * sinc : sinc * cos(M_PI * a * t) / den;
            }
            dev[i] += lv[sym[s]] * 648.0 * p;
        }
    }
    return dev;
}
// the same straight for the decoder, without noise: +-3 = +-1
static std::vector<float> baseband(const std::vector<int>& sym, int lead = 0, int trail = 0) {
    std::vector<float> x;
    for (double d : shape(sym, 10, lead, trail)) x.push_back((float)(d / 1944));
    return x;
}

// what the NFM discriminator of AnalogRx delivers at 48 kHz for these symbols (1.0 = 10 kHz)
// `ppm`: the transmitter's symbol clock against the receiver's sample clock (+ = slower symbols)
static std::vector<float> discriminator(const std::vector<int>& sym, float noise = 0.003f, double ppm = 0) {
    std::normal_distribution<float> nd(0, noise);
    std::vector<float> x;
    for (double d : shape(sym, 10 * (1 + ppm * 1e-6))) x.push_back((float)(d / 10000) + nd(rng));
    return x;
}

// what a decoder makes of discriminator samples
struct Heard {
    std::vector<std::pair<int, Frame>> frames;
    std::vector<DmrDecoder::Event> ev;
    std::vector<long> at;                // sample (48 kHz) by which each event had come, in 10 ms steps
    std::vector<DmrDecoder::Burst> tr;   // the decoder's trace
    long syncs = 0;
    int traced(DmrDecoder::Burst::Result r) const { int n = 0; for (auto& b : tr) n += b.result == r; return n; }
    int embs(DmrDecoder::Burst::Emb e) const { int n = 0; for (auto& b : tr) n += b.result == DmrDecoder::Burst::Voice && b.emb == e; return n; }
    // Header events: with these IDs and colour code / with other IDs / with the colour code alone
    struct Headers { int right = 0, wrong = 0, ccOnly = 0; long firstCc = -1, firstIds = -1; };
    Headers headers(int cc, uint32_t dst, uint32_t src) const {
        Headers n;
        for (size_t i = 0; i < ev.size(); i++) {
            const auto& e = ev[i];
            if (e.kind != DmrDecoder::Event::Header) continue;
            if (e.colorCode == cc && n.firstCc < 0) n.firstCc = at[i];
            if (e.src == 0 && e.dst == 0) { (e.colorCode == cc ? n.ccOnly : n.wrong)++; continue; }
            const bool ok = e.colorCode == cc && e.dst == dst && e.src == src;
            (ok ? n.right : n.wrong)++;
            if (ok && n.firstIds < 0) n.firstIds = at[i];
        }
        return n;
    }
    long first(DmrDecoder::Event::Kind k) const { for (size_t i = 0; i < ev.size(); i++) if (ev[i].kind == k) return at[i]; return -1; }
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
        dec.setTrace([this](const DmrDecoder::Burst& b) { h.tr.push_back(b); });
        dec.reset();
    }
    long fed = 0;
    void feed(const std::vector<float>& x, size_t from = 0) {
        for (size_t i = from; i < x.size(); i += 480) {
            const size_t n = std::min<size_t>(480, x.size() - i);
            dec.feed(x.data() + i, n);
            fed += (long)n;
            for (auto& e : dec.poll()) { h.ev.push_back(e); h.at.push_back(fed); }
        }
        h.syncs = dec.syncs();
    }
};
// `from`: the receiver is switched on at this sample
static Heard hear(const std::vector<float>& x, size_t from = 0) {
    Listener l;
    l.feed(x, from);
    return l.h;
}
// first sample of burst `i` of slot 1 in what discriminator(bsSymbols()) delivers
static size_t bsBurstAt(size_t i) { return (300 + 288 * i + 12) * 10; }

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
            if (h.bursts[f].empty()) continue;  // not sent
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
    h.at.assign(h.ev.size(), 0);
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

// How well a long call comes through: a repeater call of `superframes` (slot 2 idle) with the
// transmitter clock `ppm` off, discriminator noise `noise`; `noSync` = these superframes are
// sent with a burst A whose sync word has 6 of its 24 symbols wrong (not found by the decoder);
// `data` = these voice bursts (counted from the first) are replaced by a data burst whose slot
// type has five bit errors; `tail` = random symbols sent after the last voice burst instead
// of a terminator and idle bursts (the transmitter has gone, another signal is on the channel).
// Every voice burst the decoder hands out is matched to the burst sent at that time.
// gIq = true: the same call as u8 I/Q at 240 kS/s through AnalogRx NFM (12.5 kHz) as on a fixed
// channel in the app, `noise` then on I and Q (carrier 0.5): the discriminator noise is what
// the channel filter and the FM demodulator make of it, not white.
static bool gIq = false;
static float gNoise = 1;  // dmr_test --measure: factor on every noise level
struct Quality {
    int bursts = 0, lost = 0;     // voice bursts sent / of them not handed out
    long bits = 0, errors = 0;    // AMBE bits handed out / of them wrong
    int headers = 0, lcs = 0;     // Header events with the right IDs, embedded LCs accepted
    int extra = 0;                // bursts handed out where none was sent
    int dropped = 0, ends = 0;    // bursts read but not handed out (not confirmed), VoiceEnd events
    Quality& operator+=(const Quality& o) {
        bursts += o.bursts; lost += o.lost; bits += o.bits; errors += o.errors; headers += o.headers; lcs += o.lcs; extra += o.extra;
        dropped += o.dropped; ends += o.ends;
        return *this;
    }
    double lostPct() const { return 100.0 * lost / std::max(bursts, 1); }
    double ber() const { return 100.0 * errors / std::max(bits, 1L); }
};
static Quality quality(int superframes, double ppm, float noise, const std::vector<int>& noSync = {}, const std::vector<int>& data = {}, int tail = 0, unsigned tailSeed = 1) {
    noise *= gNoise;
    const bool header = true;
    const Emb e = {5, lc9(0, 262, 2621234), true};
    std::vector<std::vector<int>> slot1, slot2;
    std::vector<Frame> sent;
    if (header) slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
    const int lead = (int)slot1.size();
    for (auto& b : voiceCall(superframes, sent, 1, &e)) slot1.push_back(b);
    for (int sf : noSync) for (int k : {1, 5, 9, 13, 17, 21}) slot1[lead + 6 * sf][54 + k] ^= 2;
    for (int n : data) {
        slot1[lead + n] = dataBurst(5, 9, 0, 0, false);
        for (int b : {0, 3, 9, 15, 17}) flipSlotType(slot1[lead + n], b);
    }
    if (!tail) slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
    for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(dataBurst(5, 9, 0, 0, false));
    std::vector<int> sym = bsSymbols(slot1, slot2);
    std::mt19937 tr(tailSeed);
    for (int i = 0; i < tail; i++) sym.push_back((int)(tr() & 3));
    const double sps = 10 * (1 + ppm * 1e-6);
    Quality q;
    AudioOut ao;
    AnalogRx rx(ao);
    DmrDecoder own;
    DmrDecoder& dec = gIq ? rx.dmr : own;
    q.bursts = 6 * superframes - (int)data.size();
    std::vector<char> got(6 * superframes, 0);
    for (int n : data) got[n] = 1;
    long at = -1;
    int nth = 0;
    dec.setTrace([&](const DmrDecoder::Burst& b) {
        if (b.result == DmrDecoder::Burst::Voice) { at = b.syncEnd; nth = 0; }
#ifdef DMR_DECODER_CHAIN
        q.dropped += b.result == DmrDecoder::Burst::Voice && b.dropped;
#endif
        q.lcs += b.result == DmrDecoder::Burst::EmbLc && b.dst == 262 && b.src == 2621234;
    });
    dec.setVoiceSink([&](int slot, const char fr[4][24]) {
        // sync end of voice burst n of slot 1: symbol 300 + 288 (lead + n) + 12 + 78
        const long n = lround((at / sps - 390) / 288) - lead;
        const int f = nth++;
        if (slot != 1 || n < 0 || n >= (long)got.size()) { q.extra += f == 0; return; }
        got[n] = 1;
        const Frame& want = sent[3 * n + f];
        for (int t = 0; t < 36; t++) {
            q.errors += fr[DmrDecoder::rW[t]][DmrDecoder::rX[t]] != want[DmrDecoder::rW[t]][DmrDecoder::rX[t]];
            q.errors += fr[DmrDecoder::rY[t]][DmrDecoder::rZ[t]] != want[DmrDecoder::rY[t]][DmrDecoder::rZ[t]];
        }
        q.bits += 72;
    });
    auto events = [&] {
        for (auto& ev : dec.poll()) {
            q.headers += ev.kind == DmrDecoder::Event::Header && ev.dst == 262 && ev.src == 2621234;
            q.ends += ev.kind == DmrDecoder::Event::VoiceEnd;
        }
    };
    if (gIq) {
        const double fs = AnalogRx::kNarrowRate, off = -50000;
        std::normal_distribution<float> nd(0, noise);
        std::vector<uint8_t> cu8;
        double ph = 0;
        for (double d : shape(sym, 5 * sps)) {
            ph += 2 * M_PI * (off + 300 + d) / fs;
            cu8.push_back((uint8_t)std::clamp((int)lrint(127.4 + 100 * (0.5 * cos(ph) + nd(rng))), 0, 255));
            cu8.push_back((uint8_t)std::clamp((int)lrint(127.4 + 100 * (0.5 * sin(ph) + nd(rng))), 0, 255));
        }
        rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(off);
        rx.setDemod(Demod::NFM, 12500);
        rx.setSquelch(-200.f);
        rx.setDmrDecoder(true);
        for (size_t i = 0; i < cu8.size(); i += 16384) {
            rx.onSamples(cu8.data() + i, std::min<size_t>(16384, cu8.size() - i));
            ao.L.clear(); ao.R.clear();
            events();
        }
    } else {
        const std::vector<float> x = discriminator(sym, noise, ppm);
        dec.reset();
        for (size_t i = 0; i < x.size(); i += 480) {
            dec.feed(x.data() + i, std::min<size_t>(480, x.size() - i));
            events();
        }
    }
    for (char g : got) q.lost += !g;
    return q;
}

// dmr_test --measure [calls [rrc|rc [noise factor]]]: table of lost voice bursts and bit error
// rate of 20 s calls against noise and transmitter clock offset, through AnalogRx and straight
// into the decoder (not a pass/fail test; to compare two decoders)
static int measureTable(int calls) {
    printf("%s pulses. %d x 20 s call (55 superframes, 330 voice bursts): lost bursts %% / bit errors in the others %%\n", gPulse ? "Raised cosine" : "Root raised cosine", calls);
    // through AnalogRx: noise on I and Q for a carrier of 0.5
    gIq = true;
    printf("%-8s", "I/Q");
    for (int ppm : {0, 50, -50, 100, -100}) printf("  %+4d ppm      ", ppm);
    printf("  (I/Q at 240 kS/s through AnalogRx NFM 12.5 kHz)\n");
    for (float noise : {0.021f, 0.10f, 0.14f, 0.18f, 0.22f, 0.26f}) {
        printf("%-8.3f", noise);
        for (int ppm : {0, 50, -50, 100, -100}) {
            Quality q;
            for (int i = 0; i < calls; i++) q += quality(55, ppm, noise);
            printf("  %5.1f / %5.2f ", q.lostPct(), q.ber());
        }
        printf("\n");
    }
    gIq = false;
    printf("%-8s", "noise");
    for (int ppm : {0, 50, -50, 100, -100}) printf("  %+4d ppm      ", ppm);
    printf("\n");
    for (float noise : {0.003f, 0.02f, 0.03f, 0.04f, 0.05f, 0.06f}) {
        printf("%-8.3f", noise);
        for (int ppm : {0, 50, -50, 100, -100}) {
            Quality q;
            for (int i = 0; i < calls; i++) q += quality(55, ppm, noise);
            printf("  %5.1f / %5.2f ", q.lostPct(), q.ber());
        }
        printf("\n");
    }
    printf("300 Voice LC headers each (found by their sync / verified):");
    for (float noise : {0.03f, 0.04f, 0.05f, 0.06f, 0.07f}) {
        std::vector<std::vector<int>> slot1, slot2;
        for (int i = 0; i < 300 * calls; i++) { slot1.push_back(dataBurst(5, 1, 262, 2621234, false)); slot2.push_back(dataBurst(5, 9, 0, 0, false)); }
        Heard h = hear(discriminator(bsSymbols(slot1, slot2), noise * gNoise));
        int found = 0;
        for (auto& b : h.tr) found += b.slot == 1 && b.sync == 0;
        printf("  %.2f: %d / %d", noise, found / calls, h.headers(5, 262, 2621234).right / calls);
    }
    printf("\n");
    printf("burst A of every third superframe without a findable sync (18 of 55), 0 ppm\n");
    std::vector<int> third;
    for (int sf = 1; sf < 55; sf += 3) third.push_back(sf);
    for (float noise : {0.003f, 0.03f, 0.04f}) {
        Quality q;
        for (int i = 0; i < calls; i++) q += quality(55, 0, noise, third);
        printf("%-8.3f  %5.1f / %5.2f   embedded LCs %d of %d\n", noise, q.lostPct(), q.ber(), q.lcs, 55 * calls);
    }
    return 0;
}

// Sample recordings for tests/dmr/dmr_file.cpp, written into `dir`:
//   dmr_repeater.f32 / .wav  discriminator audio (48 kHz mono, float32 / 16 bit) of a repeater:
//       slot 1 a call (TG 262 from 2621234) whose second header has 30 bit errors, with a burst
//       before the terminator that is a foreign BPTC code word and one with a broken slot type;
//       slot 2 a second call (TG 9 from 2635678) that starts while the first one runs
//   dmr_late_entry.f32  the same repeater heard from the middle of the first call's first
//       superframe on: no header of that call
//   dmr_weak_100ppm.f32  a repeater call of 6 s (TG 262 from 2621234) with noise 0.125 on the
//       discriminator and a transmitter clock 100 ppm off: some of the sync words are not
//       found by the search
//   dmr_alias_gps.f32  a repeater call (TG 262 from 2621234) whose superframes carry in turn the
//       group call LC, the talker alias "DL1ABC Erika Mustermann" (header and two blocks) and
//       GPS Info (52.52 N, 13.405 E)
//   dmr_encrypted.f32  a repeater: slot 1 a call announced as encrypted (Privacy bit in the LC
//       and a PI header; TG 262 from 2621234), then an open one; slot 2 an open call (TG 9)
//   PS_DIGIVOICE_438450000_240000_438400000_20260101-120000.cu8  raw I/Q as the app records it:
//       one handheld (MS sourced, TG 9 from 2621234), carrier only during its bursts
static int writeSamples(const std::string& dir) {
    const auto idle = [] { return dataBurst(5, 9, 0, 0, false); };
    std::vector<std::vector<int>> slot1, slot2;
    std::vector<Frame> sent;
    slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
    slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
    garble(slot1.back(), 1, 30);
    const Emb e1 = {5, lc9(0, 262, 2621234), true}, e2 = {5, lc9(0, 9, 2635678), true}, e3 = emb(7, 9, 2621234);
    for (auto& b : voiceCall(2, sent, 1, &e1)) slot1.push_back(b);
    slot1.push_back(otherCodeWord(5, 2, 262, 2621234));
    slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
    for (int b : {0, 3, 9, 15, 17}) flipSlotType(slot1.back(), b);
    slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
    for (int i = 0; i < 6; i++) slot2.push_back(idle());
    slot2.push_back(dataBurst(5, 1, 9, 2635678, false));
    for (auto& b : voiceCall(1, sent, 1, &e2)) slot2.push_back(b);
    slot2.push_back(dataBurst(5, 2, 9, 2635678, false));
    while (slot2.size() < slot1.size()) slot2.push_back(idle());
    std::vector<float> x = discriminator(bsSymbols(slot1, slot2));
    FILE* f = fopen((dir + "/dmr_repeater.f32").c_str(), "wb");
    if (!f) return 1;
    fwrite(x.data(), 4, x.size(), f);
    fclose(f);
    f = fopen((dir + "/dmr_late_entry.f32").c_str(), "wb");
    if (!f) return 1;
    fwrite(x.data() + bsBurstAt(2 + 3), 4, x.size() - bsBurstAt(2 + 3), f);
    fclose(f);
    {
        std::vector<std::vector<int>> s1, s2;
        const Emb enc = {5, lc9(0, 262, 2621234, kPrivacy), true};
        s1.push_back(dataBurst(5, 1, 262, 2621234, false, 0, kPrivacy));
        s1.push_back(piHeader(5));
        for (auto& b : voiceCall(2, sent, 1, &enc)) s1.push_back(b);
        s1.push_back(dataBurst(5, 2, 262, 2621234, false, 0, kPrivacy));
        s1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (auto& b : voiceCall(1, sent, 1, &e1)) s1.push_back(b);
        s1.push_back(dataBurst(5, 2, 262, 2621234, false));
        s2.push_back(dataBurst(5, 1, 9, 2635678, false));
        for (auto& b : voiceCall(2, sent, 1, &e2)) s2.push_back(b);
        s2.push_back(dataBurst(5, 2, 9, 2635678, false));
        while (s2.size() < s1.size()) s2.push_back(idle());
        std::vector<float> y = discriminator(bsSymbols(s1, s2));
        f = fopen((dir + "/dmr_encrypted.f32").c_str(), "wb");
        if (!f) return 1;
        fwrite(y.data(), 4, y.size(), f);
        fclose(f);
    }
    {
        std::vector<std::vector<int>> s1, s2;
        s1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (auto& b : voiceCall(16, sent, 1, &e1)) s1.push_back(b);
        s1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < s1.size(); i++) s2.push_back(idle());
        std::vector<float> y = discriminator(bsSymbols(s1, s2), 0.125f, 100);
        f = fopen((dir + "/dmr_weak_100ppm.f32").c_str(), "wb");
        if (!f) return 1;
        fwrite(y.data(), 4, y.size(), f);
        fclose(f);
    }
    {
        std::vector<std::vector<int>> s1, s2;
        Emb ea = e1;
        ea.more = aliasLcs(0, unitsOf("DL1ABC Erika Mustermann"));
        ea.more.push_back(gpsLc(1, 52.52, 13.405));
        s1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (auto& b : voiceCall(7, sent, 1, &ea)) s1.push_back(b);
        s1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < s1.size(); i++) s2.push_back(idle());
        std::vector<float> y = discriminator(bsSymbols(s1, s2));
        f = fopen((dir + "/dmr_alias_gps.f32").c_str(), "wb");
        if (!f) return 1;
        fwrite(y.data(), 4, y.size(), f);
        fclose(f);
    }
    f = fopen((dir + "/dmr_repeater.wav").c_str(), "wb");
    if (!f) return 1;
    const uint32_t bytes = (uint32_t)(2 * x.size()), hdr[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16, 0x00010001, 48000, 96000, 0x00100002, 0x61746164, bytes};
    fwrite(hdr, 4, 11, f);
    for (float v : x) { int16_t w = (int16_t)lrintf(v * 3 * 32767); fwrite(&w, 2, 1, f); }
    fclose(f);
    Handheld hh{{}, 1, 300, 0.5};
    hh.bursts.push_back(dataBurst(7, 1, 9, 2621234, false, 2));
    for (auto& b : voiceCall(2, sent, 3, &e3)) hh.bursts.push_back(b);
    hh.bursts.push_back(dataBurst(7, 2, 9, 2621234, false, 2));
    std::vector<uint8_t> cu8 = keyed({hh}, AnalogRx::kNarrowRate, -50000, 0.06f / std::sqrt(8.f));
    cu8.resize(std::max<size_t>(cu8.size(), 2 * AnalogRx::kNarrowRate), 127);  // the app plays files from 65536 bytes
    f = fopen((dir + "/PS_DIGIVOICE_438450000_240000_438400000_20260101-120000.cu8").c_str(), "wb");
    if (!f) return 1;
    fwrite(cu8.data(), 1, cu8.size(), f);
    fclose(f);
    return 0;
}

// A call while the sample count passes 2^31 and 2^32 (12 h 25 min and 24 h 51 min after the
// decoder was switched on): decoded as at the start. With 32-bit positions the count wraps there
// and the history is written outside its buffer; run_all.sh builds this case once more with every
// `long` of the decoder made 32 bits and the sanitizers on (dmr_test --wrap).
static void wrapTest() {
    std::vector<std::vector<int>> slot1, slot2;
    std::vector<Frame> sent;
    slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
    const Emb e5 = {5, lc9(0, 262, 2621234), true};
    for (auto& b : voiceCall(3, sent, 1, &e5)) slot1.push_back(b);
    slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
    for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(dataBurst(5, 9, 0, 0, false));
    const std::vector<float> x = discriminator(bsSymbols(slot1, slot2));
    for (int64_t limit : {(int64_t)1 << 31, (int64_t)1 << 32}) {
        Listener l;
        // the limit is passed in the middle of the call
        l.dec.skipForTest(limit - (int64_t)x.size() / 2);
        l.feed(x);
        const Heard& h = l.h;
        const auto hd = h.headers(5, 262, 2621234);
        CHECK(h.exact(1, sent) == (int)sent.size() && h.inSlot(2) == 0 && hd.right >= 1 && hd.wrong == 0 && h.count(DmrDecoder::Event::VoiceEnd) == 1,
              "Zähler über 2^%d Abtastwerte: %d von %zu AMBE-Rahmen bitgenau, Kopf %d, Ende %d",
              limit == ((int64_t)1 << 31) ? 31 : 32, h.exact(1, sent), sent.size(), hd.right, h.count(DmrDecoder::Event::VoiceEnd));
    }
}

// The speech output counts the samples since the last speech frame. 13 h of a digital voice
// mode without a call passes 2^31 of them (overflow of a 32-bit long on armeabi-v7a); afterwards a
// short transmission is still played at its end (run_all.sh: also with `long` made 32 bits).
static void voiceQuietTest() {
    VoiceOut v;
    std::vector<float> out(VoiceOut::kRate);
    const int64_t total = ((int64_t)1 << 31) + 5 * VoiceOut::kRate;
    for (int64_t done = 0; done < total; done += (int64_t)out.size()) v.pull(out.data(), out.size());
    std::vector<float> pcm(VoiceOut::kFrame);
    for (int i = 0; i < VoiceOut::kFrame; i++) pcm[i] = 1000.f * (float)std::sin(0.3 * i);
    v.push(pcm.data());
    size_t played = 0;
    for (int i = 0; i < 20; i++) played += v.pull(out.data(), 960) ? 960 : 0;  // 0.4 s
    CHECK(played > 0 && v.buffered() == 0 && v.underruns() == 0,
          "Sprachausgabe nach 2^31 stillen Abtastwerten: kurze Sendung gespielt %zu, Rest %zu, Aussetzer %ld",
          played, v.buffered(), (long)v.underruns());
}

// A retune in the middle of a call. To another channel (half the 12.5 kHz spacing or more from
// where the channel began): the call ends there (as in the other voice decoders), and the voice
// that follows on the new channel is a call of its own, not the old one with new IDs. Fine tuning
// (less than that): the call goes on, nothing is cut. Small steps that add up to another channel
// end it at the step that gets there.
static void retuneEndsCallTest() {
    std::vector<Frame> sent;
    std::vector<std::vector<int>> slot1, slot2;
    for (int i = 0; i < 2; i++) slot1.push_back(dataBurst(5, 9, 0, 0, false));
    slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
    for (auto& b : voiceCall(3, sent)) slot1.push_back(b);
    slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
    for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(dataBurst(5, 9, 0, 0, false));
    const std::vector<float> x = discriminator(bsSymbols(slot1, slot2));
    const size_t cut = bsBurstAt(3 + 8);  // in the second superframe
    const int64_t f0 = 433000000;
    struct Case { const char* name; std::vector<int> steps; bool ends; };
    for (const Case& c : {Case{"einen Kanal weiter (12,5 kHz)", {12500}, true}, Case{"um den halben Kanalabstand (6,25 kHz)", {-6250}, true},
                          Case{"Feinabstimmung um 6,249 kHz", {6249}, false}, Case{"Feinabstimmung um 300 Hz und zurück", {-300, 300}, false},
                          Case{"zwei Schritte von 4 kHz", {4000, 4000}, true}}) {
        Listener l;
        l.dec.retuned(f0);
        for (size_t i = 0; i < cut; i += 480) {
            l.dec.feed(x.data() + i, std::min<size_t>(480, cut - i));
            for (auto& e : l.dec.poll()) l.h.ev.push_back(e);
        }
        const int startsBefore = l.h.count(DmrDecoder::Event::VoiceStart), endsBefore = l.h.count(DmrDecoder::Event::VoiceEnd);
        int64_t f = f0;
        int endsAtRetune = 0, endsAtFirst = 0;
        for (size_t k = 0; k < c.steps.size(); k++) {
            l.dec.retuned(f += c.steps[k]);
            for (auto& e : l.dec.poll()) { l.h.ev.push_back(e); endsAtRetune += e.kind == DmrDecoder::Event::VoiceEnd; }
            if (k == 0) endsAtFirst = endsAtRetune;
        }
        for (size_t i = cut; i < x.size(); i += 480) {
            l.dec.feed(x.data() + i, std::min<size_t>(480, x.size() - i));
            for (auto& e : l.dec.poll()) l.h.ev.push_back(e);
        }
        const int starts = l.h.count(DmrDecoder::Event::VoiceStart), ends = l.h.count(DmrDecoder::Event::VoiceEnd);
        const bool atLast = c.steps.size() == 1 || endsAtFirst == 0;  // small steps: not before the one that leaves the channel
        CHECK(startsBefore == 1 && endsBefore == 0 && endsAtRetune == (c.ends ? 1 : 0) && atLast && starts == (c.ends ? 2 : 1) && ends == (c.ends ? 2 : 1),
              "Umstimmen im Ruf, %s: davor %d Beginn, %d Ende; beim Umstimmen %d Ende (%d); insgesamt %d Beginn, %d Ende (%s)",
              c.name, startsBefore, endsBefore, endsAtRetune, c.ends ? 1 : 0, starts, ends, c.ends ? "danach ein eigener Ruf: je 2" : "der Ruf läuft weiter: je 1");
    }
}

// ---- Motorola Capacity Plus (feature set ID 10h). The layout is the one SDRTrunk and DSD-FME
// read (see dmr.cpp); all values here are made up.
// CSBK (data type 3): octet 0 LB | PF | CSBKO, octet 1 FID, octets 2-9 data, CRC-CCITT of
// clause B.3.8 under the mask A5A5 (table B.21) plus `crcOff`
static std::array<uint8_t, 12> csbkOctets(int csbko, int fid, const std::array<uint8_t, 8>& data, int crcOff = 0) {
    std::array<uint8_t, 12> b{};
    b[0] = (uint8_t)(0x80 | csbko);
    b[1] = (uint8_t)fid;
    for (int i = 0; i < 8; i++) b[2 + i] = data[(size_t)i];
    unsigned rem = 0;
    for (int i = 0; i < 80 + 16; i++) {
        const unsigned in = i < 80 ? (b[(size_t)(i / 8)] >> (7 - i % 8)) & 1u : 0u;
        rem = rem << 1 | in;
        if (rem & 0x10000) rem ^= 0x11021;
    }
    const unsigned crc = ((rem ^ 0xFFFF) ^ 0xA5A5) + (unsigned)crcOff;
    b[10] = (uint8_t)(crc >> 8);
    b[11] = (uint8_t)crc;
    return b;
}
static std::vector<int> csbkBurst(int cc, const std::array<uint8_t, 12>& b, bool errors = false) {
    uint8_t d[96];
    for (int i = 0; i < 12; i++) for (int k = 0; k < 8; k++) d[8 * i + k] = (b[(size_t)i] >> (7 - k)) & 1;
    auto info = bptc(d);
    if (errors) { info[30] ^= 1; info[150] ^= 1; }  // two bit errors, BPTC corrects them
    return dataBits(info, slotType(cc, 3), 0);
}
// site status: fragment bits (3 = single), rest channel LSN in bits 19-23; then the busy logical
// slots: LSN 6 and 8 with talk groups 42 and 43
static std::array<uint8_t, 12> capStatus(int rest, int fl = 3, int fid = 0x10, int crcOff = 0) {
    return csbkOctets(0x3E, fid, {(uint8_t)(fl << 6 | (rest & 0x1F)), 0x05, 0x2A, 0x2B, 0, 0, 0, 0}, crcOff);
}
// neighbour report: rest channel, own site (bits 25-28), number of neighbours (29-31), then site |
// rest channel of each
// neighbour report: rest channel, async bit (24), own site (bits 25-28), number of neighbours (29-31;
// -1: as many as given), then site | rest channel of each (up to six; more entries than the count
// may be sent to see that only the counted ones are read)
static std::array<uint8_t, 12> capNeighbours(int rest, int site, const std::vector<std::pair<int, int>>& nb, bool async = false, int count = -1) {
    std::array<uint8_t, 8> d{};
    d[0] = (uint8_t)(3 << 6 | rest);
    d[1] = (uint8_t)((async ? 0x80 : 0) | site << 3 | (count < 0 ? (int)nb.size() : count));
    for (size_t i = 0; i < nb.size() && i < 6; i++) d[2 + i] = (uint8_t)(nb[i].first << 4 | nb[i].second);
    return csbkOctets(0x3B, 0x10, d);
}
// a site status fragment `fl` (3 single, 2 first, 0 continuation, 1 last) with rest channel 4 and
// these 7 octets from bit 24 on
static std::array<uint8_t, 12> capFrag(int fl, const std::vector<uint8_t>& o) {
    std::array<uint8_t, 8> d{};
    d[0] = (uint8_t)(fl << 6 | 4);
    for (size_t i = 0; i < 7 && i < o.size(); i++) d[1 + i] = o[i];
    return csbkOctets(0x3E, 0x10, d);
}
// a status of several octets cut into fragments (first, continuations, last; one = single)
static std::vector<std::array<uint8_t, 12>> capFrags(std::vector<uint8_t> o) {
    while (o.size() % 7) o.push_back(0);
    std::vector<std::array<uint8_t, 12>> r;
    const size_t n = o.size() / 7;
    for (size_t i = 0; i < n; i++)
        r.push_back(capFrag(n == 1 ? 3 : i == 0 ? 2 : i + 1 == n ? 1 : 0, std::vector<uint8_t>(o.begin() + (long)(7 * i), o.begin() + (long)(7 * i + 7))));
    return r;
}
// the busy list as text: "1:G:11,5:P:4660", "?" not known
static std::string busyText(const DmrDecoder::CapacityPlus& c) {
    if (!c.busyKnown) return "?";
    std::string s;
    for (int i = 0; i < c.busyCount; i++) s += (i ? "," : "") + std::to_string(c.busy[i].lsn) + (c.busy[i].priv ? ":P:" : ":G:") + std::to_string(c.busy[i].id);
    return s;
}
struct CapHeard {
    int reports = 0;  // capacityPlus() answered true
    DmrDecoder::CapacityPlus last;
    int csbks = 0, crcBad = 0;
    std::vector<std::string> lists;  // the busy list of every report, when it changed
};
// what the decoder reports of a repeater sending `slot1` and `slot2`
static CapHeard hearCap(const std::vector<std::vector<int>>& slot1, const std::vector<std::vector<int>>& slot2, float noise = 0.003f) {
    Listener l;
    CapHeard c;
    const auto x = discriminator(bsSymbols(slot1, slot2), noise);
    for (size_t i = 0; i < x.size(); i += 480) {
        l.dec.feed(x.data() + i, std::min<size_t>(480, x.size() - i));
        DmrDecoder::CapacityPlus cp;
        if (l.dec.capacityPlus(&cp)) {
            c.reports++;
            c.last = cp;
            if (c.lists.empty() || c.lists.back() != busyText(cp)) c.lists.push_back(busyText(cp));
        }
    }
    c.csbks = l.h.traced(DmrDecoder::Burst::Csbk);
    c.crcBad = l.h.traced(DmrDecoder::Burst::CrcBad);
    return c;
}
static void capacityPlusTest() {
    printf("Capacity Plus\n");
    const auto idle = [] { return dataBurst(5, 9, 0, 0, false); };
    // the CRC as computed here against two CSBKs printed with their CRC in DSD-FME's dmr_csbk.c
    {
        const auto a = csbkOctets(0x3E, 0x10, {0xE1, 0, 0, 0, 0, 0, 0, 0});
        const auto b = csbkOctets(0x3A, 0x10, {0xC1, 0x3B, 0x61, 0x11, 0x51, 0, 0, 0});
        CHECK(a[0] == 0xBE && a[10] == 0x4E && a[11] == 0x15 && b[0] == 0xBA && b[10] == 0x3D && b[11] == 0xD6,
              "CSBK-CRC (Maske A5A5) wie in DSD-FME abgedruckt: %02X%02X (4E15), %02X%02X (3DD6)", a[10], a[11], b[10], b[11]);
    }
    // a rest channel: status CSBKs in both slots, some with corrected bit errors, also with noise
    for (float noise : {0.003f, 0.05f}) {
        std::vector<std::vector<int>> s1, s2;
        for (int i = 0; i < 20; i++) { s1.push_back(csbkBurst(4, capStatus(7), i % 3 == 0)); s2.push_back(csbkBurst(4, capStatus(7, i % 2 ? 2 : 0), false)); }
        CapHeard c = hearCap(s1, s2, noise);
        CHECK(c.reports >= 1 && c.last.colorCode == 4 && c.last.rest == 7 && !c.last.linked && c.last.site == 0 && c.last.neighbours == 0 && c.last.sightings >= 30,
              "Ruhekanal (Rauschen %.3f): %d Meldungen, Farbcode %d, Ruhekanal LSN %d (7), %d CSBK bestätigt, verbunden %d", noise, c.reports, c.last.colorCode, c.last.rest, c.last.sightings, c.last.linked);
    }
    // the same with a neighbour report: site and neighbours, Linked Capacity Plus
    {
        std::vector<std::vector<int>> s1, s2;
        for (int i = 0; i < 10; i++) { s1.push_back(csbkBurst(2, capStatus(3))); s2.push_back(csbkBurst(2, i == 5 ? capNeighbours(3, 9, {{4, 1}, {11, 6}}) : capStatus(3))); }
        CapHeard c = hearCap(s1, s2);
        const auto& p = c.last;
        CHECK(c.reports >= 1 && p.linked && p.site == 9 && p.rest == 3 && p.neighbours == 2 && p.neighbourSite[0] == 4 && p.neighbourRest[0] == 1 &&
              p.neighbourSite[1] == 11 && p.neighbourRest[1] == 6,
              "Nachbarmeldung: verbunden %d, Standort %d (9), Nachbarn %d: %d/%d, %d/%d (4/1, 11/6), Ruhekanal %d", p.linked, p.site, p.neighbours,
              p.neighbourSite[0], p.neighbourRest[0], p.neighbourSite[1], p.neighbourRest[1], p.rest);
    }
    // a neighbour report without neighbours: Capacity Plus with a site number, not linked
    {
        std::vector<std::vector<int>> s1, s2;
        for (int i = 0; i < 4; i++) { s1.push_back(csbkBurst(2, capNeighbours(5, 1, {}))); s2.push_back(idle()); }
        CapHeard c = hearCap(s1, s2);
        CHECK(c.reports >= 1 && !c.last.linked && c.last.site == 1 && c.last.rest == 5, "Nachbarmeldung ohne Nachbarn: verbunden %d, Standort %d, Ruhekanal %d", c.last.linked, c.last.site, c.last.rest);
    }
    // what must not give the label
    struct Case { const char* name; std::vector<std::vector<int>> s1, s2; int crcBad, csbks; };
    std::vector<Case> cases;
    {
        Case k{"falsche CRC", {}, {}, 20, 0};
        for (int i = 0; i < 10; i++) { k.s1.push_back(csbkBurst(4, capStatus(7, 3, 0x10, 1))); k.s2.push_back(csbkBurst(4, capStatus(7, 3, 0x10, 0x100))); }
        cases.push_back(k);
    }
    {
        Case k{"anderer Hersteller (FID 0, 68h)", {}, {}, 0, 20};
        for (int i = 0; i < 10; i++) { k.s1.push_back(csbkBurst(4, capStatus(7, 3, 0x00))); k.s2.push_back(csbkBurst(4, capStatus(7, 3, 0x68))); }
        cases.push_back(k);
    }
    {
        Case k{"andere Motorola-CSBK (3Ah, 3Dh)", {}, {}, 0, 20};
        for (int i = 0; i < 10; i++) { k.s1.push_back(csbkBurst(4, csbkOctets(0x3A, 0x10, {0xC1, 0, 0, 0, 0, 0, 0, 0}))); k.s2.push_back(csbkBurst(4, csbkOctets(0x3D, 0x10, {0xC1, 0, 0, 0, 0, 0, 0, 0}))); }
        cases.push_back(k);
    }
    {
        Case k{"eine einzige Statusmeldung", {}, {}, 0, 1};
        for (int i = 0; i < 10; i++) { k.s1.push_back(i == 4 ? csbkBurst(4, capStatus(7)) : idle()); k.s2.push_back(idle()); }
        cases.push_back(k);
    }
    {
        Case k{"zwei Meldungen mit anderem Farbcode", {}, {}, 0, 2};
        for (int i = 0; i < 10; i++) { k.s1.push_back(i == 2 ? csbkBurst(4, capStatus(7)) : i == 6 ? csbkBurst(5, capStatus(7)) : idle()); k.s2.push_back(idle()); }
        cases.push_back(k);
    }
    {
        // conventional repeater: header, five superframes, terminator in slot 1; idle bursts in slot 2
        Case k{"konventionelles Relais mit Gespräch", {}, {}, 0, 0};
        std::vector<Frame> sent;
        const Emb e = {5, lc9(0, 262, 2621234), true};
        k.s1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (auto& b : voiceCall(5, sent, 1, &e)) k.s1.push_back(b);
        k.s1.push_back(dataBurst(5, 2, 262, 2621234, false));
        while (k.s2.size() < k.s1.size()) k.s2.push_back(idle());
        cases.push_back(k);
    }
    for (auto& k : cases) {
        CapHeard c = hearCap(k.s1, k.s2);
        CHECK(c.reports == 0 && c.crcBad == k.crcBad && c.csbks == k.csbks, "kein Capacity Plus bei %s: %d Meldungen, %d CSBK gelesen (%d), %d mit falscher CRC (%d)",
              k.name, c.reports, c.csbks, k.csbks, c.crcBad, k.crcBad);
    }
    // two status CSBKs further apart than 30 s are two single sightings; within 30 s one system
    for (int64_t gap : {(int64_t)31 * 48000, (int64_t)20 * 48000}) {
        Listener l;
        const auto x = discriminator(bsSymbols({csbkBurst(4, capStatus(7)), idle()}, {idle(), idle()}));
        int reports = 0;
        DmrDecoder::CapacityPlus cp;
        l.dec.feed(x.data(), x.size());
        reports += l.dec.capacityPlus(&cp);
        l.dec.skipForTest(gap);
        l.dec.feed(x.data(), x.size());
        reports += l.dec.capacityPlus(&cp);
        CHECK(reports == (gap > 30 * 48000 ? 0 : 1), "zwei Statusmeldungen %lld s auseinander: %d Meldungen", (long long)(gap / 48000), reports);
    }
    // The fields around the rest channel and the neighbour list, with the bits beside them set
    // (each case fails for a decoder that reads one bit too many or ignores the count)
    {
        struct Field { const char* name; std::vector<std::array<uint8_t, 12>> csbks; int rest, site, neighbours; bool linked; };
        const std::vector<std::pair<int, int>> six = {{1, 2}, {3, 4}, {5, 6}, {7, 8}, {9, 10}, {11, 12}};
        for (const Field& f : {
                 // the status CSBK printed in DSD-FME's dmr_csbk.c (with its CRC 4E15), end to end:
                 // fragment bits 3, bit 18 (time slot) set, rest channel 1
                 Field{"Status wie in DSD-FME abgedruckt (Bit 18 gesetzt)", {csbkOctets(0x3E, 0x10, {0xE1, 0, 0, 0, 0, 0, 0, 0})}, 1, 0, 0, false},
                 // bits 18 and 19 set: LSN 16 (5 bits 19-23); 4 bits 20-23 would give 0
                 Field{"Bits 18 und 19 gesetzt: LSN 16", {csbkOctets(0x3E, 0x10, {0xF0, 0, 0, 0, 0, 0, 0, 0})}, 16, 0, 0, false},
                 // a rest channel out of range after a valid one: not known instead of the old one
                 Field{"LSN 26 nach LSN 7: nicht bekannt", {capStatus(7), csbkOctets(0x3E, 0x10, {0xDA, 0, 0, 0, 0, 0, 0, 0})}, 0, 0, 0, false},
                 Field{"Nachbarmeldung mit Async-Bit 24", {capNeighbours(2, 9, {{4, 1}}, true)}, 2, 9, 1, true},
                 Field{"Anzahl 1, drei Einträge gesendet", {capNeighbours(2, 9, {{4, 1}, {5, 2}, {6, 3}}, false, 1)}, 2, 9, 1, true},
                 Field{"Anzahl 7, sechs Einträge", {capNeighbours(2, 9, six, false, 7)}, 2, 9, 6, true},
                 Field{"Anzahl 0, Einträge gesendet", {capNeighbours(2, 9, {{4, 1}}, false, 0)}, 2, 9, 0, false}}) {
            std::vector<std::vector<int>> s1, s2;
            for (size_t i = 0; i < 4; i++) {
                // the last CSBK of the case comes last, after the others twice
                const auto& b = f.csbks[std::min(i / 2, f.csbks.size() - 1)];
                s1.push_back(csbkBurst(3, b));
                s2.push_back(idle());
            }
            CapHeard c = hearCap(s1, s2);
            const auto& p = c.last;
            CHECK(c.reports >= 1 && p.rest == f.rest && p.site == f.site && p.neighbours == f.neighbours && p.linked == f.linked,
                  "%s: Ruhekanal %d (%d), Standort %d (%d), Nachbarn %d (%d), verbunden %d", f.name, p.rest, f.rest, p.site, f.site, p.neighbours, f.neighbours, p.linked);
        }
    }
    // ---- The busy list of the site status (made-up talk groups and radio IDs)
    // straight into the reader: what is read, and what makes the list not known
    {
        struct Read { const char* name; std::vector<uint8_t> o; const char* want; };
        for (const Read& r : {
                 Read{"nichts belegt", {0, 0, 0, 0, 0, 0, 0}, ""},
                 Read{"LSN 1 und 3, LSN 10", {0xA0, 11, 12, 0x40, 200, 0, 0}, "1:G:11,3:G:12,10:G:200"},
                 Read{"nur LSN 9-16", {0x00, 0x81, 7, 9, 0, 0, 0}, "9:G:7,16:G:9"},
                 Read{"Gruppe und Einzelruf", {0x40, 5, 0x00, 0x80, 0x0C, 0x01, 0x01, 0x02, 0x02, 0, 0, 0, 0, 0}, "2:G:5,5:P:257,6:P:514"},
                 Read{"Kennzeichen 90h", {0x00, 0x00, 0x90, 0x01, 0x30, 0x39, 0}, "8:P:12345"},
                 Read{"Sprechgruppe 0", {0xA0, 11, 0, 0, 0, 0, 0}, "?"},
                 Read{"Funk-ID 0", {0x00, 0x00, 0x80, 0x01, 0, 0, 0}, "?"},
                 Read{"Kennzeichen 40h", {0x00, 0x00, 0x40, 0x01, 0x30, 0x39, 0}, "?"},
                 Read{"Gruppe und Einzelruf auf LSN 2", {0x40, 5, 0x00, 0x80, 0x40, 0x01, 0x01}, "?"},
                 Read{"mehr Bits als Bytes", {0xFF, 1, 2, 3, 4, 5, 6}, "?"},
                 Read{"LSN 9-16: mehr Bits als Bytes", {0x00, 0xFF, 1, 2, 3, 4, 5}, "?"},
                 Read{"Einzelruf-ID abgeschnitten", {0x00, 0x00, 0x80, 0x03, 0x01, 0x01, 0x02}, "?"},
                 Read{"Rest nicht null (zweite Einzelruf-Gruppe?)", {0x00, 0x00, 0x80, 0x01, 0x01, 0x01, 0x80, 0x01, 0x02, 0x02, 0, 0, 0, 0}, "?"},
                 Read{"Rest nicht null ohne Einzelrufteil", {0x80, 3, 0x00, 0x00, 0x00, 0x07, 0}, "?"}}) {
            DmrDecoder::CapacityPlus c;
            DmrDecoder::capStatusBusy(r.o.data(), (int)r.o.size(), &c);
            CHECK(busyText(c) == r.want, "Belegung lesen, %s: «%s» (%s)", r.name, busyText(c).c_str(), r.want);
        }
    }
    // through the receiver: single and joined statuses, fragments lost, both slots
    {
        const std::vector<uint8_t> a = {0xA0, 11, 12, 0x40, 200, 0, 0};                     // single
        const std::vector<uint8_t> b = {0xA0, 11, 12, 0x40, 200, 0x80, 0x08, 0x12, 0x34};   // two fragments
        const std::vector<uint8_t> c3 = {0x7F, 21, 22, 23, 24, 25, 26, 27, 0xC0, 28, 29, 0x80, 0x80, 0x04, 0xD2};  // three
        const std::vector<uint8_t> d = {0x00, 0x40, 99, 0x80, 0x20, 0xAB, 0xCD};             // single, other slots
        const std::string ta = "1:G:11,3:G:12,10:G:200", tb = "1:G:11,3:G:12,5:P:4660,10:G:200",
                          tc = "1:P:1234,2:G:21,3:G:22,4:G:23,5:G:24,6:G:25,7:G:26,8:G:27,9:G:28,10:G:29", td = "3:P:43981,10:G:99";
        // `cc4`: bursts of slot 1 sent with colour code 4 instead of 3
        struct Run { const char* name; std::vector<std::array<uint8_t, 12>> s1, s2; std::vector<std::string> want; std::vector<size_t> cc4 = {}; };
        auto cat = [](std::vector<std::array<uint8_t, 12>> x, const std::vector<std::array<uint8_t, 12>>& y) { x.insert(x.end(), y.begin(), y.end()); return x; };
        auto times = [](const std::array<uint8_t, 12>& x, size_t n) { return std::vector<std::array<uint8_t, 12>>(n, x); };
        const auto A = capFrags(a), B = capFrags(b), C = capFrags(c3), D = capFrags(d);
        const std::array<uint8_t, 12> none{};  // an idle burst instead (all zero octets: no CSBK)
        auto badCrc = [](std::array<uint8_t, 12> x) { x[11] ^= 1; return x; };
        const auto N = capNeighbours(4, 2, {{3, 1}});
        // a status of 49 octets (zeros after the list): seven fragments, the most a status may have; 56: eight
        std::vector<uint8_t> o49 = b, o56 = b;
        o49.resize(49, 0);
        o56.resize(56, 0);
        const auto F7 = capFrags(o49), F8 = capFrags(o56);
        const std::vector<uint8_t> x = {0x80, 7, 0x00, 0x80, 0x08, 0x12, 0x34};  // complete in one CSBK
        const std::string tx = "1:G:7,5:P:4660";
        std::vector<Run> runs = {
            {"ein Fragment", cat(A, A), {}, {ta}},
            {"zwei Fragmente", cat(A, cat(B, B)), {}, {ta, tb}},
            {"drei Fragmente", cat(A, cat(C, C)), {}, {ta, tc}},
            {"sieben Fragmente", cat(A, cat(A, F7)), {}, {ta, tb}},
            // one fragment more than a status can have: dropped, the list is not known
            {"acht Fragmente", cat(A, cat(A, F8)), {}, {ta, "?"}},
            // a newer status whose last fragment is lost again and again: the older list is not
            // shown as current once the next status starts
            {"letztes Fragment fehlt immer", cat(A, cat(A, {B[0], none, B[0], none, B[0]})), {}, {ta, "?"}},
            // the middle one lost (an idle burst in its place), then the last: not joined
            {"mittleres Fragment fehlt", cat(A, cat(A, {C[0], none, C[2]})), {}, {ta, "?"}},
            // the middle one with a wrong CRC (it still takes its burst), then the last
            {"mittleres Fragment mit falscher CRC", cat(A, cat(A, {C[0], badCrc(C[1]), C[2]})), {}, {ta, "?"}},
            // a continuation and a last fragment without a first one
            {"ohne erstes Fragment", cat(A, cat(A, {C[1], C[2]})), {}, {ta, "?"}},
            // a neighbour report between two fragments
            {"Nachbarmeldung zwischen den Fragmenten", cat(A, cat(A, {B[0], N, B[1]})), {}, {ta, "?"}},
            // the first fragment twice: the first attempt is dropped, the second one joined
            {"erstes Fragment zweimal", cat(A, cat(A, {B[0], B[0], B[1]})), {}, {ta, "?", tb}},
            // a last fragment right after a single status: no first fragment before it
            {"letztes Fragment nach Einzelmeldung", cat(A, cat(A, cat(capFrags(x), {capFrag(1, {0, 0, 0, 0, 0, 0, 0})}))), {}, {ta, tx, "?"}},
            // another colour code in the middle (another system): not joined
            {"Farbcode wechselt mitten im Status", cat(A, cat(A, {B[0], B[1], N})), {}, {ta, "?"}, {3, 4}},
            // statuses in both slots, joined at different times: the list follows slot 1 (heard first)
            {"beide Zeitschlitze verschränkt", cat(A, cat(A, B)), cat(D, cat(D, C)), {ta, tb}},
            // slot 1 sends no status any more (a call there), slot 2 goes on: after 5 s the list follows slot 2
            {"Folgezeitschlitz verstummt", cat(A, A), cat({none, none}, times(D[0], 100)), {ta, td}},
            // only neighbour reports after the status: the list is not known after 5 s
            {"nur noch Nachbarmeldungen", cat(A, cat(A, times(N, 100))), {}, {ta, "?"}},
            // an inconsistent complete status: the list is not known until the next good one
            {"Sprechgruppe 0, dann wieder gut", cat(A, cat(A, cat(capFrags({0xA0, 11, 0, 0, 0, 0, 0}), A))), {}, {ta, "?", ta}},
        };
        for (auto& r : runs) {
            std::vector<std::vector<int>> s1, s2;
            for (size_t i = 0; i < std::max(r.s1.size(), r.s2.size()); i++) {
                const int cc1 = std::find(r.cc4.begin(), r.cc4.end(), i) != r.cc4.end() ? 4 : 3;
                s1.push_back(i < r.s1.size() && r.s1[i] != none ? csbkBurst(cc1, r.s1[i]) : idle());
                s2.push_back(i < r.s2.size() && r.s2[i] != none ? csbkBurst(3, r.s2[i]) : idle());
            }
            CapHeard h = hearCap(s1, s2);
            std::string got, want;
            for (auto& x : h.lists) got += (got.empty() ? "" : " | ") + x;
            for (auto& x : r.want) want += (want.empty() ? "" : " | ") + x;
            CHECK(got == want, "Belegung, %s: %s (%s)", r.name, got.c_str(), want.c_str());
        }
        // a retune between the first and the last fragment: not joined across it
        {
            Listener l;
            const auto sig = discriminator(bsSymbols({csbkBurst(3, A[0]), csbkBurst(3, A[0]), csbkBurst(3, B[0]), csbkBurst(3, B[1]), csbkBurst(3, N)}, {idle(), idle(), idle(), idle(), idle()}));
            const size_t cut = bsBurstAt(2) + 1392;  // the first fragment read, the last one begins 31 ms later
            l.dec.feed(sig.data(), cut);
            const int read = l.h.traced(DmrDecoder::Burst::Csbk);
            l.dec.retuned(12500);
            l.dec.feed(sig.data() + cut, sig.size() - cut);
            DmrDecoder::CapacityPlus cp;
            const bool got = l.dec.capacityPlus(&cp);
            CHECK(read == 3 && got && busyText(cp) == "?" && l.h.traced(DmrDecoder::Burst::Csbk) == 5,
                  "Umstimmen zwischen den Fragmenten: %d CSBK davor gelesen (3), gemeldet %d, Belegung «%s» (?)", read, got, got ? busyText(cp).c_str() : "");
        }
    }
    // another channel: the sightings before it do not count, two after it do
    {
        Listener l;
        const auto x = discriminator(bsSymbols({csbkBurst(4, capStatus(7)), idle()}, {csbkBurst(4, capStatus(7)), idle()}));
        const auto one = discriminator(bsSymbols({csbkBurst(4, capStatus(9)), idle()}, {idle(), idle()}));
        DmrDecoder::CapacityPlus cp;
        l.dec.feed(x.data(), x.size());
        const bool before = l.dec.capacityPlus(&cp);
        l.dec.retuned(12500);
        l.dec.feed(one.data(), one.size());
        const bool after = l.dec.capacityPlus(&cp);
        l.dec.feed(one.data(), one.size());
        const bool second = l.dec.capacityPlus(&cp) && cp.rest == 9;
        CHECK(before && !after && second, "neuer Kanal: vorher erkannt %d, nach einer Meldung auf dem neuen Kanal %d, nach zwei %d", before, after, second);
    }
    // fine tuning (less than half the channel spacing): the same carrier, the system stays known
    {
        Listener l;
        const auto x = discriminator(bsSymbols({csbkBurst(4, capStatus(7)), idle()}, {csbkBurst(4, capStatus(7)), idle()}));
        DmrDecoder::CapacityPlus cp;
        l.dec.retuned(433000000);
        l.dec.feed(x.data(), x.size());
        const bool before = l.dec.capacityPlus(&cp);
        l.dec.retuned(433000000 + 2000);
        l.dec.feed(x.data(), x.size());
        const bool after = l.dec.capacityPlus(&cp) && cp.rest == 7 && cp.sightings == 4;
        CHECK(before && after, "Feinabstimmung um 2 kHz: System vorher erkannt %d, danach weiter bekannt (Ruhekanal 7, 4 Meldungen) %d", before, after);
    }
    // a CSBK of the old channel that is still in the decoder (received, not yet read) when the
    // retune comes does not count on the new one
    {
        Listener l;
        const auto x = discriminator(bsSymbols({csbkBurst(4, capStatus(7)), idle(), idle()}, {idle(), idle(), idle()}));
        const auto one = discriminator(bsSymbols({csbkBurst(4, capStatus(9)), idle()}, {idle(), idle()}));
        const size_t cut = bsBurstAt(0) + 132 * 10 + 20;  // the whole burst is in, it is read later
        l.dec.feed(x.data(), cut);
        const int readBefore = l.h.traced(DmrDecoder::Burst::Csbk);
        l.dec.retuned(12500);
        l.dec.feed(x.data() + cut, x.size() - cut);
        const int readAfter = l.h.traced(DmrDecoder::Burst::Csbk);
        l.dec.feed(one.data(), one.size());
        DmrDecoder::CapacityPlus cp;
        const bool got = l.dec.capacityPlus(&cp);
        CHECK(readBefore == 0 && readAfter == 1 && !got, "CSBK des alten Kanals erst nach dem Umstimmen gelesen (%d vorher, %d danach): mit einer Meldung des neuen Kanals erkannt %d",
              readBefore, readAfter, got);
    }
    // nothing of a linked system is inherited: after a retune, and after 31 s without a CSBK
    for (int how = 0; how < 2; how++) {
        Listener l;
        const auto linked = discriminator(bsSymbols({csbkBurst(4, capNeighbours(3, 9, {{4, 1}, {11, 6}})), idle()}, {csbkBurst(4, capStatus(3)), idle()}));
        const auto plain = discriminator(bsSymbols({csbkBurst(4, capStatus(5)), idle()}, {csbkBurst(4, capStatus(5)), idle()}));
        DmrDecoder::CapacityPlus a, b;
        l.dec.feed(linked.data(), linked.size());
        const bool first = l.dec.capacityPlus(&a) && a.linked && a.site == 9;
        if (how == 0) l.dec.retuned(12500);
        else l.dec.skipForTest(31 * 48000);
        l.dec.feed(plain.data(), plain.size());
        const bool second = l.dec.capacityPlus(&b);
        CHECK(first && second && !b.linked && b.site == 0 && b.neighbours == 0 && b.rest == 5 && b.sightings == 2,
              "%s: zuerst verbunden mit Standort 9 (%d), danach verbunden %d, Standort %d, Nachbarn %d, Ruhekanal %d, %d Meldungen",
              how == 0 ? "neuer Kanal" : "31 s Pause", first, b.linked, b.site, b.neighbours, b.rest, b.sightings);
    }
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--samples") return writeSamples(argv[2]);
    if (argc == 2 && std::string(argv[1]) == "--capacity-plus") {  // only the Capacity Plus checks
        capacityPlusTest();
        printf(fails ? "DMR TEST FAILED (%d)\n" : "dmr --capacity-plus: all checks passed\n", fails);
        return fails ? 1 : 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--wrap") {
        wrapTest();
        voiceQuietTest();
        printf(fails ? "DMR TEST FAILED (%d)\n" : "dmr --wrap: all checks passed\n", fails);
        return fails ? 1 : 0;
    }
    wrapTest();
    voiceQuietTest();
    retuneEndsCallTest();
    if (argc >= 2 && std::string(argv[1]) == "--measure") {
        gPulse = argc > 3 && std::string(argv[3]) == "rc";
        if (argc > 4) gNoise = (float)atof(argv[4]);
        return measureTable(argc > 2 ? atoi(argv[2]) : 1);
    }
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
        const Emb e5 = {5, lc9(0, 262, 2621234), true};
        for (auto& b : voiceCall(5, sent, 1, &e5)) slot1.push_back(b);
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
        // the carrier's offset as the decoder measures it at its syncs (the free channel search lists it)
        const float dcHz = rx.dmr.syncDc() * 10000.f;
        CHECK(std::fabs(dcHz - ferr) <= 150, "%sAblage %.0f Hz: der Decoder misst %+.0f Hz (freie Kanalsuche)", narrow ? "240 kS/s, " : "", ferr, dcHz);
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
        std::vector<float> x = baseband(sym);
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
    const Emb e5 = {5, lc9(0, 262, 2621234), true};  // repeater: burst F with reverse channel signalling
    {
        // Both headers and the terminator hit by 30 bit errors each (of 196, far beyond what the
        // BPTC corrects). The patterns are ones where every column of the block still looked
        // correctable: seeds 1 and 14 fail the check of the corrected block, seed 20 corrects
        // into a foreign code word that only the RS checksum exposes. The call must appear
        // without IDs and end by the timeout, not with made-up IDs. (The voice bursts carry
        // random bits in place of the embedded signalling: no EMB, no embedded LC.)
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
        for (auto& b : voiceCall(2, sent, 1, &e5)) slot1.push_back(b);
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
        for (auto& b : voiceCall(1, sent, 1, &e5)) slot1.push_back(b);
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
        const int kBursts = 20000;
        for (int n = 0; n < kBursts; n++) {
            std::vector<int> sym;
            for (int i = 0; i < 12 + 54; i++) sym.push_back((int)(rng() & 3));
            for (int d : syncDibits(0)) sym.push_back(d);
            for (int i = 0; i < 54; i++) sym.push_back((int)(rng() & 3));
            l.feed(baseband(sym));
        }
        int ids = 0;
        for (auto& e : l.h.ev) ids += e.kind != DmrDecoder::Event::VoiceStart;
        CHECK(events1 == 0 && l.h.syncs == kBursts && ids == 0 && l.h.frames.empty(),
              "Nur Rauschen, 60 s: %ld Sync, %d Meldungen; %d Bursts mit Daten-Sync und Zufallsinhalt: %ld Sync, %d Köpfe/Enden",
              syncs1, events1, kBursts, l.h.syncs, ids);
    }
    // ---- Late entry: EMB and embedded LC of the voice bursts (TS 102 361-1 clauses 6.1, 7.1.3, B.2.1)
    {
        // The receiver is switched on in the middle of the third superframe of a call: no
        // header. Voice starts with the next burst A; the colour code must be there one burst
        // later (EMB of burst B) and talk group and source after bursts B-E of that superframe.
        std::vector<std::vector<int>> slot1, slot2;
        std::vector<Frame> sent;
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (auto& b : voiceCall(5, sent, 1, &e5)) slot1.push_back(b);
        slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(idle());
        Heard h = hear(discriminator(bsSymbols(slot1, slot2)), bsBurstAt(2 + 2 * 6 + 3));
        const std::vector<Frame> rest(sent.begin() + 3 * 18, sent.end());
        const Heard::Headers n = h.headers(5, 262, 2621234);
        const long start = h.first(DmrDecoder::Event::VoiceStart);
        CHECK(h.exact(1, rest) == (int)rest.size() && start >= 0 && n.wrong == 0 && n.firstCc >= 0 && n.firstCc - start <= 2880 + 480 && n.right == 1 &&
              n.firstIds - start <= 4 * 2880 + 480 && h.count(DmrDecoder::Event::VoiceEnd) == 1,
              "Späteinstieg mitten im Gespräch (kein Kopf): Farbcode %ld ms nach Sprachbeginn, TG 262/ID 2621234 nach %ld ms, %d Meldungen mit falschen Angaben, %d von %zu AMBE-Rahmen bitgenau",
              n.firstCc < 0 ? -1 : (n.firstCc - start) / 48, n.firstIds < 0 ? -1 : (n.firstIds - start) / 48, n.wrong, h.exact(1, rest), rest.size());
    }
    {
        // Both headers destroyed as in the check further up (30 bit errors each), but the voice
        // bursts carry the embedded LC: the IDs come from there.
        std::vector<std::vector<int>> slot1, slot2;
        std::vector<Frame> sent;
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        garble(slot1.back(), 1, 30);
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        garble(slot1.back(), 20, 30);
        for (auto& b : voiceCall(2, sent, 1, &e5)) slot1.push_back(b);
        slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(idle());
        Heard h = hear(discriminator(bsSymbols(slot1, slot2)));
        const Heard::Headers n = h.headers(5, 262, 2621234);
        CHECK(n.right == 1 && n.ccOnly == 1 && n.wrong == 0 && h.traced(DmrDecoder::Burst::EmbLc) == 2 && h.exact(1, sent) == (int)sent.size(),
              "Beide Köpfe mit 30 Bitfehlern, eingebettete LC: %d Meldung nur mit Farbcode, %d mit TG 262/ID 2621234, %d mit falschen Angaben, %d eingebettete LC gelesen",
              n.ccOnly, n.right, n.wrong, h.traced(DmrDecoder::Burst::EmbLc));
    }
    {
        // Nothing may be shown that failed a check. A call without header whose first four
        // superframes carry an embedded LC with another source ID (1111111), each spoilt in
        // another way; only the fifth and sixth carry the real one:
        //   1  EMB of burst C with three bit errors (QR code: not correctable)
        //   2  two rows of the BPTC with two bit errors each (not a code word)
        //   3  a valid BPTC block whose 5-bit checksum is one too high
        //   4  bursts B-E as single fragments (LCSS 0) with random payload
        //   5  the real LC with what can be corrected: every EMB with two bit errors, six rows
        //      of the BPTC with one bit error and the seventh with two
        //   6  the real LC as it is
        // Burst F carries reverse channel signalling (PI = 1) throughout.
        std::vector<std::vector<int>> slot1, slot2;
        std::vector<Frame> sent;
        Emb bad = {5, lc9(0, 262, 1111111), true}, sum = bad, single = bad;
        sum.csOff = 1;
        single.single = true;
        for (const Emb* e : std::initializer_list<const Emb*>{&bad, &bad, &sum, &single, &e5, &e5})
            for (auto& b : voiceCall(1, sent, 1, e)) slot1.push_back(b);
        for (int bit : {0, 5, 44}) flipCentre(slot1[2], bit);
        for (int bit : {0, 8, 1, 9}) flipCentre(slot1[6 + 1], 8 + bit);
        for (int b = 1; b <= 4; b++) for (int bit : {1, 41}) flipCentre(slot1[24 + b], bit);
        for (int bit : {0, 9, 18, 27}) flipCentre(slot1[24 + 1], 8 + bit);    // rows 1-4, columns 1-4
        for (int bit : {4, 13, 22, 30}) flipCentre(slot1[24 + 2], 8 + bit);   // rows 5, 6, 7 and 7 again, columns 5-8
        slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(idle());
        Heard h = hear(discriminator(bsSymbols(slot1, slot2)));
        const Heard::Headers n = h.headers(5, 262, 2621234);
        using B = DmrDecoder::Burst;
        CHECK(n.right == 1 && n.ccOnly == 1 && n.wrong == 0 && h.embs(B::EmbBad) == 1 && h.embs(B::EmbFixed) == 4 && h.traced(B::EmbLcBptc) == 1 &&
              h.traced(B::EmbLcChecksum) == 1 && h.traced(B::EmbLc) == 2 && h.exact(1, sent) == (int)sent.size(),
              "Eingebettete LC mit Fehlern: %d EMB nicht korrigierbar, %d BPTC kein Codewort, %d Prüfsumme falsch, %d angenommen (davon 1 mit korrigierten Fehlern); Meldungen: %d mit TG 262/ID 2621234, %d mit anderen Angaben",
              h.embs(B::EmbBad), h.traced(B::EmbLcBptc), h.traced(B::EmbLcChecksum), h.traced(B::EmbLc), n.right, n.wrong);
    }
    {
        // 3000 superframes (18 minutes) of a transmitter that sends random bits in place of
        // the embedded signalling, in TDMA direct mode, straight into the decoder: never an ID.
        // A colour code may come up: of random bits one EMB in 512 is a code word.
        Listener l;
        std::vector<Frame> sent;
        l.feed(std::vector<float>(1000, 0.f));  // the first burst not right after the reset
        for (int sf = 0; sf < 3000; sf++)
            for (auto& b : voiceCall(1, sent, 5)) l.feed(baseband(b, 8, 148));  // one burst per 60 ms
        int ids = 0, cc = 0;
        for (auto& e : l.h.ev) if (e.kind == DmrDecoder::Event::Header) (e.src || e.dst ? ids : cc)++;
        using B = DmrDecoder::Burst;
        CHECK(ids == 0 && cc <= 2 && l.h.traced(B::EmbLc) == 0 && l.h.exact(1, sent) == (int)sent.size(),
              "15000 Sprachbursts mit Zufallsbits statt EMB: %d EMB als Codewort, %d korrigiert, %d verworfen; %d eingebettete LC, %d Meldungen mit Kennungen, %d mit Farbcode",
              l.h.embs(B::EmbClean), l.h.embs(B::EmbFixed), l.h.embs(B::EmbBad), l.h.traced(B::EmbLc), ids, cc);
    }
    {
        // The codes of the embedded signalling, transmitter tables (B.12, B.16) against the
        // decoder: every EMB word with every pattern of up to two bit errors is corrected,
        // every pattern of three is refused; the embedded LC block survives every pattern of
        // one and of two bit errors (but two in the row of column parity, which is refused),
        // and the Null message (annex D.1) is all zeros.
        int dmin = 16, hmin = 16;
        for (int v = 1; v < 128; v++) { int w = 0; for (int b : embBits(v >> 3, (v >> 2) & 1, v & 3)) w += b; dmin = std::min(dmin, w); }
        for (int v = 1; v < 2048; v++) {
            int w = 0;
            for (int j = 0; j < 16; j++) { int b = 0; for (int i = 0; i < 11; i++) if ((v >> i) & 1) b ^= kH1611[i][j] - '0'; w += b; }
            hmin = std::min(hmin, w);
        }
        long fixed = 0, refused = 0, embBad = 0;
        for (int v = 0; v < 128; v++) {
            uint16_t cw = 0;
            for (int b : embBits(v >> 3, (v >> 2) & 1, v & 3)) cw = (uint16_t)(cw << 1 | b);
            int e = -1;
            embBad += DmrDecoder::embDecode(cw, &e) != v || e != 0;
            for (int i = 0; i < 16; i++) for (int j = i; j < 16; j++) {
                const uint16_t rx = (uint16_t)(cw ^ 1u << i ^ (j > i ? 1u << j : 0));
                (DmrDecoder::embDecode(rx, &e) == v && e == (j > i ? 2 : 1) ? fixed : embBad)++;
                for (int k = j + 1; j > i && k < 16; k++) (DmrDecoder::embDecode((uint16_t)(rx ^ 1u << k), &e) < 0 ? refused : embBad)++;
            }
        }
        const Lc9 lc = lc9(3, 0xABCDEF, 0x123456, 0x40);
        auto block = embLc(lc);
        long lcOk = 0, lcRefused = 0, lcBad = 0;
        uint8_t out[9];
        for (int i = 0; i < 128; i++) for (int j = i; j < 128; j++) {
            auto rx = block;
            rx[i] ^= 1;
            if (j > i) rx[j] ^= 1;
            const int r = DmrDecoder::embLcDecode(rx.data(), out);
            const bool parityRow = j > i && i % 8 == 7 && j % 8 == 7;  // both in the row of column parity: refused
            (r == 0 && !memcmp(out, lc.data(), 9) && !parityRow ? lcOk : r == 1 && parityRow ? lcRefused : lcBad)++;
        }
        bool null = true;
        for (int d : centre(0, 0, 0, nullptr)) null &= d == 0;
        uint8_t zero[128] = {0};
        null &= DmrDecoder::embLcDecode(zero, out) == 0 && out[0] == 0 && out[8] == 0;
        CHECK(dmin == 6 && hmin == 4 && embBad == 0 && fixed == 128 * 136 && refused == 128 * 560 && lcBad == 0 && lcOk == 128 * 129 / 2 - 120 && lcRefused == 120 &&
              DmrDecoder::embLcDecode(embLc(lc, 1).data(), out) == 2 && null,
              "Codes der eingebetteten Signalisierung: QR(16,7,6) Mindestabstand %d, %ld Fehlermuster bis 2 Bit korrigiert, %ld mit 3 Bit abgelehnt; Hamming(16,11,4) Mindestabstand %d; eingebettete LC mit %ld Mustern bis 2 Bitfehler richtig, %ld abgelehnt, %ld falsch",
              dmin, fixed, refused, hmin, lcOk, lcRefused, lcBad);
    }
    // ---- Talker alias and position in the embedded LC (TS 102 361-2 clauses 5.4.3, 7.1.1.3-7.1.1.5)
    {
        // A repeater call whose superframes carry in turn: the group call LC, the talker alias
        // (header and blocks) and GPS Info. `drop` = this LC of the first round is sent with a
        // wrong checksum; `from` = the receiver is switched on at this superframe.
        struct Case { const char* name; int format; std::vector<unsigned> units; std::string want; int drop, from; };
        const double lat = 52.52, lon = -13.405;  // west: negative
        for (const Case& k : {
                 Case{"7-Bit-ASCII, 23 Zeichen (Kopf + 2 Blöcke)", 0, unitsOf("DL1ABC Erika Mustermann"), "DL1ABC Erika Mustermann", -1, 0},
                 Case{"7-Bit-ASCII, 31 Zeichen (Kopf + 3 Blöcke)", 0, unitsOf("DL1ABC Erika Mustermann Berlin1"), "DL1ABC Erika Mustermann Berlin1", -1, 0},
                 Case{"ISO 8859-1", 1, {'J', 0xF6, 'r', 'g', ' ', 'M', 0xFC, 'l', 'l', 'e', 'r'}, "J\u00f6rg M\u00fcller", -1, 0},
                 Case{"UTF-8", 2, unitsOf("Zo\u00eb \u6771\u4eac DB0XYZ"), "Zo\u00eb \u6771\u4eac DB0XYZ", -1, 0},
                 Case{"UTF-16BE", 3, {'Z', 'o', 0xEB, ' ', 0x6771, 0x4EAC, ' ', 'D', 'B', '0'}, "Zo\u00eb \u6771\u4eac DB0", -1, 0},
                 Case{"UTF-8 mit Steuerzeichen, Trennzeichen und kaputter Folge", 2, {'A', '|', 'B', 0x07, 'C', 0xE6, 'D', 0xC3}, "A B C?D?", -1, 0},
                 Case{"Block 1 in der ersten Runde mit falscher Prüfsumme", 0, unitsOf("DL1ABC Erika Mustermann"), "DL1ABC Erika Mustermann", 2, 0},
                 Case{"Einstieg beim letzten Block", 0, unitsOf("DL1ABC Erika Mustermann"), "DL1ABC Erika Mustermann", -1, 3}}) {
            Emb e = {5, lc9(0, 262, 2621234), true};
            e.more = aliasLcs(k.format, k.units);
            e.more.push_back(gpsLc(1, lat, lon));
            const int round = 1 + (int)e.more.size();
            std::vector<std::vector<int>> slot1, slot2;
            std::vector<Frame> sent;
            slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
            for (auto& b : voiceCall(3 * round, sent, 1, &e)) slot1.push_back(b);
            if (k.drop >= 0) {
                // the same LC with a checksum one too high in place of the right one
                const auto wrong = embLc(e.more[k.drop - 1], 1);
                for (int b = 1; b <= 4; b++)
                    for (int i = 0; i < 16; i++) slot1[1 + 6 * k.drop + b][58 + i] = wrong[32 * (b - 1) + 2 * i] << 1 | wrong[32 * (b - 1) + 2 * i + 1];
            }
            slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
            for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(idle());
            Heard h = hear(discriminator(bsSymbols(slot1, slot2)), k.from ? bsBurstAt(1 + 6 * k.from) - 200 : 0);
            // Header events: the alias, once complete, as wanted and never anything else; the position
            int aliasOk = 0, aliasBad = 0, pos = 0, posBad = 0, ids = 0;
            long firstAlias = -1;
            std::string last;
            for (size_t i = 0; i < h.ev.size(); i++) {
                const auto& ev = h.ev[i];
                if (ev.kind != DmrDecoder::Event::Header) continue;
                ids += ev.src != 2621234 && ev.src != 0;
                if (!ev.alias.empty()) { (ev.alias == k.want ? aliasOk : aliasBad)++; if (firstAlias < 0) firstAlias = h.at[i]; }
                if (ev.position) (std::fabs(ev.latitude - lat) < 180.0 / 16777216 && std::fabs(ev.longitude - lon) < 360.0 / 33554432 ? pos : posBad)++;
                last = ev.alias;
            }
            // superframe in which the alias was complete: the last of its LCs in round 1, or the
            // one missed in round 1 when it comes again in round 2
            const int need = (int)e.more.size() - 1;
            const int at = k.drop >= 0 ? round + k.drop : k.from ? round + k.from - 1 : need;
            const long start = h.first(DmrDecoder::Event::VoiceStart);
            const long sf = firstAlias < 0 ? -1 : (firstAlias - start + (k.from ? 6 * 2880 * (long)k.from : 0)) / (6 * 2880);
            CHECK(aliasOk >= 1 && aliasBad == 0 && last == k.want && pos >= 1 && posBad == 0 && ids == 0 && sf == at && h.traced(DmrDecoder::Burst::EmbLcChecksum) == (k.drop >= 0 ? 1 : 0),
                  "Sprecher-Alias %s: «%s» im %ld. Superrahmen (erwartet im %d.), %d Meldungen mit anderem Alias, Position %s",
                  k.name, last.c_str(), sf + 1, at + 1, aliasBad, pos && !posBad ? "richtig" : "falsch");
        }
        // No alias from a header alone when its length asks for blocks that never come, none
        // without the header, no position when the radio says it does not know it (error 7).
        Emb e = {5, lc9(0, 262, 2621234), true};
        const auto parts = aliasLcs(0, unitsOf("DL1ABC Erika Mustermann"));
        e.more = {parts[0], parts[2], gpsLc(7, 52.52, 13.405)};
        std::vector<std::vector<int>> slot1, slot2;
        std::vector<Frame> sent;
        slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
        for (auto& b : voiceCall(8, sent, 1, &e)) slot1.push_back(b);
        slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
        for (size_t i = 0; i < slot1.size(); i++) slot2.push_back(idle());
        Heard h = hear(discriminator(bsSymbols(slot1, slot2)));
        int alias = 0, pos = 0;
        for (auto& ev : h.ev) { alias += !ev.alias.empty(); pos += ev.position; }
        CHECK(alias == 0 && pos == 0 && h.traced(DmrDecoder::Burst::EmbLc) == 8 && h.exact(1, sent) == (int)sent.size(),
              "Sprecher-Alias ohne Block 1, Position «unbekannt»: %d Meldungen mit Alias, %d mit Position, %d eingebettete LC gelesen", alias, pos, h.traced(DmrDecoder::Burst::EmbLc));
    }
    // ---- A voice transmission is followed from superframe to superframe (20 s calls on a repeater)
    {
        // Burst A of superframes 3, 6 and 9 of 12 has a sync word the decoder cannot find (6
        // of 24 symbols wrong). Only those three bursts may be missing, and the embedded LC of
        // every superframe is read. (Before: the whole superframe went with its burst A.)
        Quality q = quality(12, 0, 0.003f, {2, 5, 8});
        CHECK(q.lost == 3 && q.errors == 0 && q.lcs == 12 && q.extra == 0,
              "Burst A von 3 der 12 Superrahmen ohne auffindbaren Sync: %d von %d Sprachbursts fehlen, %ld Bitfehler, %d eingebettete LC", q.lost, q.bursts, q.errors, q.lcs);
        // The transmitter's clock against the receiver's: +-50 and +-100 ppm, 20 s, first
        // nearly without noise (every bit must be right), then with noise.
        for (int ppm : {50, -50, 100, -100}) {
            Quality clean = quality(55, ppm, 0.003f), noisy = quality(55, ppm, 0.075f);
            CHECK(clean.lost == 0 && clean.errors == 0 && noisy.lostPct() <= 1.5 && noisy.ber() < 0.6,
                  "Sendertakt %+d ppm, 20 s: ohne Rauschen %d Bursts verloren, %ld Bitfehler; Rauschen 0.075: %.1f %% der Bursts verloren, %.2f %% Bitfehler",
                  ppm, clean.lost, clean.errors, noisy.lostPct(), noisy.ber());
        }
        // Noise at which sync words fail the search and the speech has 4 % bit errors (0 ppm):
        // the superframes are read all the same. (The noise levels of these checks were 0.03
        // and 0.04 before the decoder had its receive filter; it now stands about 2.5 times
        // the noise for the same bit errors.)
        Quality n4 = quality(55, 0, 0.125f);
        CHECK(n4.lostPct() <= 3 && n4.lcs >= 10, "Rauschen 0.125, 20 s: %.1f %% der Bursts verloren, %.2f %% Bitfehler, %d von 55 eingebetteten LC", n4.lostPct(), n4.ber(), n4.lcs);
        // A data burst with a broken slot type in place of burst D of the second superframe:
        // bursts E and F of that superframe still come.
        Quality d = quality(4, 0, 0.003f, {}, {6 + 3});
        CHECK(d.lost == 0 && d.errors == 0 && d.lcs == 3 && d.ends == 1, "Daten-Burst mit kaputtem Slot-Typ an Stelle eines Sprachbursts: %d der übrigen %d Sprachbursts fehlen, %d eingebettete LC", d.lost, d.bursts, d.lcs);
        // The transmitter goes without terminator, random symbols follow for 2 s: the chain
        // gives up after six unconfirmed bursts, the call ends once. 100 such endings: a burst
        // of the tail is handed out only where random bits make a readable EMB with the
        // call's colour code (1.7 % of them; then the chain also reads on).
        Quality t;
        for (unsigned seed = 1; seed <= 100; seed++) t += quality(1, 0, 0.003f, {}, {}, 9600, seed);
        CHECK(t.lost == 0 && t.errors == 0 && t.extra <= 20 && t.dropped >= 600 - t.extra && t.dropped <= 600 + 6 * t.extra && t.ends == 100,
              "100-mal Sender weg ohne Endekennung, danach 2 s Zufallssymbole: %d Bursts danach gelesen und verworfen, %d ausgegeben, %d Enden", t.dropped, t.extra, t.ends);
    }
    // ---- Encrypted calls (privacy): Privacy bit of the service options (TS 102 361-2 table 7.11)
    // and PI header (TS 102 361-1 clause 5.1.2.1). Announced as encrypted, no voice frames handed out.
    {
        struct Case { const char* name; bool lcBit, embBit, pi, late; int piCrc; bool want; };
        for (const Case& k : {Case{"Privacy-Bit im Kopf und in der eingebetteten LC", true, true, false, false, 0, true},
                              Case{"PI-Kopf nach dem Kopf, Privacy-Bit nicht gesetzt", false, false, true, false, 0, true},
                              Case{"PI-Kopf allein (Bündelfunk), Privacy-Bit in der eingebetteten LC", false, true, true, true, 0, true},
                              Case{"Späteinstieg, Privacy-Bit nur in der eingebetteten LC", false, true, false, true, 0, true},
                              Case{"PI-Kopf mit falscher CRC, sonst offen", false, false, true, false, 1, false}}) {
            // slot 1: the call of the case (3 superframes), then an open call of the same radio;
            // slot 2: an open call all the time
            std::vector<std::vector<int>> slot1, slot2;
            std::vector<Frame> first, second, other;
            const Emb e = {5, lc9(0, 262, 2621234, k.embBit ? kPrivacy : 0), true}, e2 = {5, lc9(0, 9, 2635678), true};
            if (!k.late) slot1.push_back(dataBurst(5, 1, 262, 2621234, false, 0, k.lcBit ? kPrivacy : 0));
            if (k.pi) slot1.push_back(piHeader(5, 0, k.piCrc));
            for (auto& b : voiceCall(3, first, 1, &e)) slot1.push_back(b);
            slot1.push_back(dataBurst(5, 2, 262, 2621234, false, 0, k.embBit ? kPrivacy : 0));
            const size_t firstBursts = slot1.size();
            slot1.push_back(dataBurst(5, 1, 262, 2621234, false));
            for (auto& b : voiceCall(2, second, 1, &e5)) slot1.push_back(b);
            slot1.push_back(dataBurst(5, 2, 262, 2621234, false));
            slot2.push_back(dataBurst(5, 1, 9, 2635678, false));
            for (auto& b : voiceCall((int)slot1.size() / 6, other, 1, &e2)) slot2.push_back(b);
            while (slot2.size() < slot1.size()) slot2.push_back(idle());
            Heard h = hear(discriminator(bsSymbols(slot1, slot2)));
            // slot 1: frames handed out during the first call, flags of its events, the second call
            const long split = (long)bsBurstAt(firstBursts) ;
            int enc = 0, open = 0, endEnc = 0, later = 0;
            for (size_t i = 0; i < h.ev.size(); i++) {
                const auto& ev = h.ev[i];
                if (ev.slot != 1) { later += ev.encrypted; continue; }
                if (h.at[i] >= split) { later += ev.encrypted; continue; }
                if (ev.kind == DmrDecoder::Event::Header) (ev.encrypted ? enc : open)++;
                if (ev.kind == DmrDecoder::Event::VoiceEnd) endEnc += ev.encrypted;
            }
            // frames of the first call handed out: all of slot 1 but those of the second call
            const int out1 = h.inSlot(1) - (int)second.size();
            std::vector<Frame> all = first;
            all.insert(all.end(), second.begin(), second.end());
            const bool voice = k.want ? (k.late && !k.pi ? out1 <= 15 : out1 == 0) : h.exact(1, all) == (int)all.size();
            CHECK(voice && (k.want ? enc >= 1 && endEnc == 1 : enc == 0 && endEnc == 0) && later == 0 && h.exact(2, other) == (int)other.size() &&
                  h.count(DmrDecoder::Event::VoiceStart) == 3 && h.traced(DmrDecoder::Burst::CrcBad) == (k.piCrc ? 1 : 0),
                  "%s: %d Meldungen «verschlüsselt», %d Sprachrahmen des Gesprächs ausgegeben (von %zu), Folgegespräch und anderer Zeitschlitz offen: %d von %zu und %d von %zu Rahmen",
                  k.name, enc + endEnc, out1, first.size(), h.inSlot(1) - out1, second.size(), h.exact(2, other), other.size());
        }
    }
    // ---- Handhelds: no CACH. Voice bursts B-F belong to the slot of their burst A.
    {
        // call of one handheld: header, three superframes, terminator; `dataSync` = index of its
        // data sync word in DmrDecoder::kSync (voice = the next one)
        struct Call { Handheld hh; std::vector<Frame> sent; uint32_t tg, id; };
        auto call = [](int dataSync, int slot, uint32_t tg, uint32_t id, double ferr, double amp) {
            Call c{{{}, slot, ferr, amp}, {}, tg, id};
            c.hh.bursts.push_back(dataBurst(7, 1, tg, id, false, dataSync));
            const Emb e = emb(7, tg, id);
            for (auto& b : voiceCall(3, c.sent, dataSync + 1, &e)) c.hh.bursts.push_back(b);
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
        {
            // the same handheld heard without its header (through AnalogRx): colour code and
            // IDs from the embedded signalling
            Call c = call(2, 1, 9, 2621234, 300, 0.5);
            c.hh.bursts[0].clear();
            Heard h = hearIq(keyed({c.hh}, fs, off, noise), off);
            const Heard::Headers n = h.headers(7, 9, 2621234);
            CHECK(n.right == 1 && n.ccOnly == 1 && n.wrong == 0 && h.exact(1, c.sent) == (int)c.sent.size() && (int)h.ev.size() == 4,
                  "Handfunkgerät ohne Kopf: %d Meldung nur mit Farbcode 7, %d mit TG 9/ID 2621234, %d mit falschen Angaben, %zu Meldungen", n.ccOnly, n.right, n.wrong, h.ev.size());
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
        for (auto& b : voiceCall(2, sent, 1, &e5)) slot1.push_back(b);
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
        // The pulse (clause 10.2.2.3): the symbol stream +3 +3 -3 -3 ... must come out of the
        // transmit filter as a 1.2 kHz sine wave with a peak deviation of sqrt(2) x 1944 Hz
        // = 2749 Hz, and through the other root raised cosine (here +-8 symbols) every symbol
        // must sit at its 1944 Hz again.
        std::vector<int> test;
        for (int i = 0; i < 200; i++) test.push_back(i % 4 < 2 ? 1 : 3);
        const std::vector<double> dev = shape(test, 10);
        double peak = 0, worst = 0;
        for (size_t i = 500; i < 1500; i++) peak = std::max(peak, std::fabs(dev[i]));
        for (int k = 50; k < 150; k++) {
            double v = 0;
            for (int n = -80; n <= 80; n++) v += dev[(size_t)(10 * k + 5 + n)] * rrc(n / 10.0) / 10;
            worst = std::max(worst, std::fabs(std::fabs(v) - 1944));
        }
        CHECK(std::fabs(peak - 2749) < 40 && worst < 20, "Sendeimpuls nach der Norm (Wurzel-Kosinus, 0,2): Prüfsignal mit %.0f Hz Spitzenhub (Soll 2749), nach dem Empfangsfilter höchstens %.0f Hz neben 1944 Hz", peak, worst);
    }
    capacityPlusTest();
    printf(fails ? "DMR TEST FAILED (%d)\n" : "dmr: all checks passed\n", fails);
    return fails ? 1 : 0;
}
