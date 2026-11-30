// SPDX-License-Identifier: GPL-2.0-or-later
// Speech synthesis for M17: Codec 2 frames (3200 or 1600 bit/s) -> 8 kHz audio with codec2
// (third_party/codec2, LGPL-2.1). Level control, 8 -> 48 kHz and the playout buffer are in
// voice_out.h, as for DMR. The host test builds this file with the same codec2 sources.
#pragma once
#include <cstdint>

struct CODEC2;

class M17Voice {
public:
    M17Voice() = default;
    ~M17Voice();
    M17Voice(const M17Voice&) = delete;
    M17Voice& operator=(const M17Voice&) = delete;
    // One M17 voice frame (40 ms) -> 320 samples at 8 kHz, scaled like mbelib's output (peaks of
    // loud speech a few thousand). codec: 3200 = two Codec 2 frames in the 16 bytes, 1600 = one
    // in the first 8 (the rest is data), 0 = frame lost (silence). first: a new transmission,
    // the codec starts afresh.
    void frame(int codec, const uint8_t* payload, bool first, float pcm8k[320]);
    // Codec 2's own output for the frame, 16 bit (for the host test)
    void frame16(int codec, const uint8_t* payload, bool first, int16_t pcm[320]);

private:
    CODEC2* c_ = nullptr;
    int mode_ = 0;
};
