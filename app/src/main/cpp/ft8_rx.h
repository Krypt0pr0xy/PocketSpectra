// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "dsp.h"
#include "msk144.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

// FT8 / FT4 / MSK144 reception on the audio of the SSB receiver (USB, dial frequency = 0 Hz audio).
// feed() takes the 48 kHz audio tap, resamples it to 12 kHz and files it into the time slot
// the wall clock says (FT8: 15 s from :00/:15/:30/:45 UTC, FT4: 7.5 s). A finished slot waits
// for decode(), which runs ft8_lib on it; call decode() from a worker thread, it takes a while.
// MSK144 (msk144.h) does not wait for the end of a slot: every 0.3 s a block of 0.6 s is ready for decode().
class Ft8Rx {
public:
    static constexpr int kRate = 12000;
    struct Message {
        int snr;      // dB in 2500 Hz, like WSJT-X
        float dt;     // s, start against the nominal start (0.5 s into the slot); MSK144: the ping, from the start decode() gives
        float freq;   // Hz, lowest tone above the dial frequency (MSK144: the middle)
        std::string text;
    };

    // Starts with an empty slot and an empty callsign table.
    enum Mode { FT8 = 0, FT4 = 1, MSK144 = 5 };  // as in Ft8Mode (Kotlin)
    void start(int mode);
    int slotMs() const { return mode_ == FT4 ? 7500 : 15000; }
    // [n] samples at 48 kHz; [utcMs] is the wall clock at the end of the block. Samples are
    // counted from the first block on; the clock only corrects when it disagrees by more than
    // 0.2 s (lost samples, clock set). True when a slot became ready for decode().
    bool feed(const float* audio48k, size_t n, int64_t utcMs);
    // Decodes the slot that is ready: its start (UTC ms), or -1 when none waits. MSK144: all blocks that wait, and the
    // start of the first one.
    int64_t decode(std::vector<Message>& out);
    // Text of a message of 77 bits; false when it makes no sense. Remembers and looks up callsigns.
    static bool unpack(const uint8_t* payload, std::string& text);

private:
    std::mutex mtx_;        // slot buffers, between feed() and decode()
    std::mutex decodeMtx_;  // one decode at a time
    // MSK144: the audio of the block that fills, and the blocks that wait
    struct Block {
        int64_t start;  // UTC ms
        std::vector<float> audio;
    };
    bool feedMsk(const float* x, long n, int64_t firstMs);
    int64_t decodeMsk(std::vector<Message>& out);
    msk144::Receiver msk_{unpack};
    std::vector<float> fill_;
    int64_t fillStart_ = 0;  // time of its first sample, in samples since 1970
    std::vector<Block> blocks_;

    int mode_ = FT8;
    dsp::DecimatorR dec_;
    std::vector<float> tmp_, buf_, ready_;
    int64_t slotStart_ = 0, readyStart_ = 0;
    long pos_ = -1;  // write position in buf_, -1 = take it from the clock
    bool hasReady_ = false;
};
