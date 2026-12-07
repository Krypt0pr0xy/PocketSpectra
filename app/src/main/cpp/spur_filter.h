// SPDX-License-Identifier: GPL-2.0-or-later
// Automatic spur filter: finds interference lines (harmonics of a switching power supply, of the
// stick's 28.8 MHz crystal, of USB clocks) in the waterfall spectrum and removes them from the
// channel of the analog receiver before demodulation.
//
// Detection (SpurDetector, processing thread, fed with every spectrum frame):
//   - 0.5 s blocks of averaged power; noise floor = 25th percentile of 32-bin segments
//   - candidate: narrow peak (-6 dB width <= 25 kHz) at least 10 dB above the floor
//   - candidates are kept in absolute frequency, also while out of view (the list survives retuning)
//   - "steady": over a long observation (>= 20 blocks = 10 s in view) present in >= 95 % of the
//     blocks, level std <= 1 dB (no fading, no level changes of modulation), a fixed frequency, no
//     wider than a carrier through the window and no sidebands beside it (unmodulated)
//   - "spur" (confirmed): steady AND a property no station has:
//       * it moves with the tuning: after retuning it sits at the same place relative to the stick
//         centre while its old frequency (still in view) is empty (made inside the receiver), or
//       * it sits exactly on a multiple of 28.8 MHz (the stick's own crystal; the stick tunes with
//         the same crystal, so the line is there to the bin whatever the crystal's error)
//     Equal spacing, a channel raster or a steady carrier alone are never enough: real stations
//     have them too. A confirmed line loses the status when it shows modulation or level changes.
//   - lines marked by hand are spurs until removed; the comb spacing shown is that of the marked lines
//
// Suppression (SpurCanceller, in AnalogRx at the channel rate, 192 or 48 kHz):
//   - one tracking notch per spur inside the receiver passband: an NCO at the spur frequency, a
//     one-pole lowpass of the mixed-down signal estimates the spur, the estimate is subtracted.
//     A frequency loop follows the line when it drifts or wobbles (switching supplies do).
//   - the notch is narrow (from the measured line width, at most 15 % of the channel bandwidth)
//   - the centre of the channel is never touched (the wanted carrier)
//   - when the power at the line rises 6 dB above the learned spur level a real signal is there:
//     the notch steps aside (output untouched) until the level is back at the spur level.
#pragma once
#include "common.h"
#include "dsp.h"
#include <mutex>

struct SpurLine {
    double hz = 0;        // absolute frequency
    float widthHz = 0;    // -6 dB width of the line
    float levelDb = 0;    // level in dBFS (spectrum scale: full-scale tone = 0 dB)
    bool manual = false;  // marked by the user: kept until removed, also in the channel centre
};

// Result of marking a signal by hand (SpurDetector::mark).
struct SpurMark {
    enum Code { Ok = 0, NoSignal = 1, TooWide = 2, NoData = 3, AtCentre = 4, Already = 5 };
    int code = NoData;
    double hz = 0;        // centre of the line found
    float widthHz = 0;
    float promDb = 0;     // above the noise floor
};

class SpurDetector {
public:
    void setEnabled(bool on);
    bool enabled() const { return enabled_.load(); }
    // One spectrum frame: n bins in dB, fftshifted (DC in the middle), stick centre and sample rate.
    void feed(const float* db, int n, int64_t centerHz, uint32_t fs);
    // Confirmed spurs; version() changes whenever the list changes.
    std::vector<SpurLine> lines() const;
    uint32_t version() const { return version_.load(); }
    int count() const { return count_.load(); }
    // Comb spacing in Hz (0 = none found), for the display and the log.
    double combHz() const { return combHz_.load(); }
    // the comb continues down to 0 Hz (lines at n * combHz): the canceller's reference mode needs it
    bool combHarmonic() const { return combHarm_.load(); }
    void reset();
    // After a gain change: take the next measured levels as the new spur levels.
    void relevel();
    // Marking by hand: analyses the averaged spectrum within +-searchHz of hz (absolute) and, if a
    // narrow line (<= kMaxWidthHz, >= kManualPromDb above the noise) is there, adds it as a spur
    // that stays until removed. Any thread.
    SpurMark mark(double hz, double searchHz);
    // Restores a line marked earlier (stored by the app), without analysis.
    void addManual(double hz, float widthHz);
    void removeManual(double hz);
    std::vector<SpurLine> manualLines() const;
    // Interpolates the confirmed lines out of a spectrum frame (same layout as feed()).
    void hide(float* db, int n, int64_t centerHz, uint32_t fs) const;

