// SPDX-License-Identifier: GPL-2.0-or-later
// M17 (open amateur radio digital voice, M17 Protocol Specification 2.1, spec.m17project.org)
// decoder: 4FSK 4800 Bd on the NFM discriminator at 48 kHz (10 samples per symbol).
//   - receive filter: root raised cosine of roll-off 0.5 over +-4 symbols (81 taps, as the
//     specification recommends), the counterpart of the transmitter's,
//   - frames of 192 symbols (40 ms): 8-symbol sync burst + 184 payload symbols; sync bursts LSF
//     0x55F7, stream 0xFF5D, packet 0x75FF (BERT 0xDF55 is not read), end of transmission
//     0x555D repeated. The sync gives symbol timing, DC offset and level; a decision-directed fit
//     over the whole frame refines DC and level before the symbols are turned into soft bits,
//   - payload: randomizer (46-byte sequence), quadratic permutation interleaver
//     (45x + 92x^2 mod 368), convolutional code K=5 rate 1/2 (G1 = 1 + D^3 + D^4,
//     G2 = 1 + D + D^2 + D^4) punctured by P1 (LSF, 46 of 61) or P2 (stream, 11 of 12), decoded
//     by a soft-decision Viterbi,
//   - LSF: destination and source (base-40 callsigns, broadcast, '#' names), TYPE, META, CRC-16
//     (polynomial 0x5935, start 0xFFFF). Only an LSF whose CRC fits is used,
//   - stream frames: LICH (a sixth of the LSF and its counter, 4 x Golay(24,12)) + frame number
//     and 128 bits of payload. A receiver that joins late collects the six LICH chunks; the
//     callsigns come once they make an LSF whose CRC fits (6 to 11 frames). Golay words that
//     need more than 3 corrections are not used,
//   - a stream found without its LSF counts only when its frame is clean (LICH words with at
//     most 3 bit corrections together, few corrections by the Viterbi) or when the next frame
//     continues its frame number and LICH counter; noise must not start calls,
//   - META: text (up to four 13-byte blocks), GNSS position, extended callsign data (originator
//     and reflector of a repeated stream). Encrypted streams (TYPE encryption != none) are
//     marked and their payload is not handed out,
//   - voice: Codec 2 3200 (two 8-byte frames per stream frame) or 1600 (one 8-byte frame, the
//     other 8 bytes are data) handed to a callback (speech synthesis with codec2 in the app);
//     the frames after the voice of a signed stream (authentication, signature) are not,
//   - packet mode: the LSF is read (who sends to whom), the packet frames are not,
//   - polarity: the inverted signal turns LSF into stream sync and packet into BERT sync; each
//     candidate is tried both ways and a transmission is followed with the polarity it started
//     with (the specification fixes the polarity, some transmitters get it wrong).
// Written from the specification; constants checked against libm17 (test vectors in tests/m17).
#pragma once
#include <cstddef>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

class M17Decoder {
public:
    // All that is known of a transmission; each event repeats it (fields not received are empty).
    struct Event {
        enum Kind { Start, Update, End } kind = Start;
        bool lsf = false;           // an LSF with a valid CRC was received (else only sync and LICH so far)
        bool packet = false;        // packet mode (LSF only, the packet is not read)
        std::string src, dst;       // decoded addresses ("" = not yet known)
        int dataType = -1;          // stream: 1 data, 2 voice (Codec 2 3200), 3 voice + data (1600)
        int can = -1;               // channel access number 0..15
        bool encrypted = false;     // TYPE encryption type != none: no voice handed out
        bool isSigned = false;      // signed stream
        std::string text;           // META text message once complete (UTF-8 as sent)
        bool position = false;      // META GNSS with valid latitude/longitude
        double latitude = 0, longitude = 0;
        std::string originator, reflector;  // META extended callsign data
        bool inverted = false;      // received with inverted polarity
    };
    // payload: 16 bytes of a voice frame (codec = 3200: two Codec 2 frames, 1600: one Codec 2
    // frame + 8 bytes data); codec 0 = a frame of the voice stream was lost (payload null).
    // first: the first voice frame of a transmission (start the codec afresh).
    using VoiceSink = std::function<void(int codec, const uint8_t* payload, bool first)>;

    M17Decoder();
    void reset();
    // The receiver is tuned to hz now. Another channel (half the 12.5 kHz spacing or more from the
    // frequency this was last taken as a new channel at): a transmission being followed ends here
    // (Event::End), what the new channel carries is another one and gets nothing of it. A smaller
    // move is fine tuning: nothing changes. Not to be called during feed().
    void retuned(int64_t hz);
    static constexpr int kChannelHz = 12500;
    void setVoiceSink(VoiceSink s) { sink_ = std::move(s); }
    void setPolarityAuto(bool on) { autoPolarity_ = on; }  // default on (host test switches it)
    // discriminator samples at 48 kHz
    void feed(const float* x, size_t n);
    std::vector<Event> poll();
    // frames that passed their checks (LSF with CRC, stream frames of a followed transmission)
    int64_t syncs() const { return syncs_.load(std::memory_order_relaxed); }
    // DC of the discriminator at the last counted sync (AnalogRx: 1.0 = 10 kHz): how far the
    // carrier sits beside the tuned frequency (positive: above). 0 before the first.
    float syncDc() const { return syncDc_.load(std::memory_order_relaxed); }

