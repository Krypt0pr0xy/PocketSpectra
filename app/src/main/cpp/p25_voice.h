// SPDX-License-Identifier: GPL-2.0-or-later
// P25 (APCO Project 25) phase 1 voice: who talks to whom, and the voice frames for the codec. C4FM,
// 4800 Bd on the NFM discriminator at 48 kHz (10 samples per symbol), dibits 01 = +3, 00 = +1,
// 10 = -1, 11 = -3. The network display (p25.h) is a decoder of its own and does not use this one.
//   - receive filter: the mean over one symbol, the counterpart of the transmitter's (raised cosine
//     of roll-off 0.2 times 1/sinc). A linear simulcast signal (CQPSK) gives the same phase steps,
//   - frame sync 5575F5FF77FF (24 symbols), a status symbol after every 35 dibits from there, then
//     the NID (P25Decoder::nidDecode): network access code and what the data unit is,
//   - header HDU: 36 words Golay(18,6), RS(36,20) over GF(64): message indicator, manufacturer,
//     algorithm, key, talk group,
//   - voice LDU1 and LDU2 in turn, 180 ms each: nine IMBE 7200x4400 frames of 144 bits (interleaver
//     and layout as System Fusion's Voice FR: YsfDecoder::frVoice), between them 24 words
//     Hamming(10,6): in LDU1 the link control, RS(24,12): talk group or called unit and caller; in
//     LDU2 the encryption sync, RS(24,16): message indicator, algorithm, key,
//   - TDULC: the link control again in 12 words Golay(24,12); TDU: nothing. Both end the call,
//   - a voice frame is handed over as soon as it is received. An LDU whose sync or NID is lost in a
//     fade is read where it must be, at most kCoast in a row and only if the sync there is not noise,
//   - encrypted speech (algorithm other than 80) is only noise without its key and is not handed
//     over; a call joined late is silent until its first encryption sync (at most 360 ms).
// Link control formats read: 00 group call and 03 unit to unit call of the standard (manufacturer
// 0 or 1); every other one is skipped.
// Constants: TIA-102.BAAA-A (frame layout, codes, generator matrices, interleaver), checked in
// tests/p25voice against the test patterns printed in TIA-102.CAAA-E; link control fields:
// TIA-102.AABF-A, service options: TIA-102.AABC-B.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

class P25VoiceDecoder {
public:
    struct Event {
        enum Kind { Start, Update, End } kind = Start;
        // Each event tells all that is known of the call by then.
        int nac = 0;
        bool group = true;       // group call; false: unit to unit
        uint32_t dst = 0, src = 0;  // talk group or called unit, caller (0 = not received)
        bool emergency = false;
        bool encrypted = false;
        int algorithm = -1, key = 0;  // -1: not received yet; 0x80 = clear
    };
    // one voice frame of 20 ms in mbelib's layout (mbe_processImbe7200x4400Frame); first: the first of
    // a call (the codec state starts anew). Called from feed().
    using VoiceSink = std::function<void(const char imbe[8][23], bool first)>;
    void setVoiceSink(VoiceSink s) { sink_ = std::move(s); }

    void reset();
    void feed(const float* x, size_t n);  // discriminator samples at 48 kHz
    // as YsfDecoder::retuned: another channel ends the call, fine tuning changes nothing
    void retuned(int64_t hz);
    static constexpr int kChannelHz = 12500;
    std::vector<Event> poll();  // events since the last call (thread-safe)
    // headers and voice data units with a valid NID so far (not a control channel's)
    int64_t syncs() const { return syncs_.load(std::memory_order_relaxed); }
    // DC of the discriminator at the last of them (1.0 = 10 kHz)
    float syncDc() const { return syncDc_.load(std::memory_order_relaxed); }

    // shared with the host test
    // k information and r check symbols of GF(64), the first sent first; corrects up to r / 2 in place,
    // returns how many, -1 if more
    static int rsDecode(uint8_t* c, int n, int r);
    static int hamming10(int w);    // -> 6 bits, -1 two errors seen
    static int golay18(uint32_t w); // -> 6 bits (up to 3 errors), -1 more
    static constexpr int kCoast = 2;

private:
    struct Frame { int64_t se; float dc, unit, mu; };
    float value(const Frame& f, int dibit) const;  // symbol of the frame (0 = first of the sync), 1 = one level
    int bits(const Frame& f, int p, int n) const;  // bits from p without the status symbols
    void checkSync(int64_t end);
    void nid(const Frame& f);
    void begin(const Frame& f, int duid);
    void step();
    void voice(int i);
    void linkControl(const uint8_t* hex);
    void crypt(int alg, int key);
    void emit(Event::Kind k);
    void endCall();
    bool same(const Event& a, const Event& b) const;

    std::vector<float> hist_;   // mean over the last symbol (ring)
    float raw_[16] = {};
    double sum_ = 0;
    int64_t head_ = 0, tunedHz_ = 0;
    float bestCorr_ = 0;
    int64_t bestEnd_ = -1;
    std::vector<Frame> pending_;  // syncs waiting for their NID
    bool on_ = false;             // a data unit is being received: cur_, its kind and the next part
    Frame cur_{};
    int duid_ = 0, part_ = 0, next_ = 0;
    int64_t expect_ = -1;         // end of the sync the next LDU must have
    Frame last_{};
    int coast_ = 0;
    bool inCall_ = false, spoke_ = false;
    int64_t lastFrame_ = 0;
    Event call_, told_;
    VoiceSink sink_;
    std::mutex mtx_;
    std::vector<Event> out_;
    std::atomic<int64_t> syncs_{0};
    std::atomic<float> syncDc_{0};
};
