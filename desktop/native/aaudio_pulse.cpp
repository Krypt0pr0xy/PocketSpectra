// SPDX-License-Identifier: GPL-2.0-or-later
// AAudio subset over PulseAudio, see shim/aaudio/AAudio.h.
#include "aaudio/AAudio.h"
#include <pulse/error.h>
#include <pulse/simple.h>
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

struct AAudioStreamBuilderStruct {
    int32_t rate = 48000, channels = 2;
    AAudioStream_dataCallback data = nullptr;
    AAudioStream_errorCallback error = nullptr;
    void* dataUser = nullptr;
    void* errorUser = nullptr;
};

struct AAudioStreamStruct {
    AAudioStreamBuilderStruct cfg;
    pa_simple* pa = nullptr;
    std::thread th;
    std::atomic<bool> run{false};
};

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder** b) { *b = new AAudioStreamBuilderStruct(); return AAUDIO_OK; }
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder* b, int32_t r) { b->rate = r; }
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder* b, int32_t c) { b->channels = c; }
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setContentType(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder* b, AAudioStream_dataCallback cb, void* u) { b->data = cb; b->dataUser = u; }
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder* b, AAudioStream_errorCallback cb, void* u) { b->error = cb; b->errorUser = u; }
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder* b) { delete b; return AAUDIO_OK; }

aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder* b, AAudioStream** out) {
    pa_sample_spec ss{PA_SAMPLE_FLOAT32NE, (uint32_t)b->rate, (uint8_t)b->channels};
    // ~40 ms in the server: short enough for tuning to sound direct, long enough not to underrun
    pa_buffer_attr ba{};
    ba.maxlength = (uint32_t)-1;
    ba.tlength = (uint32_t)(b->rate * b->channels * sizeof(float) * 40 / 1000);
    ba.prebuf = (uint32_t)-1;
    ba.minreq = (uint32_t)-1;
    ba.fragsize = (uint32_t)-1;
    int err = 0;
    pa_simple* pa = pa_simple_new(nullptr, "Pocket Spectra", PA_STREAM_PLAYBACK, nullptr, "Radio", &ss, nullptr, &ba, &err);
    if (!pa) {
        fprintf(stderr, "E audio: PulseAudio: %s\n", pa_strerror(err));
        return AAUDIO_ERROR_INTERNAL;
    }
    auto* s = new AAudioStreamStruct();
    s->cfg = *b;
    s->pa = pa;
    *out = s;
    return AAUDIO_OK;
}

int32_t AAudioStream_getSampleRate(AAudioStream* s) { return s->cfg.rate; }

aaudio_result_t AAudioStream_requestStart(AAudioStream* s) {
    if (s->run.exchange(true)) return AAUDIO_OK;
    s->th = std::thread([s] {
        const int frames = s->cfg.rate / 100;  // 10 ms blocks; pa_simple_write blocks at the server's pace
        std::vector<float> buf((size_t)frames * s->cfg.channels);
        while (s->run.load()) {
            s->cfg.data(s, s->cfg.dataUser, buf.data(), frames);
            int err = 0;
            if (pa_simple_write(s->pa, buf.data(), buf.size() * sizeof(float), &err) < 0) {
                if (s->cfg.error && s->run.load()) s->cfg.error(s, s->cfg.errorUser, AAUDIO_ERROR_INTERNAL);
                break;
            }
        }
    });
    return AAUDIO_OK;
}

aaudio_result_t AAudioStream_requestStop(AAudioStream* s) {
    s->run.store(false);
    if (s->th.joinable() && s->th.get_id() != std::this_thread::get_id()) s->th.join();
    return AAUDIO_OK;
}

aaudio_result_t AAudioStream_close(AAudioStream* s) {
    AAudioStream_requestStop(s);
    if (s->th.joinable()) s->th.detach();
    if (s->pa) pa_simple_free(s->pa);
    delete s;
    return AAUDIO_OK;
}

const char* AAudio_convertResultToText(aaudio_result_t r) { return r == AAUDIO_OK ? "OK" : "PulseAudio error"; }
