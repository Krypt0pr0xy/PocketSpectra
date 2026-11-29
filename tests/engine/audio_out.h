#pragma once
// Host stub for the AAudio output
#include "common.h"
class AudioOut {
public:
    void start(int) {}
    void stop() {}
    void setVolume(float) {}
    void setBufferMs(int) {}
    void setRecorder(class WavRecorder*) {}
    void write(const float*, size_t) {}
};
