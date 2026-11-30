// SPDX-License-Identifier: GPL-2.0-or-later
// Morse (CW) decoder on the audio of the CW demodulator (48 kHz, before the AGC):
//   - tone: the audio is mixed down by the CW pitch and averaged to 2 kHz; every 5 ms the level
//     of five 20 ms Hann windows at -100 .. +100 Hz around the pitch is taken, the strongest one
//     (averaged over about a second) is followed, so a station a little off still decodes,
//   - key: noise = the mean level while the key is up, peak = fast attack and slow decay; the key
//     is down above the middle between both, and only while the peak stands clearly above the
//     noise (no tone, no text),
//   - timing: marks and gaps are collected as durations; the dot length is the one that explains
//     the durations around an element best as 1 and 3 units (marks) and 1 unit (short gaps), so
//     the speed is followed from character to character (5 to 50 WPM). Decoding runs up to
//     8 elements behind the key, which gives the first character of a transmission a speed too.
//     Where the durations fit no dot length (noise keying the threshold), characters are left out,
//   - gaps: below 2 units inside a character, a word gap above 1.6 times the usual gap between
//     characters (follows stretched spacing, "Farnsworth"), at least 4.5 units.
// Prosigns come out as <AR> <SK> <BT> <KN> <AS> <KA>, unknown characters as '*'.
#pragma once
#include <atomic>
#include <complex>
#include <cstddef>
#include <deque>
#include <mutex>
#include <string>

class CwDecoder {
public:
    static constexpr int kRate = 48000;

    explicit CwDecoder(float pitchHz);
    // forgets tone, speed and unfinished characters (new station); decoded text stays
    void reset();
    // CW audio at 48 kHz, any level
    void feed(const float* x, size_t n);
    // text decoded since the last call (thread-safe)
    std::string poll();
    // speed of the last characters in words per minute, 0 while nothing is being decoded
    int wpm() const { return wpm_.load(); }
    // offset of the followed tone from the pitch in Hz
    int toneOffsetHz() const { return (sel_.load() - kBins / 2) * kBinHz; }

    // Text for a code of dots and dashes (".-" -> "A", ".-.-." -> "<AR>"), nullptr if unknown.
    static const char* lookup(const std::string& code);

private:
    static constexpr int kDecim = 24;   // 48 kHz -> 2 kHz
    static constexpr int kWin = 40;     // 20 ms
    static constexpr int kHop = 10;     // 5 ms
    static constexpr int kBins = 5, kBinHz = 50;
    static constexpr float kHopMs = 5.f;

    struct Event {
        bool mark;
        float dur;  // in 5 ms steps
    };

    void step(const float* mag);
    void push(bool mark, float dur);
    void decode(const Event& e);
    void endChar();
    void flush();
    float fitUnit(float* misfit) const;
    float wordGap(float unit) const;
    void emit(const char* s);

    // tone
    std::complex<float> osc_{1, 0}, rot_, acc_{0, 0};
    int accN_ = 0, hopN_ = 0, ringAt_ = 0;
    std::complex<float> ring_[kWin] = {};
    std::complex<float> tab_[kBins][kWin];
    float binPow_[kBins] = {};
    std::atomic<int> sel_{kBins / 2};
    // key
    float lo_ = 0, pk_ = 0, gapMean_ = 0;
    int warm_ = 0;
    bool mark_ = false, gapPushed_ = false, tone_ = false;
    float run_ = 0, gapBefore_ = 0, pendMark_ = 0;
    // timing
    std::deque<Event> q_, past_;
    std::deque<float> longGaps_;  // gaps between characters and words, in units
    float unit_ = 0;              // dot length in 5 ms steps, 0 = unknown
    float misfit_ = 0;
    bool garbled_ = false;        // the character being collected has elements of odd length
    std::string code_;
    bool spaced_ = true;          // the text ends with a space (or is empty)
    int sinceText_ = 0;           // 5 ms steps since the last character
    std::atomic<int> wpm_{0};

    std::mutex mtx_;
    std::string out_;
};
