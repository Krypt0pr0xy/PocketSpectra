// SPDX-License-Identifier: GPL-2.0-or-later
// File recordings, see recorder.h.
#include "recorder.h"
#include <unistd.h>

bool FileRecorder::start(const std::string& path, size_t ringBytes) {
    stop();
    std::lock_guard<std::mutex> l(mtx_);
    f_ = fopen(path.c_str(), "wb");
    if (!f_) {
        LOGW("recording: cannot create %s", path.c_str());
        return false;
    }
    writeHeader(f_);
    ring_.resize(ringBytes);
    written_.store(0);
    dropped_.store(0);
    quit_.store(false);
    active_.store(true);
    th_ = std::thread([this] { loop(); });
    LOGI("recording to %s", path.c_str());
    return true;
}

void FileRecorder::stop() {
    std::lock_guard<std::mutex> l(mtx_);
    if (!f_) return;
    active_.store(false);  // producers stop first, the writer then drains the rest
    quit_.store(true);
    if (th_.joinable()) th_.join();
    finish(f_);
    fclose(f_);
    f_ = nullptr;
    if (dropped_.load()) LOGW("recording: %llu bytes dropped (storage too slow)", (unsigned long long)dropped_.load());
}

void FileRecorder::write(const void* data, size_t n) {
    if (!active_.load(std::memory_order_relaxed)) return;
    // a block goes in whole or not at all: the ring holds an odd number of bytes, so taking what
    // fits would cut an I/Q pair or a WAV frame and swap I and Q (or the channels) from there on
    if (ring_.free() < n) {
        dropped_.fetch_add(n, std::memory_order_relaxed);
        return;
    }
    ring_.write(static_cast<const uint8_t*>(data), n);
}

void FileRecorder::loop() {
    std::vector<uint8_t> buf(256 * 1024);
    uint64_t lastHeader = 0;
    for (;;) {
        size_t n = ring_.read(buf.data(), buf.size());
        if (n) {
            size_t w = fwrite(buf.data(), 1, n, f_);
            written_.fetch_add(w, std::memory_order_relaxed);
            // every 1 MB the header gets the sizes so far: a recording cut off by a killed app
            // still opens in strict players with all but the last moments
            if (w == n && written_.load() - lastHeader >= (1u << 20)) {
                lastHeader = written_.load();
                finish(f_);
            }
            if (w < n) {  // storage full or gone: the recording ends here, stop() closes the file
                LOGW("recording: write failed after %llu bytes, stopped", (unsigned long long)written_.load());
                active_.store(false);
                break;
            }
            continue;
        }
        if (quit_.load()) break;
        usleep(20000);
    }
    fflush(f_);
}

bool WavRecorder::start(const std::string& path) {
    rate_.store(0);
    return FileRecorder::start(path, 48000 * 4 * 2);  // 2 s of audio
}

void WavRecorder::writeFloat(const float* stereo, size_t frames, int rate) {
    if (!active() || rate <= 0) return;
    int r = rate_.load(std::memory_order_relaxed);
    if (r == 0) rate_.store(rate);
    else if (r != rate) return;
    tmp_.resize(frames * 2);
    for (size_t i = 0; i < frames * 2; i++) {
        float v = stereo[i] * 32767.f;
        tmp_[i] = (int16_t)(v > 32767.f ? 32767.f : (v < -32768.f ? -32768.f : v));
    }
    write(tmp_.data(), tmp_.size() * 2);
}

static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void header(uint8_t* h, uint32_t rate, uint32_t data) {
    memcpy(h, "RIFF", 4);
    put32(h + 4, 36 + data);
    memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16);
    put16(h + 20, 1);  // PCM
    put16(h + 22, 2);
    put32(h + 24, rate);
    put32(h + 28, rate * 4);
    put16(h + 32, 4);
    put16(h + 34, 16);
    memcpy(h + 36, "data", 4);
    put32(h + 40, data);
}

// placeholder, rewritten by finish() once rate and size are known
void WavRecorder::writeHeader(FILE* f) {
    uint8_t h[44];
    header(h, 48000, 0);
    fwrite(h, 1, sizeof h, f);
}

void WavRecorder::finish(FILE* f) {
    uint8_t h[44];
    int r = rate_.load();
    // at most 4 GB - 36 (whole frames): the RIFF size is the data size + 36 and has 32 bits too
    header(h, (uint32_t)(r > 0 ? r : 48000), (uint32_t)std::min<uint64_t>(bytes(), 0xFFFFFFD8u));
    // written in place without moving the stream position: ftell()/fseek() fail beyond 2 GB on the
    // 32-bit build (long offsets), and a failed seek would put the header into the audio
    fflush(f);
    if (pwrite(fileno(f), h, sizeof h, 0) != (ssize_t)sizeof h) LOGW("recording: WAV header not updated");
}
