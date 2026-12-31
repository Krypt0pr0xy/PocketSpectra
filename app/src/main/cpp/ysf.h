// SPDX-License-Identifier: GPL-2.0-or-later
// System Fusion (Yaesu YSF, amateur digital voice, C4FM) decoder: who transmits, and the voice
// frames for the codec. 4FSK 4800 Bd on the NFM discriminator at 48 kHz (10 samples per symbol),
// dibits 01 = +3, 00 = +1, 10 = -1, 11 = -3 (as DMR); the voice channels go to a callback in
// mbelib's layouts (speech synthesis is not part of this class).
//   - receive filter: root raised cosine of roll-off 0.2, the counterpart of the transmitter's,
//   - frame = 480 symbols (100 ms): sync D4 71 C9 63 4D (20 symbols), FICH (100), payload (360);
//     every frame has the sync, so each is found on its own; levels, offset and timing come
//     from the sync,
//   - FICH: 4 octets (FI frame type, CS, CM call mode, BN, BT, FN frame number, FT, Dev, MR, VoIP,
//     DT data type, SQL, SQ) + CRC -> 4 x Golay(24,12) -> rate 1/2 code of constraint length 5
//     (g1 = 1+D3+D4, g2 = 1+D+D2+D4) with 4 tail bits -> 100 dibits interleaved 20 x 5,
//   - data channel (DCH): octets XORed with the whitening sequence (PN9), CRC, the same code and
//     tail, dibits interleaved 20 x 9 (20 octets) or 20 x 5 (10 octets). The payload is five
//     blocks of 72 dibits; a header or terminator frame carries in each block 36 dibits of
//     DCH 1 (destination, source) and 36 of DCH 2 (downlink, uplink); a V/D mode 1 frame 36
//     dibits of DCH per block (frame 0: destination, source; 1: downlink, uplink; 2: Rem 1+2,
//     Rem 3+4); a V/D mode 2 frame 20 dibits of DCH per block (frame 0 destination, 1 source,
//     2 downlink, 3 uplink, 4 Rem 1+2, 5 Rem 3+4). Callsigns are 10 characters. So a
//     transmission joined after its header shows its callsigns within a second (late entry);
//     Voice FR and Data FR frames carry them only in header and terminator,
//   - CRC: CCITT 0x1021 from 0, inverted, high octet first, over the whitened octets,
//   - voice (VCH), five frames of 20 ms per 100 ms frame, bits high first in each dibit:
//     V/D mode 1: the 36 dibits after the DCH in each block are an AMBE+2 3600x2450 frame with its
//     FEC, laid out as in DMR (dibit k -> mbelib places rW/rX, rY/rZ, the same tables as DMR and
//     NXDN). V/D mode 2 ("DN"): the 52 dibits after the DCH, 104 bits interleaved 26 x 4 (bit
//     26 c + r sent at 4 r + c) and whitened with the DCH's sequence from its start; the first 81
//     are 27 bits sent three times (majority), then 22 bits and a spare: the 49 bits of AMBE+2
//     2450 without codec FEC. Voice FR ("VW"): all 72 dibits of a block, IMBE 7200x4400 with
//     its FEC (the P25 full rate codec): 144 bits interleaved as in MMDVMHost IMBE_INTERLEAVE,
//     in mbelib's frame rows 0..7 highest column first; the frame after the header with
//     FN 0 and FT 1 carries voice only in blocks 3 and 4 (the others: a third callsign block).
//     Header, terminator, Data FR and test frames carry no voice. Handed over is only the voice
//     of a frame whose FICH passed Golay and CRC; YSF has no encryption flag,
//   - shown is only what passed its CRC; a call starts with the first frame whose FICH passes
//     Golay and CRC and ends with the terminator or after 0.5 s without one.
// The position a radio may send in the following data frames is not read: its format is not
// in the published description, the open implementations call their reading a guess.
// Constants were checked against MMDVMHost (YSFDefines, YSFFICH, YSFPayload, YSFConvolution,
// Golay24128, CRC, AMBEFEC: sync, field layout, interleavers, whitening table, codes, CRC, the
// voice channels of the three modes) and dsd-fme (ysf.c: sync string, the voice channels and
// how they go to mbelib); all read as references, the code here is written for this app.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

class YsfDecoder {
public:
    struct Event {
        enum Kind { Start, Update, End } kind = Start;
        // Each event tells all that is known of the transmission by then.
        int dataType = -1;   // FICH DT: 0 V/D mode 1, 1 Data FR, 2 V/D mode 2, 3 Voice FR
        int callMode = -1;   // FICH CM: 0 group, 3 individual
        int squelch = 0;     // FICH SQ (DG-ID), 0 = none
        bool narrow = false; // FICH Dev: half deviation
        std::string dst, src, down, up;  // 10 characters, printable ASCII ("" = not received)
        std::string rem12, rem34;        // 10 characters each (radio IDs)
    };