    // What became of one frame: for the host test and the replay tool, called from feed().
    struct Trace {
        enum Kind { Lsf, Stream, StreamLost, Eot, Packet } kind;
        int64_t syncEnd;       // sample of the last sync symbol (filtered signal, counted from reset())
        bool inverted = false;
        bool crcOk = false;    // Lsf, Packet: CRC of the LSF
        int fn = -1;           // Stream: frame number as received (bit 15 = last frame)
        int lichCnt = -1;      // Stream: LICH counter (-1: a Golay word not decodable)
        int golayFixed = -1;   // Stream: bits corrected in the four LICH words
        int convFixed = -1;    // bits the Viterbi decided against the received hard bits
        bool accepted = false; // Stream: taken as a frame of the transmission
        uint8_t data[30] = {}; // Lsf: the 30 bytes; Stream: payload in 0..15
    };
    void setTrace(std::function<void(const Trace&)> t) { trace_ = std::move(t); }

    // ---- shared with the host test (vectors from the specification and libm17)
    static constexpr int kSps = 10;
    static constexpr uint16_t kSyncLsf = 0x55F7, kSyncStream = 0xFF5D, kSyncPacket = 0x75FF, kSyncBert = 0xDF55, kEot = 0x555D;
    static uint16_t crc16(const uint8_t* d, size_t n);
    // 6 bytes (big endian) -> text: callsign, "@ALL" (broadcast), "#NAME", "" (0, reserved), hex for the rest
    static std::string callsign(const uint8_t a[6]);
    static uint32_t golayEncode(uint16_t data12);  // data in bits 23..12, check bits 11..0
    static int golayDecode(uint32_t rx24, uint16_t* data12);  // bits corrected (<= 3), -1 = none within 3
    static int interleave(int i);  // position of type 3 bit i among the 368 type 4 bits
    static const uint8_t kRandomizer[46];

private:
    struct Pending {
        int64_t se;       // last sync symbol (integer sample)
        float mu;         // fraction
        float dc, level;  // DC and the level of +3
        bool lsfLike;     // as received the LSF sync (else the stream sync, its inverse)
        bool locked;      // the expected frame of a followed transmission
    };
    float h(int64_t i) const { return hist_[(size_t)(i & (kHist - 1))]; }
    float at(double pos) const;
    float corr(int64_t end, uint16_t sync) const;  // Pearson correlation of the 8 symbols ending at `end`
    bool fit(int64_t se, float mu, uint16_t sync, float* dc, float* level) const;
    void candidate(int64_t end);
    bool preamble(const Pending& p) const;
    void process(const Pending& p);
    void symbols(const Pending& p, float v[184]) const;
    bool tryLsf(const float v[184], const Pending& p, bool inv);
    int tryStream(const float v[184], const Pending& p, bool inv, Trace& t);  // 0 reject, 1 weak, 2 strong
    void lost(int64_t se);
    void startCall(bool tell = true);
    void endCall();
    void haveLsf(const uint8_t lsf[30]);
    void emit(Event::Kind k);

    static constexpr long kHist = 8192;
    std::vector<float> fir_, raw_, hist_;
    int64_t head_ = 0;  // samples since reset() (64 bits: 32-bit ABIs too)
    int64_t tunedHz_ = 0;  // receive thread: where the channel was last taken as new (retuned())
    std::vector<Pending> pending_;
    // sync search
    float bestCorr_ = 0;
    int64_t bestEnd_ = -1;
    bool bestPos_ = true;
    // the transmission being followed
    bool locked_ = false, probation_ = false, inv_ = false;
    int64_t nextSe_ = 0;    // expected last sync symbol of the next frame
    float nextMu_ = 0, dc_ = 0, level_ = 1;
    int misses_ = 0, expFn_ = -1, lastCnt_ = -1;
    bool voiceStarted_ = false;
    bool inCall_ = false;
    Event call_;
    uint16_t type_ = 0;
    bool haveType_ = false;
    uint8_t lich_[6][5] = {};
    unsigned lichMask_ = 0;
    uint8_t lastLsf_[30] = {};
    uint8_t text_[4][13] = {};
    unsigned textHave_ = 0, textNeed_ = 0;
    bool autoPolarity_ = true;
    VoiceSink sink_;
    std::function<void(const Trace&)> trace_;
    std::mutex mtx_;
    std::vector<Event> out_;
    std::atomic<int64_t> syncs_{0};  // written by the receive thread, read by the JNI thread
    std::atomic<float> syncDc_{0};  // see syncDc()
};
