// System Fusion test transmitter: frames of sync, FICH (CRC, Golay, rate 1/2 code, interleaver)
// and payload with real data channels (whitening, CRC, code, interleaver) between random voice
// dibits; header, V/D mode 1, V/D mode 2, Voice FR and terminator frames; C4FM as 4FSK through a
// root raised cosine filter (roll-off 0.2) at +-900 / +-2700 Hz. Written from the layout
// verified for ysf.h with its own coder; the whitening sequence is the published table. The voice
// channels are random unless voiceOf gives their dibits (the test's own voice coder).
#pragma once
#include "ysf.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

struct YsfTx {
    std::vector<int> sym;  // dibits in the order sent
    std::mt19937 rng{5};
    // the dibits of the voice channel of block `block` (0..4) of a frame of data type dt; empty: random
    std::function<std::vector<int>(int dt, int fn, int ft, int block)> voiceOf;

    static void bitsOf(std::vector<uint8_t>& out, uint32_t v, int n) { for (int i = n - 1; i >= 0; i--) out.push_back((v >> i) & 1); }
    // bits + 4 tail zeros -> rate 1/2, constraint length 5 -> dibits, interleaved in rows of 20
    static std::vector<int> code(std::vector<uint8_t> bits, int rows) {
        bits.insert(bits.end(), 4, 0);
        std::vector<int> coded;
        int d1 = 0, d2 = 0, d3 = 0, d4 = 0;
        for (uint8_t d : bits) {
            coded.push_back((d ^ d3 ^ d4) << 1 | (d ^ d1 ^ d2 ^ d4));
            d4 = d3; d3 = d2; d2 = d1; d1 = d;
        }
        std::vector<int> sent(coded.size());
        for (size_t i = 0; i < coded.size(); i++) sent[(i % (size_t)rows) * 20 + i / (size_t)rows] = coded[i];
        return sent;
    }
    static uint16_t crc(const uint8_t* d, size_t n) {  // CRC-16/XMODEM, inverted
        uint16_t c = 0;
        for (size_t i = 0; i < n; i++) {
            c ^= (uint16_t)(d[i] << 8);
            for (int b = 0; b < 8; b++) c = c & 0x8000 ? (uint16_t)(c << 1 ^ 0x1021) : (uint16_t)(c << 1);
        }
        return (uint16_t)~c;
    }
    // FICH: 100 dibits
    static std::vector<int> fich(int fi, int cm, int fn, int ft, int dt, bool dev = false, int sq = 0, int bn = 0, int bt = 0) {
        uint8_t f[6] = {(uint8_t)(fi << 6 | cm << 2 | bn), (uint8_t)(bt << 6 | fn << 3 | ft), (uint8_t)((dev ? 0x40 : 0) | dt), (uint8_t)sq, 0, 0};
        uint16_t c = crc(f, 4);
        f[4] = (uint8_t)(c >> 8); f[5] = (uint8_t)c;
        uint32_t w[4] = {(uint32_t)(f[0] << 4 | f[1] >> 4), (uint32_t)((f[1] & 15) << 8 | f[2]), (uint32_t)(f[3] << 4 | f[4] >> 4), (uint32_t)((f[4] & 15) << 8 | f[5])};
        std::vector<uint8_t> bits;
        for (uint32_t x : w) bitsOf(bits, YsfDecoder::golay(x), 24);
        return code(bits, 5);
    }
    // data channel: n = 20 octets -> 180 dibits, n = 10 -> 100 dibits
    static std::vector<int> dch(const uint8_t* data, int n) {
        // MMDVMHost YSFPayload.cpp WHITENING_DATA
        static const uint8_t white[20] = {0x93, 0xD7, 0x51, 0x21, 0x9C, 0x2F, 0x6C, 0xD0, 0xEF, 0x0F, 0xF8, 0x3D, 0xF1, 0x73, 0x20, 0x94, 0xED, 0x1E, 0x7C, 0xD8};
        uint8_t o[22];
        for (int i = 0; i < n; i++) o[i] = data[i] ^ white[i];
        uint16_t c = crc(o, (size_t)n);
        o[n] = (uint8_t)(c >> 8); o[n + 1] = (uint8_t)c;
        std::vector<uint8_t> bits;
        for (int i = 0; i < n + 2; i++) bitsOf(bits, o[i], 8);
        return code(bits, n == 20 ? 9 : 5);
    }
    static std::vector<uint8_t> two(const std::string& a, const std::string& b) {
        std::vector<uint8_t> d(20, ' ');
        for (size_t i = 0; i < 10 && i < a.size(); i++) d[i] = (uint8_t)a[i];
        for (size_t i = 0; i < 10 && i < b.size(); i++) d[10 + i] = (uint8_t)b[i];
        return d;
    }

