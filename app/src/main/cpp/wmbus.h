// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Wireless M-Bus recogniser (EN 13757-4, modes T1 and C1 at 868.95 MHz): tells whether smart meters
// send in the stick's band and counts their telegrams. Meter identities (manufacturer, address),
// the control field and every byte of the payload are personal data: the bytes of a telegram live
// only in a local buffer of the frame reader for the CRC check, which is cleared right after it.
// Nothing of them is kept, logged or handed out; Stats has no field that could carry them.
//
// Both modes send 2-FSK at 100 kchip/s with about +-50 kHz (T1: 3-of-6 coded, C1: NRZ):
//   1. the stick runs at 1.2 MS/s with its centre kOffsetHz below the channel (away from the stick's
//      own line at the centre); mix, low-pass (120 kHz) and decimation by 3 -> 400 kS/s, 4 samples per chip,
//   2. FM discriminator (phase change per sample), summed over one chip,
//   3. sync search by 4 searchers, each with its own chip clock (a timing loop on the crossings of
//      the threshold, started a quarter chip apart, so one of them is near the chip centre before
//      its loop has settled; on a preamble they all settle on the same instants): the last 16 chips
//      of the preamble (0101...) and the sync word 0000111101, either polarity, accepted only while
//      the channel is at least 3 dB above its noise floor. The threshold (the carrier offset) is the
//      power-weighted mean of the discriminator over the last 32 chips, which the preamble fills,
//   4. the searcher's frame reader takes over its clock and threshold and reads the first block: C1 when the next 16 chips are 0x54CD (frame format A) or 0x543D
//      (format B), else T1 (3-of-6, format A). A telegram counts as synchronised when its length
//      field is plausible (T1: its two 3-of-6 words are valid), as good when the CRC of the first
//      block is right (format A: L, C, M, A and CRC; format B: the CRC over the first block and the
//      second block up to 126 octets),
//   5. the copies of one telegram from neighbouring phases (sync within 6 samples) count once.
// The sync word, the 3-of-6 table and the CRC (EN 13757-4: x^16+x^13+x^12+x^11+x^10+x^8+x^6+x^5+x^2+1,
// start 0, inverted) are as rtl_433's m_bus decoder (GPL-2.0-or-later) reads them.
#include "common.h"
#include "dsp.h"
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

class WmbusRx : public SampleSink {
public:
    static constexpr int kInputRate = 1200000;             // stick rate
    static constexpr int64_t kChannelHz = 868950000;       // T1 / C1, meter to other device
    static constexpr int kOffsetHz = 250000;               // the channel lies this far above the stick centre
    static constexpr int64_t kCenterHz = kChannelHz - kOffsetHz;
    static constexpr int kDecim = 3;
    static constexpr int kInnerRate = kInputRate / kDecim;  // 400 kS/s
    static constexpr int kChipRate = 100000;
    static constexpr int kSpc = kInnerRate / kChipRate;     // samples per chip
    static constexpr int kRecentMs = 60000;    // telegrams per second and the recognition over this window
    static constexpr int kStallMs = 1000;      // no samples for this long (the stick stalled): not recognised

    enum Mode { ModeT = 0, ModeC = 1 };

    struct Stats {
        bool recognised = false;       // at least one good telegram in the last kRecentMs
        long long synced = 0;          // telegrams with a sync word and a plausible length field
        long long good = 0;            // of them with a right CRC of the first block (each once)
        long long modeT = 0, modeC = 0;  // good ones per mode
        float perSecond = 0;           // good telegrams per second over the last kRecentMs (or since the start)
        float snrDb = NAN, minSnrDb = NAN, maxSnrDb = NAN;  // of the good telegrams: last, lowest, highest (in 200 kHz)
    };

