// SPDX-License-Identifier: GPL-2.0-or-later
// VDL Mode 2 decoder (aircraft datalink on 136.725-136.975 MHz, successor of ACARS on VHF).
// Constants and frame layout follow ICAO Annex 10 / ARINC 631 as implemented in dumpvdl2
// (read as reference; this is an independent implementation).
//   physical: D8PSK, 10500 symbols/s, phase step per symbol = Gray(tribit) * 45 deg,
//             burst = 16 known preamble symbols, then header and data
//   header:   25 bits (3 reserved, 17 bit length LSB first, 5 bit FEC that corrects one error)
//   all bits after the preamble are scrambled (LFSR x^15 + x + 1, start 0x6959)
//   data:     octets interleaved over Reed-Solomon (255,249) blocks, followed by parity octets
//             (the parity is not used here: every frame has its own CRC)
//   frames:   AVLC = HDLC (flags, bit stuffing, CRC-16/X.25) with 28-bit source/destination
//             addresses (24-bit ICAO address + type: 1 aircraft, 4/5 ground station);
//             I-frames starting FF FF 01 carry an ACARS message.
// Input: complex channel samples at 48 kHz (4.57 per symbol), timing from the preamble.
#pragma once
#include <complex>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class Vdl2Decoder {
public:
    using cf = std::complex<float>;
    struct Message {
        uint32_t src = 0, dst = 0;  // 24-bit addresses
        int srcType = 0, dstType = 0;
        char kind = '?';            // 'I', 'S', 'U'
        bool acars = false;
        std::string reg, label, flight, text;  // ACARS fields
        float levelDb = 0;
    };
    static constexpr int kRate = 48000;
    static constexpr double kSymRate = 10500;

    // clears sync and pending messages; feed(): complex channel samples at 48 kHz
    void reset();
    void feed(const cf* x, size_t n);
    // messages since the last call (thread-safe)
    std::vector<Message> poll();
    long bursts() const { return bursts_; }

    // shared with the host test transmitter
    static const int kPreamble[16];  // cumulative preamble phase in multiples of 45 degrees
    static const uint8_t kGray[8];
    static uint16_t fcs(const uint8_t* p, size_t n);  // CRC-16/X.25 register (good frame: 0xF0B8)
    static uint32_t headerFec(uint32_t r);            // syndrome of a 25-bit header word

private:
    float phaseAt(double pos) const;
    cf sampleAt(double pos) const;
    bool trySync();
    void decodeBurst();
    void parseFrame(const std::vector<uint8_t>& f, float level);

    std::vector<cf> hist_;  // ring of recent samples
    uint64_t head_ = 0;     // total samples written (64 bits: 32 would wrap after a day at 48 kHz)
    double next_ = -1;      // position of the next symbol (absolute sample index), <0 = searching
    float dphi_ = 0, prevPhi_ = 0, bestErr_ = 1e9;
    double bestPos_ = 0;
    int bestDelay_ = 0;
    std::vector<uint8_t> bits_;
    size_t wantBits_ = 25;
    bool haveHeader_ = false;
    uint32_t datalen_ = 0;
    float power_ = 0;
    int nsym_ = 0;
    std::mutex mtx_;
    std::vector<Message> out_;
    long bursts_ = 0;
};