    // one frame: sync, FICH, payload of 5 x 72 dibits (the voice channel where no data channel is)
    void frame(const std::vector<int>& fichDibits, const std::vector<int>& dch1, int per1, const std::vector<int>& dch2 = {}, int per2 = 0,
               int dt = -1, int fn = 0, int ft = 0) {
        static const uint8_t sync[5] = {0xD4, 0x71, 0xC9, 0x63, 0x4D};
        for (uint8_t b : sync) for (int i = 6; i >= 0; i -= 2) sym.push_back((b >> i) & 3);
        sym.insert(sym.end(), fichDibits.begin(), fichDibits.end());
        for (int b = 0; b < 5; b++) {
            const std::vector<int> v = dt >= 0 && voiceOf ? voiceOf(dt, fn, ft, b) : std::vector<int>();
            for (int i = 0; i < 72; i++) {
                const int k = i - per1 - per2;
                if (i < per1) sym.push_back(dch1[(size_t)(per1 * b + i)]);
                else if (i < per1 + per2) sym.push_back(dch2[(size_t)(per2 * b + i - per1)]);
                else sym.push_back(k < (int)v.size() ? v[(size_t)k] : (int)(rng() & 3));
            }
        }
    }
    struct Call { std::string dst, src, down, up, rem12 = "E0Abc     ", rem34 = "F5xyZ     "; int cm = 0, sq = 0; bool dev = false; };
    // header (fi = 0) or terminator (fi = 2)
    void edge(const Call& c, int fi, int dt) {
        auto a = two(c.dst, c.src), b = two(c.down, c.up);
        frame(fich(fi, c.cm, 0, 7, dt, c.dev, c.sq), dch(a.data(), 20), 36, dch(b.data(), 20), 36);
    }
    // V/D mode 1 frame fn (0..7): 20 octets of data channel
    void vd1(const Call& c, int fn) {
        std::vector<uint8_t> d = fn == 0 ? two(c.dst, c.src) : fn == 1 ? two(c.down, c.up) : fn == 2 ? two(c.rem12, c.rem34) : std::vector<uint8_t>(20, (uint8_t)(0x20 + fn));
        frame(fich(1, c.cm, fn, 7, 0, c.dev, c.sq), dch(d.data(), 20), 36, {}, 0, 0, fn, 7);
    }
    // V/D mode 2 frame fn (0..7): 10 octets of data channel
    void vd2(const Call& c, int fn) {
        const std::string* f[6] = {&c.dst, &c.src, &c.down, &c.up, &c.rem12, &c.rem34};
        std::vector<uint8_t> d = fn < 6 ? two(*f[fn], "") : std::vector<uint8_t>(20, (uint8_t)(0x20 + fn));
        frame(fich(1, c.cm, fn, 7, 2, c.dev, c.sq), dch(d.data(), 10), 20, {}, 0, 2, fn, 7);
    }
    // Voice FR frame: no data channel (the frame after the header with FN 0 and FT 1 has a third
    // callsign block in blocks 0-2: voiceOf leaves them random)
    void voiceFr(const Call& c, int fn, int ft = 7) { frame(fich(1, c.cm, fn, ft, 3, c.dev, c.sq), {}, 0, {}, 0, 3, fn, ft); }
    // Data FR frame: data channels only (random here)
    void dataFr(const Call& c, int fn) { frame(fich(1, c.cm, fn, 7, 1, c.dev, c.sq), {}, 0, {}, 0, 1, fn, 7); }
    // a whole transmission in V/D mode 1 or 2 (dt 0 / 2), Data FR (dt 1) or Voice FR (dt 3)
    void call(const Call& c, int dt, int frames, bool header = true, bool terminator = true) {
        if (header) edge(c, 0, dt);
        for (int i = 0; i < frames; i++) {
            if (dt == 0) vd1(c, i % 8);
            else if (dt == 1) dataFr(c, i % 8);
            else if (dt == 2) vd2(c, i % 8);
            else voiceFr(c, i % 8);
        }
        if (terminator) edge(c, 2, dt);
    }
};

// Dibits -> deviation in Hz at `fs`: levels +-1, +-3 x `unit` Hz (900, half deviation 450)
// through a root raised cosine filter; `clock` = symbol rate error; seconds of carrier around it
inline std::vector<double> c4fm(const std::vector<int>& sym, double fs, double unit = 900, double clock = 0, double lead = 0.05, double trail = 0.05,
                                bool invert = false) {
    auto rrc = [](double t) {
        const double a = 0.2;
        if (std::fabs(t) < 1e-9) return 1 - a + 4 * a / M_PI;
        if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-9) return a / std::sqrt(2.0) * ((1 + 2 / M_PI) * sin(M_PI / (4 * a)) + (1 - 2 / M_PI) * cos(M_PI / (4 * a)));
        return (sin(M_PI * t * (1 - a)) + 4 * a * t * cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - 16 * a * a * t * t));
    };
    const double sps = fs / (4800 * (1 + clock));
    const size_t n0 = (size_t)(lead * fs), ns = n0 + (size_t)((double)sym.size() * sps) + (size_t)(trail * fs);
    std::vector<double> dev(ns, 0.0);
    static const double lv[4] = {1, 3, -1, -3};
    for (size_t s = 0; s < sym.size(); s++) {
        double c = (double)n0 + ((double)s + 0.5) * sps, level = lv[sym[s]] * unit * (invert ? -1 : 1);
        for (long i = (long)(c - 8 * sps); i <= (long)(c + 8 * sps); i++) {
            if (i < 0 || i >= (long)ns) continue;
            dev[(size_t)i] += level * rrc(((double)i - c) / sps);
        }
    }
    return dev;
}
