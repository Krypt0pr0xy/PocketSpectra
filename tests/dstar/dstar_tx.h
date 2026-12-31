// D-STAR test transmitter: bit sync, frame sync, radio header (CRC, rate 1/2 code, interleaver,
// scrambler), voice frames with random voice bits and real slow data (text, header, GPS lines),
// end pattern; GMSK with BT 0.5 at +-1200 Hz. The voice bits of every frame are kept (voice) for
// the test of what the decoder hands to the codec. Written from the layout verified for dstar.h, with
// its own coder and its own form of the interleaver (place in the sent order computed, not
// looked up); the decoder's constants are checked against the references' tables in the test.
#pragma once
#include "dstar.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

struct DstarTx {
    std::vector<uint8_t> bits;  // in the order sent
    std::vector<std::array<uint8_t, 72>> voice;  // the voice bits of each frame sent, in the order sent
    std::mt19937 rng{7};

    void word(uint64_t w, int n) { for (int i = n - 1; i >= 0; i--) bits.push_back((w >> i) & 1); }
    void octets(const uint8_t* p, int n) { for (int i = 0; i < n; i++) for (int b = 0; b < 8; b++) bits.push_back((p[i] >> b) & 1); }
    void bitSync(int n = 64) { for (int i = 0; i < n; i++) bits.push_back(i % 2 == 0); }
    void frameSync() { word(0x7650, 15); }  // 111011001010000

    // the 41 octets of a header: flags, RPT2, RPT1, UR, MY, suffix, CRC
    static std::vector<uint8_t> header(const std::string& rpt2, const std::string& rpt1, const std::string& ur, const std::string& my,
                                       const std::string& suffix, uint8_t flag1 = 0) {
        std::vector<uint8_t> h(41, ' ');
        h[0] = flag1; h[1] = h[2] = 0;
        auto put = [&](int at, const std::string& s, size_t n) { for (size_t i = 0; i < n && i < s.size(); i++) h[(size_t)at + i] = (uint8_t)s[i]; };
        put(3, rpt2, 8); put(11, rpt1, 8); put(19, ur, 8); put(27, my, 8); put(35, suffix, 4);
        uint16_t c = 0xFFFF;  // CRC-16/X-25
        for (int i = 0; i < 39; i++) {
            c ^= h[(size_t)i];
            for (int b = 0; b < 8; b++) c = c & 1 ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1);
        }
        c = (uint16_t)~c;
        h[39] = (uint8_t)(c & 0xFF); h[40] = (uint8_t)(c >> 8);
        return h;
    }
    // header octets -> the 660 bits sent
    static std::vector<uint8_t> headerBits(const std::vector<uint8_t>& h) {
        std::vector<uint8_t> coded;
        int d1 = 0, d2 = 0;
        for (int t = 0; t < 330; t++) {
            int d = t < 328 ? (h[(size_t)(t >> 3)] >> (t & 7)) & 1 : 0;
            coded.push_back((uint8_t)(d ^ d1 ^ d2));
            coded.push_back((uint8_t)(d ^ d2));
            d2 = d1; d1 = d;
        }
        // matrix of 24 columns filled row by row (rows of 24, the last of 12), sent column by column
        std::vector<uint8_t> sent(660);
        for (int p = 0; p < 660; p++) {
            int k = p % 24, m = p / 24;
            int before = k <= 12 ? 28 * k : 28 * 12 + 27 * (k - 12);
            sent[(size_t)(before + m)] = coded[(size_t)p];
        }
        // scrambler x^7 + x^4 + 1 from all ones
        unsigned reg = 0x7F;
        for (auto& b : sent) {
            unsigned o = ((reg >> 3) ^ (reg >> 6)) & 1;
            reg = (reg << 1 | o) & 0x7F;
            b ^= (uint8_t)o;
        }
        return sent;
    }
    void sendHeader(const std::vector<uint8_t>& h) { auto b = headerBits(h); bits.insert(bits.end(), b.begin(), b.end()); }

    // one frame: 72 random voice bits and three octets of data
    void frame(const uint8_t data[3]) {
        voice.emplace_back();
        for (int i = 0; i < 72; i++) bits.push_back(voice.back()[(size_t)i] = (uint8_t)(rng() & 1));
        octets(data, 3);
    }
    // n superframes (21 frames each): the data sync, then the slow data blocks of `blocks` from
    // `at` on (6 octets each, sent scrambled), filler when they run out
    void superframes(int n, const std::vector<uint8_t>& blocks, size_t* at) {
        static const uint8_t sync[3] = {0x55, 0x2D, 0x16}, scr[3] = {0x70, 0x4F, 0x93};
        for (int s = 0; s < n; s++) {
            frame(sync);
            for (int f = 0; f < 20; f++) {
                uint8_t d[3];
                for (int i = 0; i < 3; i++) {
                    uint8_t v = *at < blocks.size() ? blocks[(*at)++] : 0x66;
                    d[i] = v ^ scr[i];
                }
                frame(d);
            }
        }
    }
    void end() { word(0xAAAAAAAA135EULL, 48); }

    // slow data blocks
    static void text(std::vector<uint8_t>& out, const std::string& t20) {
        for (int b = 0; b < 4; b++) {
            out.push_back((uint8_t)(0x40 | b));
            for (int i = 0; i < 5; i++) out.push_back((uint8_t)t20[(size_t)(5 * b + i)]);
        }
    }
    static void headerBlocks(std::vector<uint8_t>& out, const std::vector<uint8_t>& h) {
        for (int at = 0; at < 41; at += 5) {
            int n = std::min(5, 41 - at);
            out.push_back((uint8_t)(0x50 | n));
            for (int i = 0; i < 5; i++) out.push_back(i < n ? h[(size_t)(at + i)] : 0x66);
        }
        while (out.size() % 60) out.push_back(0x66);  // the next superframe starts with a new block
    }
    static void gps(std::vector<uint8_t>& out, const std::string& lines) {
        for (size_t at = 0; at < lines.size(); at += 5) {
            size_t n = std::min<size_t>(5, lines.size() - at);
            out.push_back((uint8_t)(0x30 | n));
            for (size_t i = 0; i < 5; i++) out.push_back(i < n ? (uint8_t)lines[at + i] : 0x66);
        }
    }
    // fills the superframe (20 frames = 60 octets = 10 blocks)
    static void pad(std::vector<uint8_t>& out) { while (out.size() % 60) out.push_back(0x66); }
};

