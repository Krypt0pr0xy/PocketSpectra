// SPDX-License-Identifier: GPL-2.0-or-later
// Audio output for analog radio and DAB+.
#pragma once
#include "common.h"
#include <aaudio/AAudio.h>
#include <condition_variable>
#include <mutex>

class WavRecorder;

// Stereo float audio output via AAudio, fed through a ring buffer.
// Compensates small clock differences between stick and sound card by
// dropping / repeating single frames depending on the buffer fill level.
class AudioOut {
public:
    ~AudioOut();
    // opens the output at sampleRate (no-op if already running at that rate); stop() closes it
    bool start(int sampleRate);
    void stop();
    int sampleRate() const { return rate_; }
    // Gain factor 0..1. The app keeps it at 1 (loudness via the phone buttons); the scanner
    // lowers it briefly while it retunes.
    void setVolume(float v) { volume_.store(v); }
    // interleaved stereo frames
    void write(const float* stereo, size_t frames);
    void writeS16(const int16_t* stereo, size_t frames);
    void flush() { flushReq_.store(true); }
    // Audio waited for before playing starts (and after an underrun). 150 ms is enough over USB;
    // over WLAN the samples come in bursts, so more is needed. Takes effect on the next start().
    void setBufferMs(int ms) { bufferMs_.store(ms); }
    // Everything written here also goes into this WAV recording (nullptr = none).
    void setRecorder(WavRecorder* r) { rec_.store(r); }
private:
    static aaudio_data_callback_result_t dataCb(AAudioStream*, void* user, void* audio, int32_t frames);
    static void errorCb(AAudioStream*, void* user, aaudio_result_t err);
    bool open();
    void close();
    void reopen(AAudioStream* failed);

    std::mutex mtx_;
    AAudioStream* stream_ = nullptr;
    std::atomic<int> rate_{0};  // set by start()/stop(), read by the DSP thread (write) and the error callback
    SpscRing<float> ring_;
    std::atomic<float> volume_{1.0f};
    std::atomic<bool> flushReq_{false};
    std::atomic<bool> prebuffering_{true};  // the audio callback's state, read by write()
    std::atomic<int> bufferMs_{150};
    std::atomic<WavRecorder*> rec_{nullptr};
    int prebufFrames_ = 0, lowFrames_ = 0, highFrames_ = 0;  // derived from bufferMs_ in start()
    std::vector<float> tmp_;
    // Reopening after a stream error: threads still at it, and what ends their pause early
    // (stop(), a start() that opened the stream, the last thread leaving)
    std::atomic<int> reopeners_{0};
    std::condition_variable reopenCv_;
};
