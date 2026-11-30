// SPDX-License-Identifier: GPL-2.0-or-later
// M17 speech synthesis, see m17_voice.h.
#include "m17_voice.h"
#include <cstring>
#include "codec2.h"

namespace {
// Codec 2 gives 16-bit samples (loud speech peaks around 10000 to 25000); mbelib's float output,
// which VoiceOut's gain limit is made for, is about 8 times lower
constexpr float kScale = 1.f / 8;
}  // namespace

M17Voice::~M17Voice() {
    if (c_) codec2_destroy(c_);
}

void M17Voice::frame16(int codec, const uint8_t* payload, bool first, int16_t pcm[320]) {
    if (codec != 3200 && codec != 1600) {
        memset(pcm, 0, 320 * sizeof(int16_t));
        return;
    }
    if (first || codec != mode_ || !c_) {
        if (c_) codec2_destroy(c_);
        c_ = codec2_create(codec == 3200 ? CODEC2_MODE_3200 : CODEC2_MODE_1600);
        mode_ = codec;
    }
    if (!c_) {
        memset(pcm, 0, 320 * sizeof(int16_t));
        return;
    }
    if (codec == 3200) {
        codec2_decode(c_, pcm, payload);          // 160 samples each
        codec2_decode(c_, pcm + 160, payload + 8);
    } else {
        codec2_decode(c_, pcm, payload);          // 320 samples
    }
}

void M17Voice::frame(int codec, const uint8_t* payload, bool first, float pcm8k[320]) {
    int16_t s[320];
    frame16(codec, payload, first, s);
    for (int i = 0; i < 320; i++) pcm8k[i] = s[i] * kScale;
}
