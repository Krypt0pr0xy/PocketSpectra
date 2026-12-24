// SPDX-License-Identifier: GPL-2.0-or-later
// Audio output for analog radio and DAB+, see audio_out.h.
#include "audio_out.h"
#include "recorder.h"
#include <chrono>
#include <thread>

// After a stream error open() is tried this often, with this pause in between: while the route
// changes (headphones, Bluetooth) or the sound server restarts, the first tries may be refused.
static const int kReopenTries = 5, kReopenPauseMs = 300;

AudioOut::~AudioOut() {
    stop();
    // a reopen thread still holds this object: stop() has ended its pause, wait until it is gone
    std::unique_lock<std::mutex> l(mtx_);
    reopenCv_.wait(l, [this] { return reopeners_.load() == 0; });
}

// Opens a stream at the given rate (no-op if already running at that rate).
bool AudioOut::start(int sampleRate) {
    std::lock_guard<std::mutex> l(mtx_);
    if (stream_ && rate_ == sampleRate) return true;
    close();
    rate_ = sampleRate;
    const int ms = bufferMs_.load();
    prebufFrames_ = sampleRate * ms / 1000;
    lowFrames_ = prebufFrames_ / 2;                  // below: repeat frames (USB: 75 ms)
    highFrames_ = sampleRate * (ms + 200) / 1000;    // above: drop frames (USB: 350 ms)
    ring_.resize((size_t)sampleRate * 2 /*ch*/ * (ms + 450) / 1000);  // USB: 600 ms
    prebuffering_ = true;
    const bool ok = open();
    reopenCv_.notify_all();
    return ok;
}

void AudioOut::stop() {
    std::lock_guard<std::mutex> l(mtx_);
    close();
    rate_ = 0;
    reopenCv_.notify_all();
}

// Shared, power-saving media stream; AAudio pulls samples via dataCb().
bool AudioOut::open() {
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return false;
    AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSampleRate(b, rate_);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_POWER_SAVING);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_MEDIA);
    AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MUSIC);
    AAudioStreamBuilder_setDataCallback(b, &AudioOut::dataCb, this);
    AAudioStreamBuilder_setErrorCallback(b, &AudioOut::errorCb, this);
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &stream_);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) {
        LOGE("AAudio open failed: %s", AAudio_convertResultToText(r));
        stream_ = nullptr;
        return false;
    }
    int actual = AAudioStream_getSampleRate(stream_);
    if (actual != rate_) LOGW("AAudio rate %d != requested %d (resampled by system)", actual, rate_.load());
    r = AAudioStream_requestStart(stream_);
    if (r != AAUDIO_OK) {  // opened but not running: the same as not opened
        LOGE("AAudio start failed: %s", AAudio_convertResultToText(r));
        AAudioStream_close(stream_);
        stream_ = nullptr;
        return false;
    }
    return true;
}

void AudioOut::close() {
    if (stream_) {
        AAudioStream_requestStop(stream_);
        AAudioStream_close(stream_);
        stream_ = nullptr;
    }
}

// Producer side (DSP thread). The fill level drifts slowly because stick and sound card run on
// different clocks; dropping or repeating a single frame now and then is inaudible.
void AudioOut::write(const float* stereo, size_t frames) {
    const int rate = rate_.load(std::memory_order_relaxed);
    if (!rate || frames == 0) return;
    if (WavRecorder* r = rec_.load(std::memory_order_relaxed)) r->writeFloat(stereo, frames, rate);
    const size_t fill = ring_.available() / 2;
    const size_t high = (size_t)highFrames_, low = (size_t)lowFrames_;
    if (fill > high && frames > 1) {
        frames--;  // drop one frame: stick clock is faster than audio clock
    }
    // Only whole frames: the ring holds an odd number of samples and write() takes what fits, so
    // a full ring would take half a frame and swap left and right until the next underrun.
    size_t room = (ring_.capacity() - ring_.available()) / 2;
    if (frames > room) frames = room;
    if (frames == 0) return;
    ring_.write(stereo, frames * 2);
    if (fill < low && !prebuffering_ && room > frames) {
        ring_.write(stereo + (frames - 1) * 2, 2);  // repeat one frame
    }
}

void AudioOut::writeS16(const int16_t* stereo, size_t frames) {
    tmp_.resize(frames * 2);
    for (size_t i = 0; i < frames * 2; i++) tmp_[i] = stereo[i] * (1.0f / 32768.0f);
    write(tmp_.data(), frames);
}

// Real-time callback of AAudio: no locks, no allocation. Waits for bufferMs_ of audio before
// starting (and again after an underrun), so short hiccups do not crackle.
aaudio_data_callback_result_t AudioOut::dataCb(AAudioStream*, void* user, void* audio, int32_t frames) {
    auto* self = static_cast<AudioOut*>(user);
    float* out = static_cast<float*>(audio);
    if (self->flushReq_.exchange(false)) {
        self->ring_.clear();
        self->prebuffering_ = true;
    }
    size_t need = (size_t)frames * 2;
    if (self->prebuffering_) {
        if (self->ring_.available() < (size_t)self->prebufFrames_ * 2) {
            std::memset(out, 0, need * sizeof(float));
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        }
        self->prebuffering_ = false;
    }
    size_t got = self->ring_.read(out, need);
    if (got < need) {
        std::memset(out + got, 0, (need - got) * sizeof(float));
        self->prebuffering_ = true;  // underrun: wait for buffer to refill
    }
    const float vol = self->volume_.load();
    for (size_t i = 0; i < got; i++) {
        float v = out[i] * vol;
        out[i] = v > 1.f ? 1.f : (v < -1.f ? -1.f : v);
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void AudioOut::errorCb(AAudioStream* failed, void* user, aaudio_result_t err) {
    // e.g. headphones plugged/unplugged: the stream must be reopened from another thread
    auto* self = static_cast<AudioOut*>(user);
    LOGW("AAudio error %s, reopening", AAudio_convertResultToText(err));
    self->reopeners_++;
    std::thread([self, failed]() { self->reopen(failed); }).detach();
}

// Runs on its own thread after an error of the stream "failed". An open() that is refused is
// repeated after a pause, as long as the output is still wanted (rate_) and nobody else has opened
// it; the lock is free during the pause, so start() and stop() do not wait for it.
void AudioOut::reopen(AAudioStream* failed) {
    std::unique_lock<std::mutex> l(mtx_);
    // not the current stream any more: start(), stop() or an earlier error has dealt with it
    if (rate_ && stream_ == failed) {
        close();
        for (int n = 1;; n++) {
            // what was buffered before the error is old by now: the new stream starts empty and
            // prebuffers, as after a start
            flushReq_.store(true);
            if (open()) break;
            if (n == kReopenTries) {
                LOGE("AAudio: no output after %d tries, silent until the next start", n);
                break;
            }
            reopenCv_.wait_for(l, std::chrono::milliseconds(kReopenPauseMs), [this] { return !rate_ || stream_; });
            if (!rate_ || stream_) break;
        }
    }
    reopeners_--;
    reopenCv_.notify_all();
}
