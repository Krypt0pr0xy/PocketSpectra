// SPDX-License-Identifier: GPL-2.0-or-later
// Spur filter: interference lines (harmonics of the stick's 28.8 MHz crystal, lines made inside the
// receiver, a switching supply or a charger the user points at) found in the waterfall spectrum.
// Two kinds of line, treated differently:
//   - marked by hand: the user's explicit choice. Removed in every mode, also inside the channel that
//     is demodulated or decoded (a whistle in an AM or SSB channel is what a manual notch is for):
//     in the analog channel by ChannelSpurs, in the wideband modes by SpurCanceller wherever it lies.
//     One exception: never at the carrier or centre of the station the analog receiver is tuned to
//     (ChannelBand::guard): there the button marks nothing, and a line marked earlier (tuned
//     elsewhere) is neither removed, nor hidden, nor reported as removed.
//   - found automatically: never removed inside a channel that is demodulated or decoded (it can be
//     the wanted signal or part of it). It is reported (listed, drawn as a mark, not erased from the
//     waterfall) and the scanner's spectrum leaves it out, so it cannot stop the scanner. In the
//     wideband modes it is notched outside the spectrum the decoder uses.
// The switch (setEnabled) is the automatic part only; marked lines work whatever it says.
//
// Detection (SpurDetector, processing thread, fed with every spectrum frame):
//   - 0.5 s blocks of averaged power; noise floor = 25th percentile of 32-bin segments
//   - candidate: narrow peak (-6 dB width <= 25 kHz) at least 10 dB above the floor
//   - candidates are kept in absolute frequency, also while out of view (the list survives retuning)
//   - "steady": over a long observation (>= 20 blocks = 10 s in view) present in >= 95 % of the
//     blocks, level std <= 1 dB (no fading, no level changes of modulation), a fixed frequency, no
//     wider than a carrier through the window and no sidebands beside it (unmodulated)
//   - "spur" (confirmed): steady AND a property no station has:
//       * it moves with the tuning: after three retunes it sits at the same place relative to the
//         stick centre, with the same level (+-1.5 dB) and width, while its old frequency (well inside
//         the view) is down at the noise floor (made inside the receiver), or
//       * it sits on a multiple of 28.8 MHz in the stick's own frequency frame: the stick tunes with
//         the same crystal, so its harmonics lie on n x 28.8 MHz x (1 + ppm 1e-6) on the corrected
//         scale shown (setPpm), whatever the crystal's real error. Tolerance one bin: half a bin for
//         the estimate of the line's centre, half a bin for the tuner synthesizer's step.
//     Equal spacing, a channel raster or a steady carrier alone are never enough: real stations
//     have them too. A confirmed line loses the status when it shows modulation or level changes.
//   - lines marked by hand are spurs until removed; the comb spacing shown is that of the marked lines
//
// Suppression in the wideband modes (SpurCanceller, Engine: DAB, ADS-B, 433 MHz, AIS, ACARS): a
// tracking notch per line on the raw band; automatic lines only outside the spectrum the mode's
// decoder uses (setOccupied()), marked lines wherever they are.
//   - the notch is narrow (a phase-locked loop follows the line, from the measured line width)
//   - when the power at the line rises 6 dB above the learned spur level a real signal is there:
//     the notch steps aside (output untouched) until the level is back; a level that stays steady
//     at the new value for 4 s is taken as the line's new level (the line itself got stronger)
#pragma once
#include "common.h"
#include "dsp.h"
#include <cmath>
#include <mutex>

struct SpurLine {
    double hz = 0;        // absolute frequency
    float widthHz = 0;    // -6 dB width of the line
    float levelDb = 0;    // level in dBFS (spectrum scale: full-scale tone = 0 dB)
    bool manual = false;  // marked by the user: kept until removed, removed in every mode and channel
};

// Result of marking a signal by hand (SpurDetector::mark).
struct SpurMark {
    // AtCarrier: the only line in the channel is at the tuned station's carrier or centre (not marked)
    enum Code { Ok = 0, NoSignal = 1, TooWide = 2, NoData = 3, AtCentre = 4, Already = 5, AtCarrier = 6 };
    int code = NoData;
    double hz = 0;        // centre of the line found
    float widthHz = 0;
    float promDb = 0;     // above the noise floor
};