    // One voice frame of 20 ms. kAmbe: V/D mode 1, mbelib's AMBE+2 frame (mbe_processAmbe3600x2450Frame)
    // in ambe; kAmbeData: V/D mode 2, the 49 bits for mbe_processAmbe2450Data in data, repaired = how
    // many of their 27 triples had a bit against the other two; kImbe: Voice FR, mbelib's IMBE frame
    // (mbe_processImbe7200x4400Frame) in imbe. first: the first of a transmission or of another
    // mode in it (the codec state starts anew). Called from feed().
    enum Codec { kAmbe, kAmbeData, kImbe };
    struct Voice {
        Codec codec = kAmbe;
        bool first = false;
        int repaired = 0;
        char ambe[4][24];
        char data[49];
        char imbe[8][23];
    };
    using VoiceSink = std::function<void(const Voice&)>;
    void setVoiceSink(VoiceSink s) { sink_ = std::move(s); }

    // clears sync and pending events; feed(): discriminator samples at 48 kHz
    void reset();
    void feed(const float* x, size_t n);
    // The receiver is tuned to hz now. Another channel (half the 12.5 kHz spacing or more from the
    // frequency this was last taken as a new channel at): a transmission being followed ends here
    // (Event::End), what the new channel carries is another one and gets nothing of it. A smaller
    // move is fine tuning: nothing changes. Not to be called during feed().
    void retuned(int64_t hz);
    static constexpr int kChannelHz = 12500;
    // events since the last call (thread-safe)
    std::vector<Event> poll();
    // frames with a valid FICH so far (the channel scan asks for it)
    int64_t syncs() const { return syncs_.load(std::memory_order_relaxed); }
    // DC of the discriminator at the last counted sync (AnalogRx: 1.0 = 10 kHz): how far the
    // carrier sits beside the tuned frequency (positive: above). 0 before the first.
    float syncDc() const { return syncDc_.load(std::memory_order_relaxed); }

    // shared with the host test
    static const int8_t kSync[20];                  // the sync as symbols +-1, +-3
    static void whitening(uint8_t* out, int n);     // n octets of the whitening sequence
    static uint32_t golay(uint32_t data12);         // -> 24-bit code word (data, 11 check bits, parity)
    static bool golayDecode(uint32_t code, uint32_t* data12);  // up to 3 bit errors corrected, 4 detected
    static uint16_t crc(const uint8_t* d, size_t n);
    // soft bits as sent (2 per dibit, > 0 = one): 200 of the FICH -> its 4 octets
    static bool decodeFich(const float* soft, uint8_t fich[4]);
    // 2 x dibits soft bits of a data channel (dibits = 180 or 100) -> 20 or 10 octets, de-whitened
    static bool decodeDch(const float* soft, int dibits, uint8_t* out);
    // soft bits of a voice channel as sent -> its frame: 36 dibits (V/D mode 1), 52 (V/D mode 2), 72 (Voice FR)
    static void vd1Voice(const float* soft, char ambe[4][24]);
    static int vd2Voice(const float* soft, char data[49]);  // returns the repaired triples
    static void frVoice(const float* soft, char imbe[8][23]);

private:
    float sampleAt(double pos) const;
    void checkSync(int64_t end);
    void processFrame(int64_t se, float dc, float level, float mu);
    void emit(Event::Kind k);

    std::vector<float> hist_, fir_;  // samples after the receive filter (ring); the filter
    float raw_[128];
    int64_t head_ = 0;  // samples since reset(), 64 bit: 32 would last 12 hours
    int64_t tunedHz_ = 0;  // receive thread: where the channel was last taken as new (retuned())
    float bestCorr_ = 0;
    int64_t bestEnd_ = -1;
    struct Pending { int64_t se; float dc, level, mu; };
    std::vector<Pending> pending_;
    bool inCall_ = false;
    int64_t lastFrame_ = 0;
    int lastCodec_ = -1;  // of the last voice frame handed over in this call (-1: none yet)
    VoiceSink sink_;
    Event call_;
    std::mutex mtx_;
    std::vector<Event> out_;
    // events wait here until poll(); at most 256 (nobody polling must not grow it without end)
    void pushOut(const Event& e) { if (out_.size() >= 256) out_.erase(out_.begin()); out_.push_back(e); }
    std::atomic<int64_t> syncs_{0};  // written by the receive thread, read by the JNI thread
    std::atomic<float> syncDc_{0};  // see syncDc()
};
