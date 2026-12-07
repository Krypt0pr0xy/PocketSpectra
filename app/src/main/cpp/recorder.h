// SPDX-License-Identifier: GPL-2.0-or-later
// Recordings to files: the demodulated audio as WAV and the raw stick samples (cu8, the format
// of rtl_sdr / rtl_433 / SDR++). The real-time threads only copy into a ring buffer; a writer
// thread puts it on storage, so a slow SD card never stalls reception (data is dropped instead).
#pragma once
#include "common.h"
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

class FileRecorder {
public:
    virtual ~FileRecorder() { stop(); }
    // Opens the file and starts the writer thread; false if the file cannot be created.
    bool start(const std::string& path, size_t ringBytes);
    void stop();
    bool active() const { return active_.load(); }
    // Producer side (one real-time thread). A block that does not fit as a whole is dropped as a whole.
    void write(const void* data, size_t n);
    uint64_t bytes() const { return written_.load(); }
    uint64_t dropped() const { return dropped_.load(); }

protected:
    virtual void writeHeader(FILE*) {}
    // Called every megabyte and at the end; must not move the stream position.
    virtual void finish(FILE*) {}

private:
    void loop();
    std::mutex mtx_;
    FILE* f_ = nullptr;
    SpscRing<uint8_t> ring_;
    std::thread th_;
    std::atomic<bool> active_{false}, quit_{false};
    std::atomic<uint64_t> written_{0}, dropped_{0};
};

// 16-bit stereo PCM WAV. The sample rate is taken from the first audio block (DAB+ may
// run at 32 or 48 kHz); the header is written completely by stop().
class WavRecorder : public FileRecorder {
public:
    bool start(const std::string& path);
    // Producer: blocks with another rate than the first one are left out.
    void writeFloat(const float* stereo, size_t frames, int rate);

protected:
    void writeHeader(FILE* f) override;
    void finish(FILE* f) override;

private:
    std::atomic<int> rate_{0};
    std::vector<int16_t> tmp_;
};
