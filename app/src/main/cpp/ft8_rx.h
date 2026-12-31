// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "dsp.h"
#include "q65.h"
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// FT8 / FT4 / Q65 reception on the audio of the SSB receiver (USB, dial frequency = 0 Hz audio).
// feed() takes the 48 kHz audio tap, resamples it to 12 kHz and files it into the time slot
// the wall clock says (FT8: 15 s from :00/:15/:30/:45 UTC, FT4: 7.5 s). A finished slot waits
// for decode(), which runs ft8_lib (Q65: q65.h) on it; call decode() from a worker thread, it takes a while.
// Q65 has slots of 15, 30, 60 or 120 s; what does not decode in one is averaged with the next ones.
class Ft8Rx {
public:
    static constexpr int kRate = 12000;
    struct Message {
        int snr;      // dB in 2500 Hz, like WSJT-X
        float dt;     // s, start against the nominal start (0.5 s into the slot)
        float freq;   // Hz, lowest tone above the dial frequency
        std::string text;  // Q65: number of slots averaged|text
    };

    // Starts with an empty slot and an empty callsign table.
    enum Mode { FT8 = 0, FT4 = 1, Q65 = 4 };  // as in Ft8Mode (Kotlin)
    // [mode] of Q65: Q65 + 16 * submode (0 = A .. 4 = E) + 256 * length of the slot in s.
    void start(int mode);
    int slotMs() const { return mode_ == Q65 ? q65_->mode().period * 1000 : mode_ == FT4 ? 7500 : 15000; }
    // [n] samples at 48 kHz; [utcMs] is the wall clock at the end of the block. Samples are
    // counted from the first block on; the clock only corrects when it disagrees by more than
    // 0.2 s (lost samples, clock set). True when a slot became ready for decode().
    bool feed(const float* audio48k, size_t n, int64_t utcMs);
    // Decodes the slot that is ready: its start (UTC ms), or -1 when none waits.
    int64_t decode(std::vector<Message>& out);

private:
    std::mutex mtx_;        // slot buffers, between feed() and decode()
    std::mutex decodeMtx_;  // one decode at a time
    int mode_ = FT8;
    std::shared_ptr<q65::Decoder> q65_;
    dsp::DecimatorR dec_;
    std::vector<float> tmp_, buf_, ready_;
    int64_t slotStart_ = 0, readyStart_ = 0;
    long pos_ = -1;  // write position in buf_, -1 = take it from the clock
    bool hasReady_ = false;
};
