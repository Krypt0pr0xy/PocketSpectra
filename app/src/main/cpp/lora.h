// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// LoRa receiver (chirp spread spectrum, Semtech SX126x/SX127x, SF7-SF12, explicit header): takes
// several radio settings (frequency, bandwidth, spreading factor) out of the stick's band at the
// same time and hands out the packets as bytes. What is in them (Meshtastic, MeshCore, ...) is for
// the app; the sync word, which tells the networks apart, comes with each packet.
//
//   1. one stream per frequency and bandwidth: mix, low-pass, decimate to 2 samples per chip,
//   2. per spreading factor a hunter: every symbol length the stream is multiplied with the
//      conjugate chirp and transformed; an unmodulated chirp (the preamble) is a line that stays at
//      the same place, so the spectra of the last kHunt windows are added and the highest line is
//      compared with the mean,
//   3. from the line's place the windows are laid on the symbols (up to the frequency error); the
//      two down chirps after the sync word have the line at twice the frequency error, which
//      separates time and frequency. Both are then refined on the preamble and the down chirps,
//   4. the symbols: frequency error removed, low-pass of the bandwidth with the fraction of a sample
//      (a windowed sinc) at one sample per chip, de-chirped, transformed. Transmitter clock and
//      carrier come from one crystal, so the symbol clock follows from the frequency error; the rest
//      is tracked on the lines,
//   5. bits as log-likelihood ratios, de-interleaved, each code word the best of the 16 (Hamming),
//      header with its checksum, whitening, CRC.
// Interleaver, code words, header checksum, whitening and CRC are as gr-lora_sdr (J. Tapparel,
// GPL-3.0-or-later) describes them (facts of the format, own code) and checked with recordings of a
// real transmitter (rpp0/gr-lora-samples).
#include "common.h"
#include "dsp.h"
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class LoraRx : public SampleSink {
public:
    static constexpr int kInputRate = 2000000;   // stick rate
    static constexpr int kOs = 2;                // samples per chip after the decimation
    static constexpr int kMinSf = 7, kMaxSf = 12;
    static constexpr double kUsedHalfHz = 900000;  // a channel must lie within this of the stick centre
    static constexpr size_t kMaxQueue = 500;     // packets not fetched yet

    struct Setting {
        int64_t hz = 0;
        int bw = 0;                              // 62500, 125000, 250000 or 500000
        int sf = 0;
        bool operator==(const Setting& o) const { return hz == o.hz && bw == o.bw && sf == o.sf; }
    };
    struct Packet {
        Setting set;
        int cr = 0;                              // 1..4: 4/5 .. 4/8
        int sync = 0;                            // sync word, e.g. 0x2B
        int crc = 0;                             // 1 right, 0 wrong, -1 none sent
        float snrDb = 0;                         // in the bandwidth
        float offsetHz = 0;                      // frequency error
        long long at = 0;                        // input sample of the first payload symbol
        std::vector<uint8_t> data;
    };
    struct Stats {
        long long preambles = 0;                 // frames begun: right header, or a wrong one with clear symbols (noise alone is none)
        long long headers = 0;                   // of them with a right header
        long long good = 0, bad = 0;             // packets with a right / wrong CRC (none sent: good)
    };

    LoraRx();
    ~LoraRx() override;
    LoraRx(const LoraRx&) = delete;
    LoraRx& operator=(const LoraRx&) = delete;
    // What to receive; takes effect with the next samples. Settings the receiver cannot do are left out.
    void configure(const std::vector<Setting>& s);
    static bool possible(const Setting& s);
    // The settings as the app sends them: "hz,bw,sf;hz,bw,sf"
    static std::vector<Setting> parse(const std::string& s);
    std::vector<int64_t> channels() const;       // their frequencies
    int widest() const;                          // their largest bandwidth
    // the stick centre the samples are taken at (Engine::setHwFrequency)
    void setCenter(int64_t hz) { center_.store(hz); }
    void onSamples(const uint8_t* cu8, size_t nBytes) override;
    void process(const cf* x, size_t n);         // complex samples at kInputRate around the centre
    void reset();
    std::vector<Packet> take();                  // the packets since the last call
    Stats stats() const;
    // For the app: "preambles|headers|good|bad|notes"
    // (notes: what became of clear preambles that gave no packet, for the log), then per packet
    // "hz|bw|sf|cr|sync|crc|SNR dB|offset Hz|hex"; fields separated by 0x1F, records by 0x1E
    std::string poll();

    // test: one data symbol block (codeword LLRs) without the radio part
    static uint16_t crc16(const uint8_t* d, size_t n);
    static int headerCheck(int n0, int n1, int n2);
    static const uint8_t* whitening();           // 255 bytes

private:
    struct Fft;
    struct Demod;
    struct Stream;
    void rebuild();
    Fft& fft(int n);

    void note(const Setting& s, long long at, const char* what);
    std::string notes_;                          // since the last poll, at most kMaxNotes characters
    static constexpr size_t kMaxNotes = 1500;
    mutable std::mutex mtx_;                     // want_, dirty_, queue_, st_, notes_
    std::vector<Setting> want_;
    bool dirty_ = true;
    std::deque<Packet> queue_;
    Stats st_;
    std::atomic<int64_t> center_{0};
    int64_t built_ = -1;                         // the centre the streams were built for
    std::atomic<bool> resetReq_{false};
    std::vector<std::unique_ptr<Stream>> streams_;
    std::map<int, std::unique_ptr<Fft>> ffts_;
    std::vector<cf> conv_;
    long long n_ = 0;                            // input samples since the reset
};