    // tuning constants (public for the tests)
    static constexpr int kFramesPerBlock = 12;   // 25 frames/s -> about 0.5 s
    static constexpr float kMinPromDb = 10.f;
    static constexpr float kMaxWidthHz = 25000.f;
    static constexpr int kSteadyBlocks = 20;  // 10 s in view
    static constexpr float kMinCombHz = 100000.f;
    static constexpr float kManualPromDb = 6.f;

private:
    struct Cand {
        double hz = 0;
        float width = 0, level = 0, levelVar = 0, prom = 0;
        double hzVar = 0;
        float presence = 1.f;  // share of blocks in view with the line (decaying average)
        int inView = 0, gone = 0;
        bool steady = false, confirmed = false;
        bool manual = false, levelKnown = true;
        float sb = 0;               // sideband excess (dB), see block()
        int64_t lastCenter = 0;     // stick centre when last seen
        int tuneHits = 0;           // seen again at the same place relative to the centre after a retune
        int fixedHits = 0;          // seen again at the same absolute frequency after a retune
        long lastBlock = 0;         // block count when last in view
        double binHz = 0;
    };
    void publish();             // cands_ -> out_ (processing thread, or under mtx_ with no block running)
    std::vector<Cand> manualAdd_;     // marked lines waiting for the processing thread (under mtx_)
    std::vector<double> manualDel_;   // removals waiting (under mtx_)
    std::vector<SpurLine> manual_;    // the marked lines (under mtx_), for the app
    // running average of the raw spectrum (power), for mark(); kept also while the filter is off
    std::vector<float> snap_;
    int64_t snapCenter_ = 0;
    uint32_t snapFs_ = 0;
    int snapFrames_ = 0;
    void block(int64_t centerHz, uint32_t fs);
    void classify();
    void addView(double lo, double hi);
    std::vector<std::pair<double, double>> views_;  // parts of the band seen so far
    std::atomic<bool> enabled_{true};
    std::atomic<int> relevel_{0};  // blocks until the new levels are taken (the first may mix old and new gain)
    bool resetReq_ = false;  // under mtx_
    std::vector<float> acc_, lvl_, floor_, tmp_;
    int frames_ = 0;
    int64_t accCenter_ = 0;
    uint32_t accFs_ = 0;
    std::vector<Cand> cands_;
    long block_ = 0;
    mutable std::mutex mtx_;
    std::vector<SpurLine> out_;
    std::atomic<uint32_t> version_{0};
    std::atomic<int> count_{0};
    std::atomic<double> combHz_{0};
    std::atomic<bool> combHarm_{false};
};

class SpurCanceller {
public:
    // Spur lines relative to the stick centre (processing thread, before process()). combHz: the
    // spacing of a harmonic comb (0 = none), centerHz: the stick centre, to find each line's harmonic.
    void setSpurs(const std::vector<SpurLine>& rel, double combHz = 0, int64_t centerHz = 0);
    // Reference mode, on the full-rate input after the receiver's mixer and before its first
    // decimator dec1 (same samples, same instant): a phase-locked loop follows a strong comb line
    // outside the channel; from its phase the lines inside the channel are rebuilt (same supply,
    // n/m times the phase wobble) and passed through a copy of dec1, so the replica lines up with
    // the channel samples exactly. process() then subtracts them with an adaptive weight (LMS).
    void track(const cf* x, size_t n, float fsIn, double tunedHz, float chanBw, const dsp::DecimatorC& dec1);
    // In-place on the channel samples. fs: their rate; tunedHz: frequency at 0 Hz of these samples
    // relative to the stick centre; chanBw: channel bandwidth (protects the centre, limits the notch).
    void process(cf* x, size_t n, float fs, double tunedHz, float chanBw);
    // Wideband variant for the modes without an analog channel (DAB, ADS-B, 433 MHz, AIS, ACARS):
    // in-place on the full stick band (0 Hz = stick centre). Same tracking notch, but the loop and
    // the signal checks run once per 64 samples, so it is cheap enough at 2 MS/s. A notch is at
    // most a few hundred Hz wide: of a 1.5 MHz DAB block or a 1 us ADS-B pulse it takes nothing.
    void processWide(cf* x, size_t n, float fs);
    // processWide() on raw stick bytes (cu8 I/Q), in place. Back to bytes with a random dither of
    // one step, so the rounding leaves noise and no tones of its own; untouched while no notch works.
    void processCu8(uint8_t* cu8, size_t nBytes, float fs);
    void reset();
    int active() const { return active_; }   // lines removed in the last block
    bool locked() const { return refOk_; }   // reference loop running
private:
    struct Notch {
        double relHz = 0;      // spur relative to the stick centre (from the detector)
        long harm = 0;         // harmonic number on the comb (0 = not on a harmonic comb)
        float width = 0, pow = 0;
        // notch mode (no reference): phase-locked loop on the line, narrow amplitude estimate
        float fll = 0;            // loop frequency offset from relHz (Hz)
        cf ph{1, 0}, e{0, 0}, lp{0, 0};
        float ePow = 0, ref = 0;  // short-term power at the line, learned spur power
        float lock = 0;           // mean cos of the loop's phase error
        int warm = 0;
        bool bypass = false, used = false, manual = false;  // manual: may sit in the channel centre
        // reference mode
        bool repOn = false;
        dsp::DecimatorC dec;
        std::vector<cf> repIn, rep;
        size_t repN = 0;
        cf nomPh{1, 0}, wobPh{1, 0}, w{0, 0};
        float repPow = 1;
    };
    std::vector<Notch> notches_;
    double combHz_ = 0;
    int64_t center_ = 0;
    // reference loop
    long refHarm_ = 0;
    bool refOk_ = false;
    cf refNom_{1, 0}, refWob_{1, 0}, refLp_{0, 0};
    float refFreq_ = 0;     // loop integrator (rad/sample)
    float refSig_ = 0, refNoise_ = 0;
    int active_ = 0;
    std::vector<cf> wideBuf_;
    uint32_t dither_ = 12345;
};
