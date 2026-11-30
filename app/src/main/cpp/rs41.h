// SPDX-License-Identifier: GPL-2.0-or-later
// Decoder for Vaisala RS41 radiosondes (weather balloons, 400-406 MHz): GFSK 4800 Bd, one frame
// per second. Works on the FM discriminator output of the NFM receiver at 48 kHz (10 samples
// per bit):
//   - bit clock from the zero crossings, DC (frequency offset) removed by a slow average,
//   - frame start = the 8 header bytes (as sent: 10 B6 CA 11 22 96 12 F8, bits LSB first),
//     also accepted inverted, with up to 4 bit errors,
//   - the whole frame is XOR-scrambled with a 64-byte sequence; after descrambling it holds
//     48 bytes Reed-Solomon parity, a frame type (0x0F = 320 bytes, 0xF0 = 518 bytes with extra
//     sensor data) and blocks [id, length, data, CRC-16 CCITT little endian],
//   - Reed-Solomon RS(255,231) over GF(2^8) (polynomial 0x11D, generator roots a^0..a^23): two
//     codewords, each corrects 12 bytes. Parity of the first at bytes 8-31, of the second at
//     32-55; the message bytes from 56 on (frame type included) go alternately to the first
//     and the second codeword, the rest up to 231 counts as zero. Codeword byte i (parity
//     first) is the coefficient of x^i. Layout checked against the decoder of rs1729/RS
//     (rs41mod.c) and a frame published there,
//   - used blocks: 0x79 status (frame number, serial, battery) and 0x7B GPS position (ECEF
//     position and velocity -> latitude, longitude, height, climb, ground speed, course).
// A frame whose type byte is wrong is still found: one that cannot be corrected as a short frame
// is read on and tried as a long one, and the other way round.
// The frame is corrected first, then every block is checked: blocks with a bad CRC are skipped
// (also after a wrong correction), a frame needs a good status block to be reported.
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class Rs41Decoder {
public:
    struct Frame {
        std::string serial;
        int frame = -1;
        double lat = 0, lon = 0, alt = 0;  // valid if hasPos
        double vE = 0, vN = 0, vU = 0;     // m/s
        int sats = 0;
        float batteryV = 0;
        bool hasPos = false;
    };
    static constexpr int kRate = 48000;

    // clears sync and pending frames
    void reset();
    // discriminator samples at 48 kHz (any scale, sign = frequency direction)
    void feed(const float* x, size_t n);
    // frames with valid CRC since the last call (thread-safe)
    std::vector<Frame> poll();
    long frames() const { return frames_.load(); }
    // frame headers found so far, before any check of the content (frequency search: a sonde is here)
    long syncs() const { return syncs_.load(); }
    // Reed-Solomon: frames with all errors corrected, the bytes corrected in them, frames with
    // more errors than a codeword can correct (their good blocks are still used)
    long framesCorrected() const { return corrected_.load(); }
    long bytesCorrected() const { return correctedBytes_.load(); }
    long framesUncorrectable() const { return uncorrectable_.load(); }
    // for the host test: off = blocks are only CRC-checked, as before the correction existed
    void setCorrection(bool on) { correct_ = on; }

    // exposed for the host test transmitter
    static const uint8_t kMask[64];
    static const uint8_t kHeader[8];
    static uint16_t crc16(const uint8_t* p, size_t n);
    // Corrects one codeword of 255 bytes in place (byte i = coefficient of x^i, parity in 0-23);
    // only the first `used` bytes were sent, the rest must be zero. Returns the number of
    // corrected bytes, -1 if there are more than 12 errors.
    static int rsCorrect(uint8_t* cw, int used = 255);

private:
    void bit(int b);
    // false: not correctable at 320 bytes, read on to 518 (only if `more`)
    bool decodeFrame(bool more);

    float dc_ = 0, prev_ = 0, t_ = 0;
    uint64_t sr_ = 0;
    uint64_t hdrBits_ = 0;
    bool inFrame_ = false, inverted_ = false;
    std::vector<uint8_t> buf_;
    int bitPos_ = 0;
    size_t want_ = 320;
    std::mutex mtx_;
    std::vector<Frame> out_;
    std::atomic<long> frames_{0}, syncs_{0}, corrected_{0}, correctedBytes_{0}, uncorrectable_{0};
    bool correct_ = true;
};
