// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// HDLC 4800 data recogniser: tells whether a narrow-band FM channel carries 4800 bit/s synchronous
// HDLC frames (NRZI, X.25 FCS) and counts them. Nothing of a frame is kept or handed out: only
// counts, lengths, timing and the signal-to-noise ratio. Any 4800 bit/s NRZI HDLC link on a
// 12.5 kHz FM channel, from either of the two ways such modems drive a radio:
//   - phase modulation (a baseband modem on the radio's microphone input, pre-emphasised): the
//     carrier phase steps at each change of the line signal, the FM discriminator shows a short
//     pulse per change, alternating in sign;
//   - frequency modulation (FSK / GMSK modems): the discriminator shows the line levels.
// Both are read from one quantity, the phase change over one bit, s = arg(y[n] conj(y[n-T])):
// for phase modulation s is a pulse at every change of the line signal, for frequency modulation
// s is the line level and its change over one bit is the pulse. A pulse is a zero, none a one
// (NRZI), so neither path needs the polarity or the level of the line signal.
//   1. complex low-pass (4 kHz) and decimation 48 -> 24 kHz, 5 samples per bit,
//   2. phase path: s minus its mean over 32 bits (the carrier offset; the pulses alternate in sign,
//      so they move the mean by at most one pulse / 32); frequency path: the phase change over 2
//      samples summed over one bit (the line level, up to +-5 kHz), minus the same one bit earlier,
//   3. per path the pulse amplitude is the highest |pulse| in the last 16 bits (bit stuffing puts a
//      change in every six); a pulse above 0.42 of it is a zero,
//   4. every one of the 5 sampling phases of both paths has its own HDLC deframer (packet.h), so
//      there is no clock to recover: a frame counts when its FCS is right, and the copies of one
//      frame from neighbouring phases or the other path (ends within 2 bits) count once.
// What is counted for a good frame: its length in octets with the FCS, its start (the end of its
// opening flag) for the frame grid, and the SNR from the phase noise in its bits without a change.
// A good frame counts only when another one comes within 60 s of it (kConfirmMs): about 5 frames a
// second reach the FCS on noise, so one wrong frame passes in about 3-4 hours; it stays uncounted.
// Recognised: 2 counted frames in the last 10 s; a sparse link: 2 in the last 60 s, fewer in 10 s.
#include "packet.h"
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

class Hdlc4800Decoder {
public:
    using cf = std::complex<float>;
    static constexpr int kRate = 48000;        // input: complex channel samples (NFM 12.5 kHz)
    static constexpr int kBitRate = 4800;
    static constexpr int kInnerRate = 24000;
    static constexpr int kSpb = kInnerRate / kBitRate;  // samples per bit after the decimation
    static constexpr int kPaths = 2, kPhases = kSpb;
    static constexpr int kMinOctets = 4;        // address, control and FCS: the shortest HDLC frame
    static constexpr int kMaxOctets = 1024;
    static constexpr int kLenBins = 64;         // octets 0..62, the last bin 63 and more
    static constexpr int kRecentMs = 10000;     // frames per second and the recognition over this window
    static constexpr int kMinRecent = 2;        // good frames in that window that recognise the signal
    static constexpr int kStallMs = 1000;       // no samples for this long (the stick stalled): not recognised
    // a good frame counts only with another good frame within this time (before or after it): on
    // noise about one wrong frame in 3-4 hours passes the FCS, two so close together practically never
    static constexpr int kConfirmMs = 60000;
    // a sparse link (an uplink with a burst every 10-30 s): at least kMinRecent counted frames in this
    // window but fewer in kRecentMs. Two counted frames are already a confirmed pair, so on noise this
    // needs two wrong frames within 60 s: with about 0.28 an hour, once in some 400 hours
    static constexpr int kSparseMs = 60000;
    static constexpr int kGridIntervals = 63;   // frame starts kept for the grid
    static constexpr int kMinIntervals = 12;    // intervals needed before a grid is named

    enum Modulation { ModNone, ModPhase, ModFrequency };

