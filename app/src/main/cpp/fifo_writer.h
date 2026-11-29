// SPDX-License-Identifier: GPL-2.0-or-later
// Bridge from the engine to external decoder processes through named pipes (mkfifo).
#pragma once
#include "common.h"
#include <mutex>
#include <string>

// Non-blocking writer into a named pipe read by a decoder process (rtl_433, dump1090, multimon-ng).
// The pipe is opened lazily once the reader exists; data is dropped if the reader is too slow.
class FifoWriter {
public:
    ~FifoWriter() { close(); }
    void setPath(const std::string& path);
    void close();  // reader sees EOF and the decoder process exits
    void write(const void* data, size_t nBytes);
    // true while a FIFO path is set (decoder running)
    bool active();
    uint64_t dropped() const { return dropped_.load(); }
private:
    std::mutex mtx_;
    std::string path_;
    int fd_ = -1;
    std::atomic<uint64_t> dropped_{0};
};

// Forwards raw cu8 samples from the stick into a FIFO.
class RawFifoSink : public SampleSink {
public:
    FifoWriter fifo;
    void onSamples(const uint8_t* cu8, size_t nBytes) override { fifo.write(cu8, nBytes); }
};
