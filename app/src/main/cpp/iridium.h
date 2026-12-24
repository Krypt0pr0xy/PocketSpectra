// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Iridium recogniser: tells whether the satellites of the Iridium network are heard in the upper
// part of their band (1616-1626.5 MHz) and counts their bursts, by timing and shape only. Nothing
// is demodulated: no symbol, no frame content, no message, no position.
//
// What it uses of the system: TDMA with a 90 ms frame (the simplex slot of 20.32 ms at its start,
// then four uplink and four downlink slots of 8.28 ms), FDMA on a 41.667 kHz raster (channel
// centres 1616 MHz + (n + 1/2) x 41.667 kHz, the 12 simplex channels above 1626.0 MHz), DQPSK at
// 25 ksym/s (about 31 kHz occupied) and a burst that starts with an unmodulated carrier (preamble).
//   1. the stick runs at 2.4 MS/s around 1625.5 MHz (1624.5-1626.5 MHz used); 512-point FFTs
//      (4.69 kHz bins, Hann) without overlap, one per 213 us ("tick"),
//   2. per bin a noise floor (slow mean of the values below 3 times it); a 5-bin window (23 kHz)
//      summed over the last 3 ticks at least kOnDb over its floor is "on"; neighbouring windows that
//      are on form one segment,
//   3. a burst is a segment that stays on (gaps of up to 2 ticks bridged, on in kMinOnShare of its
//      ticks; a segment continues a burst when it overlaps the burst's last one or peaks within 3
//      bins of where it began) for at least kMinBurstMs;
//      while it lasts its spectrum is summed (25 bins around its first peak), and separately that
//      of its carrier preamble: the first 3 ticks and every further tick that on its own is still
//      a carrier at the same bins. The body (the burst without the preamble) gives the centre (power
//      weighted) and the width at -10 dB; the whole burst the SNR in 41.667 kHz. It starts with a
//      carrier when the preamble has kPreambleShare of its power in 3 bins, kPreambleContrast more
//      than the body, and the body is at least 2 ticks long with 30 % of the preamble's power per tick,
//   4. Iridium-shaped: kMinBurstMs..kMaxBurstMs long, kMinWidthHz..kMaxWidthHz wide and starting
//      with a carrier. On its own the carrier check is weak: on the test's TETRA and FSK pager
//      signals about 5 % of the bursts pass it by chance. It keeps those from lining up on the grid
//      in bulk; what keeps them from being recognised is rule 6 (at least half on the grid),
//   5. frame grid: such a burst whose start lies k x 90 ms (k = 1..16, within kGridTolMs) from the
//      start of another one within the last 1.44 s is on the grid, and so is that one. 1.44 s stays
//      below 1530 ms, the first common multiple of Iridium's frame and TETRA's (56.67 ms), so a
//      TETRA uplink in one slot never lines up. Further back, up to kSameChannelFrames (5.94 s),
//      only the previous burst on the same channel (centres within kSameChannelHz) counts, and
//      never at a multiple of kTetraFrames (17 frames = 1530 ms). Weak real bursts are found only
//      one in a few, so their partner within 1.44 s is often missing, while a satellite keeps
//      sending on the same channel in its frame for seconds;
//   6. recognised: at least kMinOnGrid bursts on the grid in the last kRecentMs, and at least half
//      of that time's bursts (Iridium-shaped bursts at random times: about 5 % per burst a second).
// Shown: bursts per second, the share of bursts on the frame grid, the SNR of the bursts and their
// place on the raster. Each satellite has its own Doppler, so the centres are grouped by their
// offset from the raster (up to two groups, kRasterTolHz): the share of centres in a group, the
// groups' offsets (Doppler and the stick's ppm) and the channels (raster positions after the offset
// of each burst's group). With more than two satellites in view the share drops.
#include "common.h"
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

struct kiss_fft_state;

class IridiumRx : public SampleSink {
public:
    static constexpr int kInputRate = 2400000;
    static constexpr int64_t kCenterHz = 1625500000;   // stick centre: 1624.5-1626.5 MHz used
    static constexpr double kRasterHz = 125000.0 / 3;  // 41.667 kHz
    static constexpr double kRasterBaseHz = 1616000000.0 + kRasterHz / 2;  // channel 1
    static constexpr int kFft = 512;
    static constexpr double kBinHz = (double)kInputRate / kFft;  // 4687.5 Hz
    static constexpr double kTickMs = 1000.0 * kFft / kInputRate;  // 0.2133 ms
    static constexpr double kFrameMs = 90.0;
    static constexpr double kUsedHalfHz = 1100000.0;   // the stick's filter rolls off beyond
    static constexpr float kOnDb = 5.f;               // a 5-bin window over 3 ticks (23 kHz, 0.64 ms)
    static constexpr double kMinBurstMs = 1.5, kMaxBurstMs = 21.5;  // the simplex slot is 20.32 ms
    static constexpr double kMinWidthHz = 17000, kMaxWidthHz = 50000;
    static constexpr float kPreambleShare = 0.7f;
    static constexpr float kPreambleContrast = 0.2f;  // that share minus the body's
    static constexpr double kRasterTolHz = 3000;     // a centre this close to an offset raster belongs to it
    static constexpr float kMinOnShare = 0.8f;       // of its ticks a burst must be on
    static constexpr double kGridTolMs = 0.75;
    static constexpr int kGridFrames = 16;           // 16 x 90 = 1440 ms back, any channel
    static constexpr int kSameChannelFrames = 66;    // 66 x 90 = 5940 ms back, the same channel only
    static constexpr double kSameChannelHz = 8000;   // a satellite's Doppler moves less than 2 kHz in 6 s
    static constexpr int kTetraFrames = 17;          // 17 x 90 ms = 27 x 56.67 ms (TETRA): never counted
    static constexpr int kRecentMs = 30000;
    static constexpr int kMinOnGrid = 3;
    static constexpr int kStallMs = 1000;

