// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "dsp.h"
#include <deque>
#include <mutex>

// ACARS receiver (ARINC 618): several VHF AM channels at once from 960 kS/s.
// Per channel: mix -> 48 kHz -> AM envelope -> mix with 1800 Hz -> 24 kHz complex ->
// FM discriminator (1200 / 2400 Hz tones) -> bit clock DPLL with integrate-and-dump ->
// bit decoding -> SYN SYN SOH sync -> bytes (LSB first, 7 bit + odd parity) -> ETX/ETB ->
// CRC-16 (CCITT reflected, init 0) over the raw bytes.
// The tone/bit convention is decoded both ways in parallel; the CRC decides.
class AcarsRx : public SampleSink {
public:
    static constexpr int kInputRate = 960000;
    static constexpr int kMaxChannels = 8;

    struct Message {
        int64_t freq;
        float levelDb;
        int parityErrors;
        std::vector<uint8_t> bytes;  // from mode character up to (excluding) ETX/ETB, 7 bit
        bool more;                   // ended with ETB (message continues in another block)
    };

    AcarsRx();
    // channel frequencies (Hz) around the stick centre frequency
    void setChannels(int64_t center, const std::vector<int64_t>& freqs);
    // the channel frequencies (Hz), for the width of the tuner filter
    std::vector<int64_t> channels();
    int64_t center() const { return center_; }
    void onSamples(const uint8_t* cu8, size_t nBytes) override;
    // feeds complex samples at the receiver rate (also used by the host test)
    void process(const cf* in, size_t n);
    // messages decoded since the last call (thread-safe)
    std::vector<Message> poll();
    // a new start: messages decoded after the last poll() of the run before are not shown again
    void clear() { std::lock_guard<std::mutex> l(mtx_); out_.clear(); }
    long badCrc() const { return badCrc_.load(); }
    std::vector<float> levels();  // carrier level per channel (dB)

private:
    struct Decoder {
        int hyp = 0;             // 0: bit = prev ^ tone, 1: bit = prev ^ tone ^ 1
        int prevBit = 0;
        bool invert = false;
        int state = 0;           // 0 search SYN, 1 SYN2, 2 SOH, 3 text, 4 crc1, 5 crc2
        uint8_t shift = 0;
        int nbits = 0;
        std::vector<uint8_t> raw;
        uint8_t crc[2] = {};
    };
    struct Channel {
        int64_t freq = 0;
        dsp::Nco nco;
        dsp::DecimatorC dec1, chan;
        dsp::DecimatorC audio;   // 1800 Hz mixed audio -> 24 kHz
        dsp::Nco tone;
        std::vector<cf> mix, a48, f48, aud, bb;
        float dc = 0, agc = 1e-3f, level = 1e-9f, noise = 1e-3f;
        cf last{1, 0};
        float prevF = 0, acc = 0, ph = 0;
        Decoder dec[2];
    };
    void runChannel(Channel& c, const cf* in, size_t n);
    void bit(Channel& c, Decoder& d, int tone);
    void byte(Channel& c, Decoder& d, uint8_t b);
    void reset(Decoder& d);

    std::mutex cfgMtx_;
    int64_t center_ = 131675000;
    std::vector<Channel> ch_;
    std::vector<cf> conv_;
    std::mutex mtx_;
    std::deque<Message> out_;
    std::atomic<long> badCrc_{0};
};
