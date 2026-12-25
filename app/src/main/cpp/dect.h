// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// DECT band occupancy: how busy the ten European DECT carriers (1880-1900 MHz) are, from the
// energy of their bursts only. ENERGY ONLY: nothing is demodulated or decoded, no field of any
// burst (no A-field, no identity of a base station, no B-field, no speech) is read, nothing is
// recorded; what stays are the counters below. DECT carries private phone calls: the view shows
// only how busy the band is.
//
// What it uses of the system (ETSI EN 300 175-2, clauses 4.1.1 and 4.2.1): carriers at
// Fc = F0 - c x 1.728 MHz, F0 = 1897.344 MHz, c = 0..9 (1897.344 down to 1881.792 MHz); TDMA frames
// of 11 520 symbols at 1152 ksym/s (10 ms) with 24 full slots of 480 symbols (416.7 us), a burst
// of a full slot lasting about 368 us.
//
// Only a HackRF One or a rad1o reaches 1.9 GHz (RTL sticks end at 1766 MHz). The band is covered
// in five windows of two carriers, which the app tunes in turn (DectRunner); the engine runs at
// kInputRate = 2 x 1.728 MS/s (the HackRF at twice that, 6.912 MS/s, see hackrf_util.h), so each
// window's two carriers sit at +-kInputRate / 4 from its centre, between them the HackRF's own
// centre line. Per window:
//   1. each carrier is mixed to zero by multiplying with (-+j)^n (a quarter of the rate: no
//      multiplications), low-pass filtered (flat to +-560 kHz, kChannelStopDb from 1.13 MHz on,
//      where the other carrier's edge starts) and decimated by 4 to 864 kS/s,
//   2. the power is averaged over bins of 8 samples (9.26 us, 45 per slot, 1080 per frame),
//   3. per carrier a noise floor: the 10th percentile of the bins of each frame, followed (down at
//      once, up by at most 0.2 dB a frame); a carrier busy in most of its slots would raise its own,
//      so the lowest floor of the band plus 3 dB caps it,
//   4. a bin kOnDb or more above the floor is busy; a run of at least kMinBurstBins busy bins is a
//      burst (shorter ones are clicks: the edges of a strong burst next door), it counts
//      max(1, round(length / slot)) slots (a full-slot burst one, a double slot two),
//   5. per carrier: frames watched, the share of busy bins (time occupied), the slots and bursts
//      counted, the mean power of the busy bins (dBFS), the floor.
// A window starts after the samples from before the retune are skipped (Engine::flushSettling); a
// burst under way when it starts, and one still open when it ends, are not counted.
#include "common.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class DectRx : public SampleSink {
public:
    static constexpr int kInputRate = 3456000;         // 2 x 1.728 MS/s
    static constexpr int kCarriers = 10, kWindows = 5;
    static constexpr double kF0 = 1897344000.0, kSpacingHz = 1728000.0;
    static constexpr int kDecim = 4;                   // 864 kS/s per carrier
    static constexpr int kBinSamples = 8;              // 9.26 us
    static constexpr int kBinsPerSlot = 45, kSlots = 24, kBinsPerFrame = kBinsPerSlot * kSlots;  // 10 ms
    static constexpr float kOnDb = 10.f;               // a busy bin: this far over the floor
    static constexpr int kMinBurstBins = 4;            // 37 us: half the shortest DECT packet (P00, 83 us)
    static constexpr float kFloorRiseDb = 0.2f;        // per frame at most
    static constexpr float kBandCapDb = 3.f;           // a carrier's floor at most this over the band's lowest
    static constexpr double kChannelStopDb = 55;
    // centre of carrier c, of window w (carriers 2w at +kInputRate/4 and 2w+1 at -kInputRate/4)
    static int64_t carrierHz(int c) { return (int64_t)(kF0 - c * kSpacingHz + 0.5); }
    static int64_t windowHz(int w) { return (int64_t)(kF0 - (2 * w + 0.5) * kSpacingHz + 0.5); }

    struct Carrier {
        uint64_t frames = 0;     // complete frames watched
        uint64_t bins = 0;       // and their bins
        uint64_t busyBins = 0;   // bins over the threshold
        uint64_t slots = 0;      // busy slots counted (bursts weighted by their length in slots)
        uint64_t bursts = 0;
        int maxSlots = 0;        // the most slots counted in one frame
        double powerSum = 0;     // power of the busy bins (full scale = 1)
        float floorDb = NAN;     // the floor in force (dBFS per bin), NAN before the first frame
    };
    struct Stats {
        Carrier c[kCarriers];
        uint64_t dwells = 0;     // windows watched to their end (a new retune)
        int window = -1;         // the window now, -1 none
    };

    DectRx();
    void onSamples(const uint8_t* cu8, size_t nBytes) override;
    // The engine tuned the stick to [hz]: what comes next belongs to the window there (or to none,
    // then it is ignored), after [skipBytes] from before the change.
    void retuned(int64_t hz, size_t skipBytes);
    // Everything back to zero (a new start of the function).
    void reset();
    Stats stats() const;
    // For the app: per carrier, fields separated by 0x1F, carriers by 0x1E (see DectRunner.kt)
    static std::string record(const Stats& s);
    const std::vector<float>& channelTaps() const { return h_; }

private:
    void clearWindow();
    void endFrame(int k);
    mutable std::mutex mtx_;
    Stats st_;
    std::vector<float> h_;           // channel filter
    int window_ = -1;
    size_t skip_ = 0;
    // per carrier of the window (0: +R/4, 1: -R/4)
    struct Path {
        std::vector<float> hr, hi;   // history (twice the length, see hackrf::Decimator)
        size_t pos = 0;
        float binSum = 0;
        int binN = 0;
        std::vector<float> frame;    // bin powers of the frame being filled
        bool inRun = false, runFromStart = false;
        int runBins = 0;
        int frameSlots = 0;
        bool first = true;           // the first frame of the window: a run in its first bin started earlier
    } p_[2];
    uint64_t n_ = 0;                 // input samples of the window (the phase of the mixers)
};