    struct Stats {
        bool recognised = false;
        long long bursts = 0;           // Iridium-shaped bursts since the start
        long long onGrid = 0;           // of them on the 90 ms frame grid
        long long other = 0;            // bursts of another length or width or without the carrier (not counted above)
        float perSecond = 0;            // Iridium-shaped bursts per second over the last kRecentMs
        int channels = 0;               // raster positions with a burst in the last kRecentMs
        float gridFit = NAN;            // share of the last kRecentMs's bursts on the grid
        float rasterFit = NAN;          // 0..1: share of their centres within kRasterTolHz of one of up to two offset rasters
        float rasterOffsetHz = NAN;     // the offset of the largest group from the raster (Doppler and ppm)
        float rasterOffset2Hz = NAN;    //   and of the second (another satellite), NAN when there is none
        float lastLengthMs = NAN, lastWidthHz = NAN;
        float snrDb = NAN, minSnrDb = NAN, maxSnrDb = NAN;  // in 41.667 kHz: last, lowest, highest
    };

    // One burst as the detector measured it (test and replay tool; no content: timing and shape)
    struct Burst {
        double startMs = 0, lengthMs = 0;
        double hz = 0;                  // centre, absolute
        double widthHz = 0;
        float snrDb = 0;
        bool preamble = false;
        bool shaped = false;
    };

    IridiumRx();
    ~IridiumRx() override;
    IridiumRx(const IridiumRx&) = delete;
    IridiumRx& operator=(const IridiumRx&) = delete;
    void onSamples(const uint8_t* cu8, size_t nBytes) override;
    // complex samples at kInputRate around kCenterHz (also used by the host test)
    void process(const cf* x, size_t n);
    void reset();
    Stats stats() const;
    // jni.cpp's record, fields separated by 0x1F (a value not known yet is "-"):
    // recognised|bursts|on grid|other|per second|channels|grid fit|raster fit|raster offset Hz|second offset Hz|
    // last length ms|last width Hz|SNR dB last|lowest|highest
    static std::string record(const Stats& s);
    // The raster part of Stats (channels, rasterFit, rasterOffsetHz, rasterOffset2Hz) for burst
    // centres [hz] (absolute); used for the bursts of the last kRecentMs, and by the host test
    static void rasterOf(const std::vector<double>& hz, Stats& st);
    // test only (processing thread): the bursts closed since the last call
    std::vector<Burst> takeBursts();
    void keepBursts(bool on) { keep_ = on; }

private:
    struct Open {
        int first = 0;                  // bin of the first peak (centre of acc)
        int lo = 0, hi = 0;             // bins of the segment in the last tick it was on
        long long t0 = 0, t1 = 0;       // first and last tick on
        long long tStart = -1;          // first tick its window was on without the smoothing
        int preN = 0;                   // ticks in pre
        bool tone = true;               // the preamble may still go on
        int ticks = 0;                  // ticks summed (the ticks it was on)
        float acc[25] = {};             // power over the floor, summed
        float pre[25] = {};             //   the same over its carrier preamble (from tStart)
        float floor = 0;                // mean floor per bin there
        float peakRatio = 0;
    };
    struct Seen {                       // an Iridium-shaped burst of the last kRecentMs
        long long t0;
        double startMs;
        double hz;
        bool onGrid;
    };
    void tick();
    void close(const Open& o);
    void publish();
    void raster();

    kiss_fft_state* cfg_ = nullptr;
    std::vector<float> win_;
    std::vector<cf> frame_, out_, conv_;
    int fill_ = 0;
    std::vector<float> p_, floor_;      // per bin, in the order of frequency (bin kFft/2 = centre)
    std::vector<float> p1_, p2_, ps_;   // the two ticks before, the sum of the three
    std::vector<char> on_, fed_;
    long long ticks_ = 0;
    std::vector<Open> open_;
    std::deque<Seen> seen_;
    bool seenChanged_ = true;
    std::vector<Burst> taken_;
    bool keep_ = false;
    Stats st_;
    mutable std::mutex mtx_;
    Stats pub_;
    std::chrono::steady_clock::time_point lastFeed_;
};