// Bits -> deviation in Hz at `fs`: NRZ (a one is the lower frequency unless `invert`) through a
// Gaussian filter of `bt` x bit rate, +-1200 Hz; `clock` = bit rate error (1e-4 = 100 ppm);
// `lead`/`trail` seconds of unmodulated carrier around it
inline std::vector<double> gmsk(const std::vector<uint8_t>& bits, double fs, double bt = 0.5, bool invert = false, double clock = 0,
                                double lead = 0.05, double trail = 0.05) {
    const double sps = fs / (4800 * (1 + clock)), a = M_PI * bt * std::sqrt(2 / std::log(2.0));
    const size_t n0 = (size_t)(lead * fs), ns = n0 + (size_t)(bits.size() * sps) + (size_t)(trail * fs);
    std::vector<double> dev(ns, 0.0);
    for (size_t b = 0; b < bits.size(); b++) {
        double c = (double)n0 + ((double)b + 0.5) * sps, lv = (bits[b] ? -1200.0 : 1200.0) * (invert ? -1 : 1);
        for (long i = (long)(c - 3 * sps); i <= (long)(c + 3 * sps); i++) {
            if (i < 0 || i >= (long)ns) continue;
            double t = ((double)i - c) / sps;  // in bits
            dev[(size_t)i] += lv * 0.5 * (std::erf(a * (t + 0.5)) - std::erf(a * (t - 0.5)));
        }
    }
    return dev;
}