    struct Stats {
        bool recognised = false;       // at least kMinRecent good frames in the last kRecentMs
        bool sparse = false;           // not recognised, but at least kMinRecent in the last kSparseMs
        int modulation = ModNone;      // the path that decoded most frames
        long long frames = 0;          // frames with a good FCS (each once)
        float perSecond = 0;           // of them over the last kRecentMs (or since the start)
        int minOctets = 0, maxOctets = 0;  // with the FCS; 0 before the first frame
        long long lengths[kLenBins] = {};
        float gridMs = 0;              // the frame starts lie on a grid of this period; 0 none (yet)
        float snrDb = NAN, minSnrDb = NAN, maxSnrDb = NAN;  // last good frame, lowest, highest
    };

    Hdlc4800Decoder();
    void reset();
    // complex channel samples at kRate (NFM channel filter)
    void feed(const cf* x, size_t n);
    // the state after the last block; neither recognised nor sparse once no samples came for kStallMs
    Stats stats() const;

    // ---- building blocks, public for the host test
    // the period (ms) of a grid that at least 90 % of the intervals (ms) are multiples of, within
    // 1.5 ms; the longest such period from 10 ms up, 0 when there is none or too few intervals
    static float gridPeriod(const std::vector<double>& intervalsMs);
    // noise-equivalent bandwidth of the input low-pass in Hz (the SNR is given in 12.5 kHz)
    double noiseBandwidth() const;

private:
    struct Deframer {
        HdlcDeframer h{kMaxOctets};
        long long startAt = -1;        // inner sample of the last flag
        double noise = 0;              // sum of squares of the decision value in bits without a pulse
        long noiseN = 0;               //   and without one in the bits either side
        bool p1 = true, p2 = true;     // the last two decisions were pulses
        float q1 = 0;                  // the last decision value
    };
    struct Pending {                   // a good frame waiting for its copies from other phases
        bool valid = false;
        long long start = 0, end = 0;
        int octets = 0;
        float snr = NAN;
        int votes[kPaths] = {};
    };
    void inner(cf y);
    void decide(int path, int phase, float q);
    void goodFrame(int path, const Deframer& d, int octets);
    void commit();
    void count(const Pending& f);
    void grid();
    void publish();

    static constexpr int kDecTaps = 41;
    static constexpr int kMeanBits = 32;        // carrier offset: mean of the phase path over this many bits
    static constexpr int kAmpBits = 16;         // pulse amplitude: highest pulse in this many bits
    // a pulse above this share of it is a change; below a half, as the highest pulse in noise lies
    // above the mean pulse (best of 2 % steps on the test transmitter's SNR table)
    static constexpr float kThreshold = 0.42f;
    static constexpr int kDelay = kMeanBits * kSpb / 2;
    static constexpr int kRing = 256, kMask = kRing - 1;
    std::vector<float> hDec_;
    std::vector<cf> histDec_;
    int posDec_ = 0, phaseDec_ = 0;
    cf y_[kRing];                      // inner samples (ring)
    float s_[kRing] = {};              // phase change over one bit, smoothed (ring)
    float f_[kRing] = {};              // frequency: phase change over 2 samples, mean over one bit (ring)
    float fRaw_[kRing] = {};
    double sSum_ = 0;                  // sum of s over the last kMeanBits bits
    long long n_ = 0;                  // inner samples
    float blockMax_[kPaths][kAmpBits] = {};  // highest |q| per bit block (ring)
    float amp_[kPaths] = {};           // pulse amplitude per path
    Deframer dec_[kPaths][kPhases];
    Pending pend_;
    Pending held_;                     // a good frame without a partner yet (not counted)
    long long lastCounted_ = -1;       // inner sample of the end of the last counted frame
    long long pathFrames_[kPaths] = {};
    std::deque<long long> ends_;       // inner sample of the ends of the frames counted in the last kSparseMs
    std::vector<long long> starts_;    // the last good frames' starts, oldest first
    double snrCorr_ = 0;               // dB from the low-pass's bandwidth to 12.5 kHz
    Stats st_;
    mutable std::mutex mtx_;
    Stats pub_;
    std::chrono::steady_clock::time_point lastFeed_;
};
