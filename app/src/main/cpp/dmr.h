// SPDX-License-Identifier: GPL-2.0-or-later
// DMR (ETSI TS 102 361, digital radio used by amateur repeaters and professional users) decoder:
// 4FSK 4800 Bd on the NFM discriminator at 48 kHz (10 samples per symbol).
//   - finds the 24-symbol sync words (repeater BS, handheld MS, direct mode TS1/TS2; voice and
//     data), symbol timing and the +-3/+-1 levels come from the sync itself,
//   - burst = 132 symbols: 54 payload | 24 sync or embedded signalling | 54 payload; bursts of
//     the same time slot follow every 60 ms (288 symbols), voice superframes A-F where only A
//     carries a sync, so B-F are taken at the expected time, in the slot and with the levels
//     and timing of their burst A,
//   - time slot: from the sync word in TDMA direct mode, from the CACH before the burst for a
//     repeater, from the 60 ms rhythm for handhelds (no CACH there),
//   - voice burst: 3 AMBE+2 frames of 72 bits, de-interleaved into the 4x24 layout of mbelib
//     (tables rW/rX/rY/rZ as in DSD); the frames are handed to a callback (speech synthesis
//     with mbelib in the app),
//   - data burst: slot type (colour code, data type) with Golay(20,8) correction and BPTC(196,96)
//     with Hamming(15,11)/(13,9) correction; Voice LC header / terminator give talk group (or
//     target) and source ID. A header or terminator counts only if the slot type is within
//     three bit errors of a code word, the BPTC block is a code word after correction and the
//     Reed-Solomon (12,9) checksum of the LC fits.
// Tables and code layout follow the DSD/dsd-fme sources (read as reference); the Golay and
// Reed-Solomon parts are written from ETSI TS 102 361-1 annex B.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#define DMR_DECODER_TRACE 1  // DmrDecoder::setTrace exists (dmr_file also builds against older decoders)

class DmrDecoder {
public:
    struct Event {
        enum Kind { VoiceStart, VoiceEnd, Header } kind;
        int slot = 0;          // 1 or 2 (0 = unknown)
        int colorCode = -1;
        uint32_t src = 0, dst = 0;
        bool group = true;     // group call (FLCO 0) or private call (FLCO 3)
    };
    using VoiceSink = std::function<void(int slot, const char frame[4][24])>;

    // clears sync, slots and pending events
    void reset();
    void setVoiceSink(VoiceSink s) { sink_ = std::move(s); }
    // discriminator samples at 48 kHz
    void feed(const float* x, size_t n);
    // header/voice/end events since the last call (thread-safe)
    std::vector<Event> poll();
    long syncs() const { return syncs_; }

    // What became of one burst: for host tools that replay recordings (tests/dmr/dmr_file.cpp);
    // the app does not use it. Called from feed().
    struct Burst {
        enum Result { Voice, Lc, OtherData, SlotTypeBad, BptcBad, RsBad } result;
        long syncEnd;   // sample (48 kHz, counted from reset()) after the sync field of the burst
        int sync;       // index into kSync, -1 = voice burst B-F taken at its expected time
        int origin;     // sync of the burst that started the superframe (= sync if that is >= 0)
        int slot;
        int colorCode = -1, dataType = -1;  // data bursts with a readable slot type
        int flco = -1, fid = -1;            // result Lc: the Full LC
        uint32_t src = 0, dst = 0;
    };
    void setTrace(std::function<void(const Burst&)> t) { trace_ = std::move(t); }

    // shared with the host test transmitter
    static const char* const kSync[8];  // sync words as dibit strings ('1' = +3, '3' = -3)
    using Signs = std::array<std::array<float, 24>, 8>;
    static const Signs kSign;
    static const int rW[36], rX[36], rY[36], rZ[36];
    static void hamming1511(const uint8_t* d, uint8_t* p);  // 11 data -> 4 parity
    static void hamming139(const uint8_t* d, uint8_t* p);   // 9 data -> 4 parity
    static bool bptcDecode(const uint8_t in[196], uint8_t out[96]);  // false = not a code word after correction
    static const int kCachInterleave[24];
    static void hamming74(const uint8_t* d, uint8_t* p);    // 4 data -> 3 parity (CACH TACT)

private:
    float sampleAt(long pos) const;
    int dibitAt(long pos) const;
    void checkSync(long end);
    struct Pending {
        long due, syncEnd;
        int type;            // index into kSync, -1 = voice burst B-F taken at its expected time
        bool voice;
        int slot;            // B-F: slot of their burst A
        int origin;          // sync type of the burst that started the superframe (= type for a sync)
        float dc, level, mu; // from that sync; mu: fractional timing (samples)
    };
    void processBurst(const Pending& q);
    void voiceBurst(long syncEnd, int slot);
    int slotOf(long syncEnd, int type);
    int cachSlot(long syncEnd, bool* clean) const;  // 1/2 from the TC bit of the CACH before the burst

    std::vector<float> hist_;
    long head_ = 0;
    float dc_ = 0, level_ = 1, mu_ = 0;  // of the burst being read (Pending)
    float corrAt(long end, int type) const;
    bool invert_ = false;
    float bestCorr_ = 0;
    long bestEnd_ = -1;
    int bestType_ = -1;
    std::vector<Pending> pending_;
    long slotRef_[2] = {-1, -1};  // a burst position of slot 1: repeater / handheld timing
    int voiceLeft_[3] = {0, 0, 0};  // remaining B-F bursts per slot
    bool inCall_[3] = {false, false, false};
    long lastVoice_[3] = {0, 0, 0};
    VoiceSink sink_;
    std::function<void(const Burst&)> trace_;
    std::mutex mtx_;
    std::vector<Event> out_;
    long syncs_ = 0;
};
