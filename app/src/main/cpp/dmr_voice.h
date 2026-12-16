// SPDX-License-Identifier: GPL-2.0-or-later
// Speech synthesis for DMR/dPMR/NXDN: AMBE+2 (3600x2450) frames -> 8 kHz audio with mbelib.
// Level control, 8 -> 48 kHz and the playout buffer are in voice_out.h (tested on the host).
// Only built into the app (PS_WITH_MBE); the host tests check the frames, not the codec.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

struct mbe_parameters;

class DmrVoice {
public:
    DmrVoice();
    ~DmrVoice();
    void reset();
    // one 72-bit frame in mbelib's 4x24 layout -> 160 samples at 8 kHz (mbelib's float scale)
    void frame(const char fr[4][24], float pcm8k[160]);

private:
    std::unique_ptr<mbe_parameters> cur_, prev_, enh_;
};
