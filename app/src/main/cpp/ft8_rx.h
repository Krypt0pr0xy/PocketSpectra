// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "dsp.h"
#include "fst4.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

// FT8 / FT4 / FST4 / FST4W reception on the audio of the SSB receiver (USB, dial frequency = 0 Hz audio).
// feed() takes the 48 kHz audio tap, resamples it to 12 kHz and files it into the time slot
// the wall clock says (FT8: 15 s from :00/:15/:30/:45 UTC, FT4: 7.5 s). A finished slot waits
// for decode(), which runs ft8_lib on it; call decode() from a worker thread, it takes a while.
// FST4 and FST4W (fst4.h) have slots of 15 s to half an hour: of those only the searched part of
// the band is kept, as complex baseband.
class Ft8Rx {
public:
    static constexpr int kRate = 12000;
    struct Message {
        int snr;      // dB in 2500 Hz, like WSJT-X
        float dt;     // s, start against the nominal start (0.5 s into the slot)
        float freq;   // Hz, lowest tone above the dial frequency
        std::string text;
    };

    enum Mode { FT8 = 0, FT4 = 1, FST4 = 6, FST4W = 7 };
    // Starts with an empty slot and an empty callsign table. [periodS]: length of the slots of FST4 and FST4W.
    void start(int mode, int periodS = 0);
    int slotMs() const { return mode_ == FT8 ? 15000 : mode_ == FT4 ? 7500 : periodS_ * 1000; }
    // [n] samples at 48 kHz; [utcMs] is the wall clock at the end of the block. Samples are
    // counted from the first block on; the clock only corrects when it disagrees by more than
    // 0.2 s (lost samples, clock set). True when a slot became ready for decode().
    bool feed(const float* audio48k, size_t n, int64_t utcMs);
    // Decodes the slot that is ready: its start (UTC ms), or -1 when none waits.
    int64_t decode(std::vector<Message>& out);

private:
    std::mutex mtx_;        // slot buffers, between feed() and decode()
    std::mutex decodeMtx_;  // one decode at a time
    int mode_ = FT8, periodS_ = 60;
    bool slow() const { return mode_ == FST4 || mode_ == FST4W; }
    dsp::DecimatorR dec_;
    fst4::Front front_;                 // FST4, FST4W: behind dec_
    std::vector<std::complex<float>> narrow_;
    std::vector<std::string> heardW_;   // FST4W stations of this session
    int rate_ = kRate, width_ = 1;      // of buf_: samples per second, floats per sample
    std::vector<float> tmp_, buf_, ready_;
    int64_t slotStart_ = 0, readyStart_ = 0;
    long pos_ = -1;  // write position in buf_ (samples), -1 = take it from the clock
    bool hasReady_ = false;
};
