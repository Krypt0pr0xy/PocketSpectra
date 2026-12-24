// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "dsp.h"
#include <deque>
#include <mutex>

// AIS receiver: 288 kS/s around 161.95 MHz, both channels (A 161.975 = +25 kHz,
// B 162.025 = +75 kHz) at once. Per channel: mix -> 48 kHz -> FM discriminator -> AFC/DC
// removal -> five bit slicers (one per sample phase at 5 samples/bit) -> NRZI -> HDLC
// (flags, bit unstuffing) -> CRC-16 (X.25). Good frames go into a queue for the app.
class AisRx : public SampleSink {
public:
    static constexpr int kInputRate = 288000;
    static constexpr int64_t kCenterHz = 161950000;

    struct Frame {
        char channel;
        float levelDb;
        std::vector<uint8_t> bytes;  // AIS payload without CRC; bits MSB first
    };

    AisRx();
    void onSamples(const uint8_t* cu8, size_t nBytes) override;
    // feeds complex samples at 288 kHz (also used by the host test)
    void process(const cf* in, size_t n);
    // frames decoded since the last call (thread-safe)
    std::vector<Frame> poll();
    // clears all channel state and the frames not yet polled; not during process() (the engine
    // calls it with the stream stopped)
    void reset();
    long badCrc() const { return badCrc_.load(); }
    long good() const { return good_.load(); }

private:
    struct Slicer {
        int prevLevel = 0;
        uint8_t shift = 0;
        bool inFrame = false;
        int ones = 0;
        std::vector<uint8_t> bits;
        int64_t startSample = 0, startStrong = 0;  // channel counters when the frame began
    };
    struct Channel {
        char name;
        double offset;
        dsp::Nco nco;
        dsp::DecimatorC dec;
        std::vector<cf> mix, base;
        cf last{1, 0};
        float pwr = 1e-9f, noise = 1e-3f;
        float dc = 0;
        float h1 = 0, h2 = 0;  // smoothing
        Slicer slicers[5];
        int phase = 0;
        int64_t sampleNo = 0;  // 64 bits: a 32-bit long overflows after 12 h
        int64_t strongSamples = 0;  // samples clearly above the noise floor (see runChannel)
    };
    void runChannel(Channel& c, const cf* in, size_t n);
    void slicerBit(Channel& c, Slicer& s, int level);
    void frameDone(Channel& c, const std::vector<uint8_t>& bits);

    Channel ch_[2];
    float afc_ = 0;  // learned frequency offset in rad/sample at 48 kHz (both channels)
    std::vector<cf> conv_;
    std::mutex mtx_;
    std::deque<Frame> out_;
    struct Recent { char ch; int64_t sample; uint32_t hash; };
    std::deque<Recent> recent_;
    std::atomic<long> badCrc_{0}, good_{0};
};
