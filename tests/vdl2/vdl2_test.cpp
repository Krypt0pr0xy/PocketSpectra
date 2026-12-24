// VDL2 host test: own transmitter (AVLC frames with ACARS + an XID frame, HDLC, interleaving over
// RS blocks, header with FEC, LFSR scrambling, D8PSK 10500 Bd with raised-cosine pulses) at
// 1.92 MS/s and 240 kS/s (the input in "Fokus") -> AnalogRx AM 25 kHz channel -> Vdl2Decoder.
// Checks addresses, frame kinds and the ACARS fields, with noise, a carrier offset and a header bit
// error, and a noise sweep at both inputs.
#include "analog_rx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

static uint32_t rev(uint32_t v, int n) { uint32_t r = 0; for (int i = 0; i < n; i++) r |= ((v >> i) & 1u) << (n - 1 - i); return r; }

static void addr(std::vector<uint8_t>& f, uint32_t a, int type, bool last) {
    uint32_t r = rev(((uint32_t)type << 24) | a, 28);
    for (int i = 0; i < 4; i++) f.push_back((uint8_t)(((r >> (7 * i)) & 0x7F) << 1) | (i == 3 && last ? 1 : 0));
}

static uint8_t parity(char c) { uint8_t v = (uint8_t)c; return (__builtin_popcount(v) & 1) ? v : (uint8_t)(v | 0x80); }

static std::vector<uint8_t> avlc(bool acars) {
    std::vector<uint8_t> f;
    addr(f, 0x10918A, 4, false);   // destination: ground station
    addr(f, 0x3C6444, 1, true);    // source: aircraft
    if (acars) {
        f.push_back(0x00);         // I-frame
        f.push_back(0xFF); f.push_back(0xFF); f.push_back(0x01);
        std::string a = std::string("2.D-AIRA") + (char)0x15 + "H1" + "1" + (char)0x02 + "M01A" + "LH1234" + "HELLO POCKET SPECTRA" + (char)0x03;
        for (char c : a) f.push_back(parity(c));
    } else {
        f.push_back(0xAF);         // U-frame (XID)
        for (int i = 0; i < 12; i++) f.push_back((uint8_t)(0x82 + i));
    }
    uint16_t c = (uint16_t)~Vdl2Decoder::fcs(f.data(), f.size());
    f.push_back(c & 0xFF);
    f.push_back(c >> 8);
    return f;
}

// one burst as phases per symbol
static std::vector<int> burst(int headerError) {
    // HDLC bit stream: flag, two frames, flag
    std::vector<uint8_t> hb;
    auto flag = [&] { for (int k = 0; k < 8; k++) hb.push_back((0x7E >> k) & 1); };
    flag();
    for (int fr = 0; fr < 2; fr++) {
        auto f = avlc(fr == 0);
        int ones = 0;
        for (uint8_t byte : f)
            for (int k = 0; k < 8; k++) {
                int b = (byte >> k) & 1;
                hb.push_back(b);
                ones = b ? ones + 1 : 0;
                if (ones == 5) { hb.push_back(0); ones = 0; }
            }
        flag();
    }
    uint32_t datalen = hb.size();
    uint32_t octets = (datalen + 7) / 8;
    while (hb.size() < octets * 8) hb.push_back(0);
    std::vector<uint8_t> payload(octets);
    for (uint32_t i = 0; i < octets; i++) for (int k = 0; k < 8; k++) payload[i] |= hb[8 * i + k] << k;
    // interleave (inverse of the receiver's column-wise read) - one block here, but keep it general
    uint32_t rows = (octets + 248) / 249, lastLen = octets % 249 ? octets % 249 : 249;
    std::vector<std::vector<uint8_t>> tab(rows, std::vector<uint8_t>(249, 0));
    for (uint32_t i = 0; i < octets; i++) tab[i / 249][i % 249] = payload[i];
    std::vector<uint8_t> data;
    uint32_t row = 0, col = 0;
    while (data.size() < octets) {
        if (row == rows - 1 && col >= lastLen) { row = 0; col++; }
        data.push_back(tab[row++][col]);
        if (row == rows) { row = 0; col++; }
    }
    uint32_t last = octets % 249;
    uint32_t fec = (octets / 249) * 6 + (last < 3 ? 0 : last < 31 ? 2 : last < 68 ? 4 : 6);
    // header: 000 + length (LSB first) + FEC making the syndrome 0
    uint32_t h = 0;
    for (uint32_t p = 0; p < 32; p++) {
        uint32_t cand = (rev(datalen, 17) << 5) | p;
        if (Vdl2Decoder::headerFec(cand) == 0) { h = cand; break; }
    }
    if (headerError) h ^= 1u << 9;  // one bit error, the header code corrects it
    std::vector<uint8_t> bits;
    for (int i = 24; i >= 0; i--) bits.push_back((h >> i) & 1);
    for (uint8_t v : data) for (int k = 0; k < 8; k++) bits.push_back((v >> k) & 1);
    for (uint32_t i = 0; i < fec; i++) for (int k = 0; k < 8; k++) bits.push_back(0);
    uint16_t lfsr = 0x6959;
    for (auto& v : bits) { uint8_t s = ((lfsr >> 0) ^ (lfsr >> 14)) & 1; lfsr = (uint16_t)((lfsr >> 1) | (s << 14)); v ^= s; }
    while (bits.size() % 3) bits.push_back(0);
    std::vector<int> ph;  // phase in multiples of 45 degrees
    for (int i = 0; i < 4; i++) ph.push_back(0);          // ramp-up
    for (int i = 0; i < 16; i++) ph.push_back(Vdl2Decoder::kPreamble[i]);
    int cur = 0;
    for (size_t i = 0; i < bits.size(); i += 3) {
        int tri = bits[i] << 2 | bits[i + 1] << 1 | bits[i + 2];
        int idx = 0;
        while (Vdl2Decoder::kGray[idx] != tri) idx++;
        cur += idx;
        ph.push_back(cur);
    }
    for (int i = 0; i < 3; i++) ph.push_back(cur);  // ramp-down
    return ph;
}

