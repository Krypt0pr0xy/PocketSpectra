#pragma once
// Host stub: the engine test does not need the welle.io backend
#include "common.h"
#include "audio_out.h"
class DabRx : public SampleSink {
public:
    static constexpr int kInputRate = 2048000;
    explicit DabRx(AudioOut&) {}
    void shutdown() {}
    void onSamples(const uint8_t*, size_t) override {}
};
