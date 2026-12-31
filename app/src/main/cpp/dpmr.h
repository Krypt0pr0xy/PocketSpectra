// SPDX-License-Identifier: GPL-2.0-or-later
// dPMR (ETSI TS 102 490/658, digital PMR446 and professional dPMR radios) decoder: 4FSK 2400 Bd
// on the NFM discriminator at 48 kHz (20 samples per symbol).
//   one voice frame pair (160 ms) after the 12-symbol sync FS2:
//     CCH 36 | 4 x TCH 36 | CC 12 | CCH 36 | 4 x TCH 36 symbols
//   header (before the first pair): FS1 24 | header information 60 | CC 12 | header information 60
//   end: FS3 12 | end data 36, where the next FS2 would be
//   CC: the channel code, 12 symbols of +-3, the same in every frame of a call
//   CCH (control channel): scrambled (9-bit LFSR, start all ones), 6x12 interleaved, 6 x
//     Hamming(12,8), 7-bit CRC; frame number 0..3, 12 bits of the called (0/1) or calling
//     (2/3) ID per frame; IDs are shown as 7 digits in base 11 ('*' = 10)
//   TCH: one AMBE+2 frame each, same interleave as DMR (handed to the voice callback)
// Layout follows dsd-fme (read as reference).
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

class DpmrDecoder {
public:
    struct Event {
        enum Kind { VoiceStart, Ids, VoiceEnd } kind;
        std::string called, calling;  // 7-digit IDs ("" = not yet known)
    };
    using VoiceSink = std::function<void(int slot, const char frame[4][24])>;

    // clears sync and pending events; feed(): discriminator samples at 48 kHz
    void reset();
    // Host test: go on as if this many samples had passed since reset() (sample positions are 64-bit:
    // a 32-bit count would wrap after 12 h 25 min at 48 kHz).
    void skipForTest(int64_t samples) { head_ += samples; }
    // The receiver is tuned to hz now. Another channel (half the 6.25 kHz spacing or more from the
    // frequency this was last taken as a new channel at): a call being received ends here
    // (VoiceEnd), nothing of it carries over. A smaller move is fine tuning: nothing changes.
    void retuned(int64_t hz);
    static constexpr int kChannelHz = 6250;
    void setVoiceSink(VoiceSink s) { sink_ = std::move(s); }
    void feed(const float* x, size_t n);
    // call events since the last call (thread-safe)
    std::vector<Event> poll();
    // frames that passed their checks (the channel scan asks for it)
    int64_t syncs() const { return syncs_.load(std::memory_order_relaxed); }
    // DC of the discriminator at the last counted sync (AnalogRx: 1.0 = 10 kHz): how far the
    // carrier sits beside the tuned frequency (positive: above). 0 before the first.
    float syncDc() const { return syncDc_.load(std::memory_order_relaxed); }
    // what the receive side saw, for the host tests (receive thread only)
    struct Stats { int64_t syncs = 0, headers = 0, crc = 0, ccOnly = 0, ends = 0; };
    const Stats& stats() const { return stats_; }

    // shared with the host test transmitter
    static const char* const kSyncFs1, * const kSyncFs2, * const kSyncFs3;
    static void hamming128(const uint8_t* d, uint8_t* p);
    static uint8_t crc7(const uint8_t* bits, int n);
    static void scramble(uint8_t* bits, int n);  // in place, LFSR 0x1FF
    static std::string idString(uint32_t id);

private:
    // a sync found: its last symbol's sample, level, DC and timing of the frame behind it
    struct Cand { int64_t se; float level, dc, mu, r; bool header, tracked; };
    float sampleAt(double pos) const;
    int dibitAt(int64_t sym) const;  // symbol index relative to the sync end
    int codeAt(int64_t sym) const;   // the 12 symbols of a channel code from symbol sym on, as signs
    static bool knownCode(int code);  // one of the channel codes of TS 102 490 (12 signs)
    float match(int64_t end, const char* p, int n, float* cov = nullptr) const;
    Cand measure(int64_t se, const char* p, int n, bool header, bool tracked) const;
    void queue(const Cand& c);
    void search(int64_t end);
    void track(int64_t end);
    void processFrame(const Cand& c);
    struct Voice;
    void startCall(const Voice* first, const Voice& v, int frames, int code, int64_t se);
    void readVoice(Voice& v) const;
    Voice voiceBack(int k);
    static bool differ(const Voice& a, const Voice& b);
    bool decodeCch(const uint8_t raw[72], int& frameNo, uint32_t& id12);
    void endCall();     // VoiceEnd, then the IDs are forgotten
    void forgetIds();
    struct Voice { char f[8][4][24]; };  // the 8 AMBE frames of a frame pair
    void play(const Voice& v);
    bool takeIds(const bool ok[2], const int fn[2], const uint32_t id[2]);
    int64_t firstAt_ = -1;  // sync end of a checked frame that may start a call (-1: none)
    Voice first_;           // its voice, handed out once the next frame confirms the call

    // moving average over kAvg samples in front of everything (see feed())
    static constexpr int kAvg = 16;
    std::vector<float> hist_;  // the discriminator after it
    float avg_[kAvg] = {};
    double avgSum_ = 0;
    int64_t tunedHz_ = 0;  // receive thread: where the channel was last taken as new (retuned())
    int64_t head_ = 0;  // samples since reset(); positions are 64-bit, the history is indexed with a mask
    float dc_ = 0, level_ = 1, mu_ = 0;
    int64_t syncEnd_ = 0;
    float bestCorr_ = 0, bestHdr_ = 0;
    int64_t bestEnd_ = -1, bestHdrEnd_ = -1;
    std::vector<Cand> pending_;
    // the sync expected next (sample of its last symbol, -1: none): the next frame of a call, the
    // frame that confirms a start, or the first frame after a header
    int64_t expect_ = -1;
    int startCode_ = -1;  // channel code a start is confirmed with (-1: no start pending)
    bool startHdr_ = false;  // that start began with a header
    float startR_ = 0;       // the header's sync correlation
    int64_t startAt_ = -1;   // where the frame that decides it must be (its sync's last sample)
    int callCode_ = -1;   // channel code of the running call
    float callLevel_ = 1, callDc_ = 0, callMu_ = 0;  // its level and DC (smoothed over its frames), timing
    Stats stats_;
    bool inCall_ = false;
    int64_t lastFrame_ = 0;
    uint32_t idPart_[4] = {0, 0, 0, 0};
    bool idOk_[4] = {false, false, false, false};
    // a part counts only once the same value came twice: one CRC-7 pass alone lets about 1 in
    // 128 damaged blocks through
    int64_t idCand_[4] = {-1, -1, -1, -1};
    std::string called_, calling_;
    VoiceSink sink_;
    std::mutex mtx_;
    std::vector<Event> out_;
    // events wait here until poll(); at most 256 (nobody polling must not grow it without end)
    void pushOut(const Event& e) { if (out_.size() >= 256) out_.erase(out_.begin()); out_.push_back(e); }
    std::atomic<int64_t> syncs_{0};  // written by the receive thread, read by the JNI thread
    std::atomic<float> syncDc_{0};  // see syncDc()
};
