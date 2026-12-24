// Test transmitter for 9600 Bd packet radio (G3RUH): AX.25 frames -> CRC-16/X.25 -> flags and bit
// stuffing -> NRZI -> scrambler 1 + x^12 + x^17 -> shaped FSK on a carrier, as u8 I/Q at
// 1.92 MS/s like the stick delivers it. Written from the descriptions of the modem (K9NG/G3RUH)
// and of AX.25 2.2, independent of the decoder in app/src/main/cpp/packet.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

namespace ptx {

typedef std::vector<uint8_t> Bytes;

struct Addr { const char* call; int ssid; bool flag; };  // flag: has-been-repeated / command bit

// address field + control (+ PID) + information, without CRC
inline Bytes ax25(const std::vector<Addr>& a, int control, int pid, const Bytes& info) {
    Bytes f;
    for (size_t i = 0; i < a.size(); i++) {
        std::string c = a[i].call;
        c.resize(6, ' ');
        for (char ch : c) f.push_back((uint8_t)(ch << 1));
        f.push_back((uint8_t)(0x60 | (a[i].flag ? 0x80 : 0) | (a[i].ssid << 1) | (i + 1 == a.size() ? 1 : 0)));
    }
    f.push_back((uint8_t)control);
    if (pid >= 0) f.push_back((uint8_t)pid);
    f.insert(f.end(), info.begin(), info.end());
    return f;
}
inline Bytes text(const char* s) { return Bytes(s, s + std::char_traits<char>::length(s)); }

// ITU-T X.25 frame check sequence, bit by bit as the recommendation describes it: the remainder
// of the bits (first 16 inverted) divided by x^16 + x^12 + x^5 + 1, inverted, sent high order first
inline void appendFcs(Bytes& f) {
    unsigned r = 0xFFFF;
    for (uint8_t byte : f)
        for (int i = 0; i < 8; i++) {  // bits in the order they are sent: LSB first
            unsigned in = (byte >> i) & 1, top = (r >> 15) & 1;
            r = (r << 1) & 0xFFFF;
            if (in ^ top) r ^= 0x1021;
        }
    r ^= 0xFFFF;
    // sent starting with the coefficient of x^15: as bytes LSB first that is the bit-reversed value
    unsigned rev = 0;
    for (int i = 0; i < 16; i++) if (r & (1u << (15 - i))) rev |= 1u << i;
    f.push_back((uint8_t)(rev & 255));
    f.push_back((uint8_t)(rev >> 8));
}

// HDLC bits of one transmission: [preamble] flags, the frames (with CRC appended here) separated
// by [between] flags, two closing flags
inline std::vector<int> hdlcBits(const std::vector<Bytes>& frames, int preamble, int between = 1, int corruptFrame = -1) {
    std::vector<int> b;
    auto flag = [&](int n) { for (int k = 0; k < n; k++) for (int i = 0; i < 8; i++) b.push_back((0x7E >> i) & 1); };
    flag(preamble);
    for (size_t k = 0; k < frames.size(); k++) {
        Bytes f = frames[k];
        appendFcs(f);
        if ((int)k == corruptFrame) f[f.size() / 2] ^= 0x10;  // one bit wrong after the CRC was made
        int ones = 0;
        for (uint8_t byte : f)
            for (int i = 0; i < 8; i++) {
                int bit = (byte >> i) & 1;
                b.push_back(bit);
                ones = bit ? ones + 1 : 0;
                if (ones == 5) { b.push_back(0); ones = 0; }
            }
        flag(k + 1 < frames.size() ? between : 2);
    }
    return b;
}

// NRZI (a zero changes the level), then the self-synchronising scrambler: each bit sent is the
// data bit XOR the bits sent 12 and 17 places earlier
inline std::vector<int> line(const std::vector<int>& bits) {
    std::vector<int> out;
    int level = 0;
    uint32_t sent = 0x1ABCD;  // any register content
    for (int b : bits) {
        if (!b) level ^= 1;
        int s = (level ^ (int)(sent >> 11) ^ (int)(sent >> 16)) & 1;
        sent = (sent << 1) | (uint32_t)s;
        out.push_back(s);
    }
    return out;
}

struct Channel {
    double fs = 1920000;      // sample rate of the I/Q stream
    double carrier = 200000;  // receiver offset the station is tuned to
    double ferr = 0;          // frequency error of the sender in Hz
    double dev = 3000;        // deviation in Hz (negative: inverted sender)
    double baud = 9600;
    double amp = 50;          // carrier amplitude in counts (of 127)
    double noise = 1;         // noise per component in counts
    unsigned seed = 1;
};

// Channel SNR in dB in 25 kHz for a setting
inline double snrDb(const Channel& c) { return 10 * log10(c.amp * c.amp / (2 * c.noise * c.noise * 25000 / c.fs)); }

// Appends [gap] seconds of noise, then one transmission of the line bits, to the u8 I/Q stream.
inline void transmit(std::vector<uint8_t>& iq, const std::vector<int>& lineBits, const Channel& c, double gap, std::mt19937& rng) {
    std::normal_distribution<float> nd(0, (float)c.noise);
    auto put = [&](double i, double q) {
        iq.push_back((uint8_t)std::clamp((int)lrint(127.4 + i + nd(rng)), 0, 255));
        iq.push_back((uint8_t)std::clamp((int)lrint(127.4 + q + nd(rng)), 0, 255));
    };
    for (size_t i = 0; i < (size_t)(gap * c.fs); i++) put(0, 0);
    const double spb = c.fs / c.baud;
    size_t ns = (size_t)(lineBits.size() * spb);
    // Gaussian low-pass on the NRZ signal (BT 0.5), computed every 25th of a bit (every 8th sample
    // at 1.92 MS/s, every sample at 240 kS/s)
    const int st = std::max(1, (int)(spb / 25));
    int half = (int)(1.5 * spb);
    std::vector<float> g(2 * half + 1);
    double sigma = sqrt(log(2.0)) / (2 * M_PI * 0.5) * spb, gs = 0;
    for (int i = -half; i <= half; i += st) gs += g[i + half] = (float)exp(-i * i / (2 * sigma * sigma));
    double ph = 0, s = 0;
    for (size_t i = 0; i < ns; i++) {
        if (i % st == 0) {
            s = 0;
            for (int k = -half; k <= half; k += st) {
                long j = (long)i + k;
                int bit = j < 0 ? lineBits.front() : lineBits[std::min((size_t)(j / spb), lineBits.size() - 1)];
                s += (bit ? 1 : -1) * g[k + half];
            }
            s /= gs;
        }
        ph += 2 * M_PI * (c.carrier + c.ferr + c.dev * s) / c.fs;
        put(c.amp * cos(ph), c.amp * sin(ph));
    }
}

}  // namespace ptx