// The analog receiver's channel relative to its tuned frequency (AnalogRx::channelBand()): the
// passband [lo, hi] in Hz, and a guard of +-guard Hz around the tuned frequency where the wanted
// signal has its carrier (AM) or its centre (FM and the modes decoded from it). guard is 0 in SSB and
// CW, whose tuned frequency carries nothing of the signal. A line marked by hand is never removed
// inside the guard, and the button never marks one there.
struct ChannelBand {
    float lo = 0, hi = 0, guard = 0;
    // a line of this width at f (Hz from the tuned frequency) reaches into the passband (with the
    // channel filter's transition, kEdgeHz)
    bool contains(double f, float width) const { return f >= lo - kEdgeHz - 0.5 * width && f <= hi + kEdgeHz + 0.5 * width; }
    bool guarded(double f, float width) const { return guard > 0 && std::fabs(f) <= guard + 0.5 * width; }
    static constexpr float kEdgeHz = 500.f;
};

class SpurDetector {
public:
    // the automatic part (finding lines); marked lines stay active either way
    void setEnabled(bool on);
    bool enabled() const { return enabled_.load(); }
    // frequency correction set on the stick (ppm): the clock-harmonic rule works in the stick's frame
    void setPpm(int ppm) { ppm_.store(ppm); }
    // One spectrum frame: n bins in dB, fftshifted (DC in the middle), stick centre and sample rate.
    void feed(const float* db, int n, int64_t centerHz, uint32_t fs);
    // Confirmed and marked lines; version() changes whenever the list changes.
    std::vector<SpurLine> lines() const;
    uint32_t version() const { return version_.load(); }
    int count() const { return count_.load(); }
    // Comb spacing of the marked lines in Hz (0 = none), for the display and the log.
    double combHz() const { return combHz_.load(); }
    void reset();
    // After a gain change: take the next measured levels as the new spur levels.
    void relevel();
    // Marking by hand: analyses the averaged spectrum within +-searchHz of hz (absolute) and, if a
    // narrow line (<= kMaxWidthHz, >= kManualPromDb above the noise) is there, adds the strongest as
    // a spur that stays until removed. Any thread.
    SpurMark mark(double hz, double searchHz) { return mark(hz - searchHz, hz + searchHz, {}); }
    // The same within [loHz, hi] (absolute), never choosing a line within one of the guards (absolute
    // centre, half width): there the tuned station has its carrier (Engine::markSpur). Only real peaks
    // count, not the window's leakage beside a stronger one, nor a pair mirrored across a guard
    // (sidebands). AtCarrier: the only line is in a guard, or the line beside it is stronger than the
    // one in the guard (tuned beside the station: that line is most likely its carrier).
    SpurMark mark(double loHz, double hiHz, const std::vector<std::pair<double, double>>& guards);
    // Restores a line marked earlier (stored by the app), without analysis.
    void addManual(double hz, float widthHz);
    void removeManual(double hz);
    std::vector<SpurLine> manualLines() const;
    // Lines that are really being removed now (absolute Hz), from the cancellers (processing thread).
    // keep (absolute centre, half width): the guard of the tuned station, where a marked line is not
    // removed (ChannelSpurs) and is not hidden in any frame either, also not in the scanner's.
    void setFiltered(const std::vector<double>& absHz, std::vector<std::pair<double, double>> keep = {});
    // Interpolates lines out of a spectrum frame (same layout as feed()). all = false: only those being
    // removed (the waterfall: a line that is only listed stays visible there, the UI marks it);
    // all = true: every listed line (the scanner's spectrum: a line must not make the scanner stop).
    void hide(float* db, int n, int64_t centerHz, uint32_t fs, bool all = false) const;
    // the crystal rule, public for the tests: hz on the shown (ppm-corrected) scale
    static bool crystalHarmonic(double hz, double binHz, int ppm);
    // All active lines for the display: hidden ones are drawn as a mark there.
    struct Active { double hz; float widthHz, levelDb; bool manual, filtered; };
    std::vector<Active> active() const;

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
        double markHz = 0;          // marked by hand: the frequency the app stored (removal goes by it)
        int shiftN = 0;             // blocks a confirmed line has been off its level, steadily
        float shiftMin = 0, shiftMax = 0;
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
    void block(int64_t centerHz, uint32_t fs, bool autoOn);
    void classify(bool autoOn);
    void addView(double lo, double hi);
    std::vector<std::pair<double, double>> views_;  // parts of the band seen so far
    std::atomic<bool> enabled_{true};
    std::atomic<int> ppm_{0};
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
    std::vector<double> filtered_;  // under mtx_
    std::vector<std::pair<double, double>> keep_;  // under mtx_
    bool kept(const SpurLine& s) const;
    std::atomic<uint32_t> version_{0};
    std::atomic<int> count_{0};
    std::atomic<double> combHz_{0};
};