    WmbusRx();
    void onSamples(const uint8_t* cu8, size_t nBytes) override;
    // the engine calls reset() when it enters the mode and when it leaves it, so a telegram cut off
    // by a stop leaves nothing behind in the readers
    // complex samples at kInputRate with the channel at +kOffsetHz (also used by the host test)
    void process(const cf* x, size_t n);
    void reset();
    // the state after the last block; not recognised once no samples came for kStallMs
    Stats stats() const;
    // noise-equivalent bandwidth of the channel filter in Hz (the SNR is given in 200 kHz)
    double noiseBandwidth() const;
    // the record jni.cpp hands to the app, fields separated by 0x1F (a value not known yet is "-"):
    // recognised|synced|good|good in mode T|good in mode C|good per second|SNR dB last|lowest|highest
    static std::string record(const Stats& s);
    // test only (processing thread): sync patterns seen before the level check
    long long huntHits() const { return huntHits_; }
    // test only (processing thread): no octet or chip of a telegram is left in the frame readers
    bool readersClear() const;

private:
    struct Clock {                     // chip clock: next sampling instant (inner samples) and the chip period
        double ts = 0, period = kSpc;
        // y0, y1: the chip sum at samples n-1 and n, already minus the threshold
        void track(long long n, float y0, float y1);
    };
    struct Reader {                    // one telegram being read by one searcher
        bool active = false;
        bool inv = false;              // the sync came inverted: higher frequency = 0
        float dc = 0;                  // decision threshold, frozen at the sync
        Clock clk;
        long long syncAt = 0;          // inner sample of the sync word's last chip
        int chips = 0;                 // chips read since the sync
        uint32_t word = 0;             // the last chips
        int mode = -1, format = 0;     // -1 not decided yet; format 0 = A, 1 = B
        int need = 0;                  // octets of the first block
        int octets = 0;
        bool lengthOk = false;
        bool bad3of6 = false;
        double pwr = 0;                // power summed while reading, for the level
        long pwrN = 0;
        uint8_t buf[128];              // the octets: only for the CRC, cleared after it
    };
    struct Event {                     // the outcome of one reader
        bool valid = false;
        long long syncAt = 0;
        bool good = false;
        int mode = ModeT;
        float snr = NAN;
    };
    void inner(cf z);
    void readerSample(Reader& r, long long n, float y0, float y1);
    void chip(Reader& r, int c);
    void finish(Reader& r, bool synced, bool good);
    void commit();
    void publish();

    static constexpr int kTaps = 48;
    static constexpr int kSyncBits = 26;       // 16 preamble chips and the 10 of the sync word
    static constexpr int kDcLen = 32 * kSpc;   // threshold: weighted mean over 32 chips
    static constexpr int kGateLen = kSyncBits * kSpc;
    static constexpr int kNoiseBlock = 800;    // 2 ms blocks of the noise floor
    static constexpr int kNoiseBlocks = 128;   // its minimum over the last 256 ms
    dsp::Nco nco_;
    dsp::DecimatorC dec_;
    std::vector<cf> conv_, mix_, base_;
    cf last_{0, 0};
    float d_[kSpc] = {};               // discriminator, last kSpc samples
    float y_ = 0, yPrev_ = 0;          // sum of them (one chip)
    float dRing_[kDcLen] = {}, pRing_[kDcLen] = {}, gRing_[kGateLen] = {};
    double sumDp_ = 0, sumP_ = 0, sumGate_ = 0;
    static constexpr int kSearchers = 4;
    Clock hclk_[kSearchers];
    uint32_t hunt_[kSearchers] = {};
    Reader rd_[kSearchers];
    double blockSum_ = 0;
    int blockN_ = 0;
    std::vector<float> blocks_;
    int blockPos_ = 0, blocksFilled_ = 0;
    float noise_ = 0;                  // noise floor: power per inner sample (0 = not known yet)
    long long n_ = 0;                  // inner samples
    long long huntHits_ = 0;
    Event pend_;
    std::deque<long long> goods_;      // inner sample of the good telegrams of the last kRecentMs
    double snrCorr_ = 0;               // dB from the filter's noise bandwidth to 200 kHz
    std::vector<float> h_;
    Stats st_;
    mutable std::mutex mtx_;
    Stats pub_;
    std::chrono::steady_clock::time_point lastFeed_;
};
