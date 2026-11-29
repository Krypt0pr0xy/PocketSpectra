// SPDX-License-Identifier: GPL-2.0-or-later
// DMR/dPMR speech synthesis, see dmr_voice.h.
#include "dmr_voice.h"
#include <algorithm>
#include <cmath>
#include <cstring>
extern "C" {
#include "mbelib.h"
}

DmrVoice::DmrVoice() : cur_(new mbe_parameters), prev_(new mbe_parameters), enh_(new mbe_parameters) { reset(); }
DmrVoice::~DmrVoice() = default;

void DmrVoice::reset() {
    mbe_initMbeParms(cur_.get(), prev_.get(), enh_.get());
}

void DmrVoice::frame(const char fr[4][24], float pcm8k[160]) {
    int errs = 0, errs2 = 0;
    char errStr[64] = {0};
    char d[49];
    char f[4][24];
    memcpy(f, fr, sizeof f);
    mbe_processAmbe3600x2450Framef(pcm8k, &errs, &errs2, errStr, f, d, cur_.get(), prev_.get(), enh_.get(), 3);
}
