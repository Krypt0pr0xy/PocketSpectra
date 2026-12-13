// SPDX-License-Identifier: GPL-2.0-or-later
// Factory calibration ("Werksabgleich"): the stick's own interference lines, measured with the
// antenna input terminated (50 ohm), across its whole tuning range.
//
// With nothing on the input every narrow line above the noise is made by the stick, its USB lead or
// the phone. The engine steps the stick centre across the range in steps of half the usable band
// (Mode::Cal, 1.92 MS/s), so every frequency is looked at from two stick centres, once on each side
// of the centre. Per centre it averages kAvg FFTs of kN points (469 Hz bins) on the raw samples,
// after the settling. A window's peaks: narrow (-6 dB width <= kMaxWidthHz) and kPromDb above the
// noise floor (25th percentile of 64-bin segments), outside the DC spike and the band edges.
//
// The lines found:
//   - fixed (kind 0): at the same absolute frequency from at least two centres, in most of the
//     windows that saw the place (crystal harmonics, the USB clock, the phone): these are notched
//     like lines marked by hand (SpurDetector::setFactory) and steer where the engine puts the stick
//     centre (Engine::analogTune: such lines are kept outside the tuner's IF filter if they can be).
//   - tuning (kind 1): at the same place relative to the stick centre in at least half the windows
//     (made inside the receiver, they move with the tuning): the engine keeps the wanted channel off
//     them when it places the stick centre; never notched by this list (the automatic detector
//     follows them).
// A peak seen from one centre only is a mixing product of that tuning: counted (unstable), not kept.
// Wide signals (a station leaking in, or an antenna still connected) are counted per window: many
// of them make the result suspect (antennaSuspect), the app then says so.
#pragma once
#include "common.h"
#include <atomic>
#include <mutex>
#include <vector>

struct kiss_fft_state;

class FactoryCal : public SampleSink {
public:
    static constexpr int kN = 4096;           // FFT points: 469 Hz bins at 1.92 MS/s
    static constexpr int kAvg = 16;           // FFTs per window (34 ms of samples)
    static constexpr float kPromDb = 10.f;    // a line's height above the noise floor
    static constexpr float kMaxWidthHz = 6000.f;
    static constexpr float kUsable = 0.40f;   // share of the sample rate either side of the centre
    static constexpr int kDcBins = 8;         // left out around the centre (the DC spike)

    FactoryCal();
    ~FactoryCal() override;

    // Starts a new calibration at sample rate fs (forgets the windows before). Any thread.
    void start(uint32_t fs);
    // The stick is now at centerHz; the next skipSamples samples are still settling. Any thread.
    void retuned(int64_t centerHz, int skipSamples);
    // The window of the centre given last is complete.
    bool windowDone() const { return doneGen_.load() == reqGen_.load(); }
    int windows() const;
    // the step between two centres for full double coverage (Hz)
    static double step(uint32_t fs) { return kUsable * fs; }

    // processing thread (Mode::Cal sink)
    void onSamples(const uint8_t* cu8, size_t nBytes) override;

    struct Line {
        double hz = 0;      // absolute (kind 0), relative to the stick centre (kind 1)
        float widthHz = 0;
        float levelDb = 0;  // dBFS on the spectrum's scale (full-scale tone = 0 dB), strongest seen
        float promDb = 0;   // above the noise floor
        int kind = 0;       // 0 fixed, 1 moves with the tuning
        int seen = 0, looked = 0;  // windows with the line, windows that covered its place
    };
    struct Result {
        std::vector<Line> lines;
        int windows = 0;
        int wideWindows = 0;   // windows with a wide signal clearly above the noise
        int unstable = 0;      // lines seen from one centre only
        float floorDb = 0;     // median noise floor
        bool antennaSuspect = false;
    };
    // Analyses all windows taken so far. Any thread.
    Result finish() const;

    // Tests: a window as a spectrum (kN bins in dB, fftshifted, at fs).
    void addWindow(int64_t centerHz, const std::vector<float>& db);

private:
    struct Peak { double rel; float width, level, prom; };
    struct Window { int64_t center; std::vector<Peak> peaks; float floor; bool wide; };
    static Window analyse(int64_t center, const std::vector<float>& db, uint32_t fs);

    kiss_fft_state* cfg_ = nullptr;
    std::vector<float> win_;
    std::vector<cf> frame_, out_;
    std::vector<float> acc_;
    int fill_ = 0, count_ = 0;
    int64_t skip_ = 0, center_ = 0;
    // a request (retuned) is published by reqGen_ after its centre and skip; the processing thread
    // takes it when reqGen_ differs from the one it works on and sets doneGen_ with the window
    std::atomic<int> reqSkip_{0};
    std::atomic<int64_t> reqCenter_{0};
    std::atomic<uint32_t> reqGen_{0}, doneGen_{0};
    uint32_t workGen_ = 0;  // processing thread
    std::atomic<uint32_t> fs_{1920000};

    mutable std::mutex mtx_;
    std::vector<Window> windows_;  // under mtx_
};