int main() {
    // The transmitter above takes its frame check from the decoder: a mistake there would cancel on
    // both sides. So the check itself against a value published outside this project: the FCS of
    // ISO/IEC 13239 (CRC-16/X-25 in the CRC catalogues) over "123456789" is 0x906E, the remainder
    // over a frame with its FCS 0xF0B8.
    {
        const uint8_t m[] = "123456789";
        const uint16_t c = (uint16_t)~Vdl2Decoder::fcs(m, 9);
        uint8_t f[11];
        memcpy(f, m, 9);
        f[9] = (uint8_t)(c & 0xFF); f[10] = (uint8_t)(c >> 8);
        CHECK(c == 0x906E && Vdl2Decoder::fcs(f, 11) == 0xF0B8, "FCS gegen den veröffentlichten Prüfwert: %04X (906E), Rest %04X (F0B8)", c, Vdl2Decoder::fcs(f, 11));
    }
    // At the full input and at the narrow one of "Fokus" (240 kS/s, the station 50 kHz beside the
    // centre as Engine::analogTune puts it), with the same noise density.
    struct Got { int frames = 0, acars = 0, xid = 0; bool fieldsOk = true; std::string first; };
    auto receive = [&](double fs, float noise, double ferr, int hdrErr, int bursts) {
        const double off = fs > 1e6 ? -300000 : -50000, sps = fs / 10500;
        std::vector<std::complex<double>> sym;
        auto gap = [&](int n) { for (int i = 0; i < n; i++) sym.push_back(0); };
        gap(500);
        for (int k = 0; k < bursts; k++) {
            for (int p : burst(hdrErr)) sym.push_back(std::polar(1.0, p * M_PI / 4 + 0.7));
            gap(800);
        }
        // raised cosine (alpha 0.6) pulses, +-5 symbols
        size_t ns = (size_t)(sym.size() * sps);
        std::vector<std::complex<double>> bb(ns);
        int span = 5;
        for (size_t s = 0; s < sym.size(); s++) {
            if (sym[s] == std::complex<double>(0)) continue;
            double c = s * sps;
            for (long i = (long)(c - span * sps); i <= (long)(c + span * sps); i++) {
                if (i < 0 || i >= (long)ns) continue;
                double t = (i - c) / sps, a = 0.6;
                double sinc = t == 0 ? 1 : sin(M_PI * t) / (M_PI * t);
                double den = 1 - 4 * a * a * t * t;
                double rc = std::fabs(den) < 1e-6 ? M_PI / 4 * sinc : sinc * cos(M_PI * a * t) / den;
                bb[i] += sym[s] * rc;
            }
        }
        // the same noise density at both rates; signal and noise turned down together where the
        // noise would pass 30 converter steps, as the gain control keeps the converter out of clipping
        const double sigma = noise * std::sqrt(fs / 1920000), k = std::min(1.0, 0.3 / sigma);
        std::mt19937 rng(5);
        std::normal_distribution<float> nd(0, (float)(sigma * k));
        std::vector<uint8_t> cu8(2 * ns);
        for (size_t i = 0; i < ns; i++) {
            double w = 2 * M_PI * (off + ferr) * i / fs;
            std::complex<double> x = bb[i] * 0.4 * k * std::polar(1.0, w);
            cu8[2 * i] = std::clamp((int)lrint(127.4 + 100 * (x.real() + nd(rng))), 0, 255);
            cu8[2 * i + 1] = std::clamp((int)lrint(127.4 + 100 * (x.imag() + nd(rng))), 0, 255);
        }
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setInputRate((int)fs);
        rx.setOffset(off);
        rx.setDemod(Demod::AM, 25000);
        rx.setSquelch(-200);
        rx.setVdl2Decoder(true);
        std::vector<Vdl2Decoder::Message> got;
        for (size_t i = 0; i < cu8.size(); i += 65536) {
            rx.onSamples(cu8.data() + i, std::min<size_t>(65536, cu8.size() - i));
            for (auto& m : rx.vdl2.poll()) got.push_back(m);
        }
        Got g;
        g.frames = (int)got.size();
        for (auto& m : got) {
            g.fieldsOk &= m.src == 0x3C6444 && m.srcType == 1 && m.dst == 0x10918A && m.dstType == 4;
            if (m.acars) {
                g.acars++;
                g.fieldsOk &= m.reg == "D-AIRA" && m.label == "H1" && m.flight == "LH1234" && m.text == "HELLO POCKET SPECTRA";
            } else if (m.kind == 'U') g.xid++;
        }
        if (!got.empty()) g.first = " · " + got[0].reg + " " + got[0].flight + " \"" + got[0].text + "\"";
        return g;
    };
    struct V { float noise; double ferr; int hdrErr; } vars[] = {{0.005f, 0, 0}, {0.05f, 250, 1}};
    for (double fs : {1920000.0, 240000.0})
        for (auto v : vars) {
            Got g = receive(fs, v.noise, v.ferr, v.hdrErr, 2);
            CHECK(g.acars == 2 && g.xid == 2 && g.fieldsOk, "%s Rauschen %.3f, Ablage %.0f Hz, Kopf-Bitfehler %d: %d Rahmen (ACARS %d, XID %d), Felder %s%s",
                  fs > 1e6 ? "1,92 MS/s," : "240 kS/s (Fokus),", v.noise, v.ferr, v.hdrErr, g.frames, g.acars, g.xid, g.fieldsOk ? "ok" : "falsch", g.first.c_str());
        }
    // noise sweep at both inputs: frames of 10 bursts (20 frames) each
    {
        printf("   Rauschreihe (Rahmen von 20): Rauschen  1,92 MS/s  240 kS/s\n");
        bool same = true, allClean = true;
        for (float noise : {0.1f, 0.2f, 0.25f, 0.3f, 0.35f, 0.4f}) {
            Got a = receive(1920000, noise, 250, 0, 10), b = receive(240000, noise, 250, 0, 10);
            printf("     %.3f  %2d  %2d\n", noise, a.frames, b.frames);
            same &= b.frames >= a.frames - 2 && a.fieldsOk && b.fieldsOk;
            if (noise <= 0.1f) allClean &= a.frames == 20 && b.frames == 20;
        }
        CHECK(allClean, "bis Rauschen 0,1 alle Rahmen an beiden Eingängen");
        CHECK(same, "240 kS/s empfängt wie 1,92 MS/s (höchstens 2 Rahmen weniger je Stufe)");
    }
    printf(fails ? "VDL2 TEST FAILED (%d)\n" : "vdl2: all checks passed\n", fails);
    return fails ? 1 : 0;
}