// The wideband modes' notches on the raw band.
class SpurCanceller {
public:
    // Spur lines relative to the stick centre (processing thread, before processWide()).
    void setSpurs(const std::vector<SpurLine>& rel);
    // Parts of the band (Hz relative to the stick centre) where the decoder's signal is: no notch for an
    // automatic line there (a marked one is notched wherever it is).
    void setOccupied(const std::vector<std::pair<double, double>>& occ) { occupied_ = occ; }
    // In-place on the full stick band (0 Hz = stick centre). The loop and the signal checks run
    // once per 64 samples, so it is cheap enough at 2 MS/s. A notch is at most a few hundred Hz wide.
    void processWide(cf* x, size_t n, float fs);
    // processWide() on raw stick bytes (cu8 I/Q), in place. Back to bytes with a random dither of
    // one step, so the rounding leaves noise and no tones of its own; untouched while no notch works,
    // and not even converted while no line may be notched (ADS-B, 433 MHz with automatic lines only).
    void processCu8(uint8_t* cu8, size_t nBytes, float fs);
    void reset();
    int active() const { return active_; }   // lines removed in the last block
    // lines removed in the last block (relative Hz), for hiding them in the display
    const std::vector<double>& working() const { return working_; }
    uint64_t converted() const { return converted_; }  // samples converted from bytes so far
private:
    struct Notch {
        double relHz = 0;      // spur relative to the stick centre (from the detector)
        float width = 0, pow = 0;
        float fll = 0;            // loop frequency offset from relHz (Hz)
        cf ph{1, 0}, e{0, 0}, lp{0, 0};
        float ePow = 0, ref = 0;  // short-term power at the line, learned spur power
        float lock = 0;           // mean cos of the loop's phase error
        int warm = 0;
        int newLevel = 0;         // blocks the level has stayed steady at a new value while stepped aside
        float nlMean = 0, nlVar = 0;
        bool bypass = false, used = false, manual = false;
    };
    bool occupied(double relHz, float width) const;
    bool eligible(const Notch& nt, float fs) const;
    std::vector<Notch> notches_;
    std::vector<std::pair<double, double>> occupied_;
    std::vector<double> working_;
    int active_ = 0;
    std::vector<cf> wideBuf_;
    uint32_t dither_ = 12345;
    uint64_t converted_ = 0;
};

// Marked lines in the channel of the analog receiver: a tracking notch per line on the channel samples
// after the first decimator (192 kHz, 48 kHz on the narrow input), before any demodulation, also in
// the passband (the real one: USB and LSB lie on one side of the tuned frequency), but never in the
// guard around the tuned station's carrier or centre. Only lines marked by hand come here. A notch follows its line (phase-locked loop; the
// detector moves the line's frequency when it drifts), steps aside while a stronger signal sits on
// it, takes a steady new level after 4 s (a line that got stronger), and starts afresh when the
// sample rate or the tuning changes. At most kMax notches, the strongest lines in the channel.
class ChannelSpurs {
public:
    static constexpr int kMax = 4;
    // marked lines relative to the stick centre
    void setLines(const std::vector<SpurLine>& rel);
    // In place. fs: rate of x; tunedHz: the frequency at 0 Hz of x relative to the stick centre;
    // band: the channel around it (a line outside the passband is removed by the channel filter, one
    // in the guard is left alone).
    void process(cf* x, size_t n, float fs, double tunedHz, const ChannelBand& band);
    void reset();
    // marked lines (relative Hz) removed now: by a working notch, or by the channel filter (outside);
    // a line in the guard is not among them
    const std::vector<double>& removed() const { return removed_; }
    int working() const { return working_; }  // notches removing a line in the channel now
private:
    struct Notch {
        double relHz = 0;
        float width = 0, pow = 0;
        float fll = 0;             // loop frequency offset from relHz (Hz)
        cf ph{1, 0}, e{0, 0}, lp{0, 0}, lp2{0, 0};
        float ePow = 0, ref = 0, lock = 0;
        int warm = 0, newLevel = 0;
        float nlMean = 0, nlVar = 0;
        bool bypass = false, used = false;
        void restart() { fll = 0; ph = {1, 0}; e = lp = lp2 = {0, 0}; ePow = ref = lock = 0; warm = newLevel = 0; bypass = false; }
    };
    std::vector<Notch> notches_;
    std::vector<double> removed_;
    int working_ = 0;
    float fs_ = 0;
    double tuned_ = 0;
};
