// SPDX-License-Identifier: GPL-2.0-or-later
// Shared basics of the native engine: logging (logcat + protocol file), the complex sample type,
// a lock-free ring buffer, the cu8 -> float conversion and the SampleSink interface every
// receiver implements.
#pragma once
#include <android/log.h>
#include <algorithm>
#include <atomic>
#include <complex>
#include <cstdint>
#include <cstring>
#include <vector>

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <sys/time.h>

#define LOG_TAG "PocketSpectra"

// Logs to logcat and, once a file is set, to the app's own protocol file. Android drops the
// logcat of earlier sessions quickly, the file survives restarts and goes into the error report.
namespace rslog {
inline std::mutex mtx;
inline FILE* file = nullptr;
inline long written = 0;

inline void setFile(const char* path) {
    std::lock_guard<std::mutex> l(mtx);
    if (file) fclose(file);
    file = path ? fopen(path, "a") : nullptr;
    written = 0;
}

inline void line(int prio, const char* tag, const char* msg) {
    std::lock_guard<std::mutex> l(mtx);
    if (!file || written > (4L << 20)) return;
    timeval tv;
    gettimeofday(&tv, nullptr);
    tm t;
    localtime_r(&tv.tv_sec, &t);
    char lv = prio == ANDROID_LOG_ERROR ? 'E' : prio == ANDROID_LOG_WARN ? 'W' : 'I';
    written += fprintf(file, "%02d-%02d %02d:%02d:%02d.%03d N %c %s: %s\n", t.tm_mon + 1, t.tm_mday, t.tm_hour,
                       t.tm_min, t.tm_sec, (int)(tv.tv_usec / 1000), lv, tag, msg);
    fflush(file);
}

inline void write(int prio, const char* fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    __android_log_write(prio, LOG_TAG, msg);
    line(prio, LOG_TAG, msg);
}
}  // namespace rslog

#define LOGI(...) rslog::write(ANDROID_LOG_INFO, __VA_ARGS__)
#define LOGW(...) rslog::write(ANDROID_LOG_WARN, __VA_ARGS__)
#define LOGE(...) rslog::write(ANDROID_LOG_ERROR, __VA_ARGS__)

// Complex baseband sample (I + jQ), used throughout the DSP code.
using cf = std::complex<float>;

// Lock-free single-producer / single-consumer ring buffer.
template <typename T>
class SpscRing {
public:
    explicit SpscRing(size_t capacity = 0) { resize(capacity); }

    // Room for at least capacity - 1 elements (one slot stays empty): a power of two is taken as
    // it is instead of doubled (1 << 21 floats are 8 MB, not 16 MB).
    void resize(size_t capacity) {
        size_t c = 1;
        while (c < capacity) c <<= 1;
        if (c < 2) c = 2;
        buf_.assign(c, T{});
        mask_ = c - 1;
        head_.store(0);
        tail_.store(0);
    }

    // Elements ready to read. Head and tail wrap at the power-of-two size, one slot stays empty
    // so that "full" and "empty" can be told apart.
    size_t available() const { return (head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire)) & mask_; }
    size_t capacity() const { return mask_; }
    // Producer side: room for this many elements right now.
    size_t free() const { return mask_ - ((head_.load(std::memory_order_relaxed) - tail_.load(std::memory_order_acquire)) & mask_); }

    // Producer side: writes as much as fits and returns the count; never blocks.
    size_t write(const T* data, size_t n) {
        size_t h = head_.load(std::memory_order_relaxed);
        size_t free = mask_ - ((h - tail_.load(std::memory_order_acquire)) & mask_);
        if (n > free) n = free;
        for (size_t i = 0; i < n; i++) buf_[(h + i) & mask_] = data[i];
        head_.store((h + n) & mask_, std::memory_order_release);
        return n;
    }

    // Consumer side: reads up to n elements and returns the count; never blocks.
    size_t read(T* data, size_t n) {
        size_t t = tail_.load(std::memory_order_relaxed);
        size_t avail = (head_.load(std::memory_order_acquire) - t) & mask_;
        if (n > avail) n = avail;
        for (size_t i = 0; i < n; i++) data[i] = buf_[(t + i) & mask_];
        tail_.store((t + n) & mask_, std::memory_order_release);
        return n;
    }

    // Only safe to call from the consumer side.
    void clear() { tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release); }

private:
    std::vector<T> buf_;
    size_t mask_ = 0;
    std::atomic<size_t> head_{0}, tail_{0};
};

// Lookup table for converting RTL-SDR unsigned 8 bit samples to float.
struct U8Lut {
    float v[256];
    U8Lut() { for (int i = 0; i < 256; i++) v[i] = (i - 127.4f) / 128.0f; }
};
extern const U8Lut kU8;

// Converts interleaved I/Q bytes (nSamples pairs) to complex floats in [-1, 1).
inline void cu8ToComplex(const uint8_t* in, cf* out, size_t nSamples) {
    for (size_t i = 0; i < nSamples; i++) out[i] = cf(kU8.v[in[2 * i]], kU8.v[in[2 * i + 1]]);
}

// Interface for everything consuming raw samples from the stick.
// Engine::processLoop() hands every received buffer to exactly one sink, the one of the active mode.
class SampleSink {
public:
    virtual ~SampleSink() = default;
    virtual void onSamples(const uint8_t* cu8, size_t nBytes) = 0;
};
