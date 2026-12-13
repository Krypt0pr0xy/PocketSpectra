// SPDX-License-Identifier: GPL-2.0-or-later
// Waterfall/scanner spectrum: 1024-point FFT with window, power averaged over several frames.
#pragma once
#include <atomic>
#include "common.h"
#include <mutex>

struct kiss_fft_state;
class SpurDetector;

// Computes a smoothed power spectrum (dBFS) from raw stick samples for the waterfall.
class Spectrum {
public:
    static constexpr int N = 1024;
    Spectrum();
    ~Spectrum();
    // sample rate of the stick (sets the FFT hop); feed(): raw cu8 from the stick
    void setSampleRate(uint32_t fs);
    void feed(const uint8_t* cu8, size_t nBytes);
    // Copies latest spectrum (N bins, DC in the middle). Returns true if new data since last call.
    bool get(float* out);
    // Centre frequency of the spectrum the last get() returned (0 = unknown).
    int64_t lastCenter() const { return gotTag_; }
    // Copies the latest spectrum without consuming it; returns the frame number. For the scanner, the
    // carrier searches and the SNR shown for ISM, AIS, ACARS and LRPT (Radio.spectrumSnr): every
    // listed interference line is taken out (get() keeps those that are only listed, the waterfall
    // shows them), so a stick line sets neither a stop nor the SNR. Not taken out: a marked line on
    // the carrier of the station the analog receiver is tuned to (SpurDetector::setFiltered keep).
    uint32_t peek(float* out);
    // Drops partly accumulated data and skips the next samples (after a retune: PLL settling
    // and samples still in flight from the old frequency). centerHz tags the following spectra.
    void flush(int skipSamples, int64_t centerHz = 0);
    // flush() calls so far (tests: a change of frequency or tuner filter skips the settling)
    uint32_t flushes() const { return flushes_.load(); }
    // Spur filter: every frame goes to the detector; lines being removed are hidden in the display,
    // every listed line in the scanner's spectrum (peek()).
    void setSpurDetector(SpurDetector* d) { spurs_ = d; }
    // Centre frequency of the samples being processed now (processing thread).
    int64_t currentCenter() const { return curTag_; }
private:
    SpurDetector* spurs_ = nullptr;
    uint32_t fs_ = 1920000;
    void compute();
    kiss_fft_state* cfg_ = nullptr;
    std::vector<float> window_;
    std::vector<cf> frame_, fftOut_;
    std::vector<float> acc_, front_, back_;  // back_: the frame being made (processing thread only)
    std::vector<float> scanFront_, scanBack_;  // the same for peek(): every listed line hidden
    int fill_ = 0, skip_ = 0, hopSkip_ = 0, accCount_ = 0;
    bool fresh_ = false;
    uint32_t frameId_ = 0;
    std::atomic<int> flushReq_{-1};
    std::atomic<uint32_t> flushes_{0};
    std::atomic<int64_t> pendingTag_{0};
    int64_t curTag_ = 0, frontTag_ = 0;
    std::atomic<int64_t> gotTag_{0};  // read by lastCenter() from the JNI thread
    std::mutex mtx_;
};
