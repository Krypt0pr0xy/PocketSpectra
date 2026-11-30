// SPDX-License-Identifier: GPL-2.0-or-later
// Receiver for 9600 Bd packet radio (G3RUH FSK, AX.25): works on the FM discriminator output of
// the NFM receiver at 48 kHz (5 samples per bit, 25 kHz channel filter):
//   - low-pass at 0.6 x bit rate against the discriminator noise, which rises with frequency,
//   - decision level half way between the tracked positive and negative peaks, so a frequency
//     offset of the sender needs no settling time (the scrambled signal has no usable mean),
//   - bit clock from the level crossings, the bit is read in its middle (interpolated),
//   - descrambler 1 + x^12 + x^17, then NRZI (no change = 1): either polarity decodes,
//   - HDLC: flags 0x7E (also shared between frames), bit de-stuffing, abort on seven ones,
//   - a frame is kept when its CRC-16/X.25 fits and it starts with an AX.25 address field (7-bit
//     printable characters shifted left, the low bit set only in the last address): on noise
//     alone the CRC by itself would pass a frame every few hours. Satellites put more than
//     A-Z and 0-9 into their callsigns ("GS-H20"), so the characters are not checked further.
// Frames are handed out as received, without the two CRC bytes.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

class PacketDecoder {
public:
    static constexpr int kRate = 48000;
    static constexpr int kBaud = 9600;
    static constexpr size_t kMaxFrame = 1024;  // bytes with CRC; AX.25 needs 330 at most

    // clears sync and pending frames
    void reset();
    // discriminator samples at 48 kHz (any scale and sign)
    void feed(const float* x, size_t n);
    // frames with valid CRC since the last call (thread-safe)
    std::vector<std::vector<uint8_t>> poll();
    long frames() const { return frames_.load(); }

    // CRC-16/X.25 (reflected 0x1021, start and final XOR 0xFFFF; "123456789" gives 0x906E)
    static uint16_t crc16(const uint8_t* p, size_t n);
    // true when [p, p+n) starts with a complete AX.25 address field followed by a control byte
    static bool ax25Addresses(const uint8_t* p, size_t n);

private:
    void bit(int raw);
    void endFrame();

    static constexpr int kTaps = 21;
    float taps_[kTaps] = {0};
    float hist_[kTaps] = {0};
    int histPos_ = 0;
    float hi_ = 0, lo_ = 0, prev_ = 0, t_ = 0;
    uint32_t scr_ = 0;   // received bits for the descrambler
    int prevD_ = 0;      // last descrambled bit (NRZI)
    uint32_t hdlc_ = 0;  // last decoded bits, newest at bit 0
    bool inFrame_ = false;
    std::vector<uint8_t> buf_;
    int cur_ = 0, nbits_ = 0;
    std::mutex mtx_;
    std::vector<std::vector<uint8_t>> out_;
    std::atomic<long> frames_{0};
};
