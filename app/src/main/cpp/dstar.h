// SPDX-License-Identifier: GPL-2.0-or-later
// D-STAR (JARL, amateur digital voice) decoder: who transmits, and the voice frames for the codec.
// GMSK 4800 bit/s on the NFM discriminator at 48 kHz (10 samples per bit). The AMBE voice bits
// go to a callback in mbelib's layout (speech synthesis is not part of this class).
//   - a transmission starts with bit sync (1010..., 64 bits and more; the last 17 are searched
//     together with the frame sync), the 15-bit frame sync 111011001010000 and
//     the radio header: 41 octets (3 flags, RPT2, RPT1, UR, MY of 8 characters, 4 characters of
//     MY suffix, CRC) + 2 tail bits through a rate 1/2 code of constraint length 3 (g1 = 1+D+D2
//     sent first, g0 = 1+D2), 660 bits interleaved (bit i of the coded stream at 24 m + k is
//     sent in the order k = 0..23, m = 0..) and scrambled (x7 + x4 + 1, register all ones);
//     octets go out low bit first. CRC: CCITT, reflected (0x8408), start 0xFFFF, inverted, low
//     octet first. Read with a soft-decision Viterbi decoder; shown only when the CRC fits,
//   - then frames of 96 bits (20 ms): 72 voice bits and 24 data bits. Every 21st frame the data
//     bits are the data sync 1010101010 1101000 1101000; timing, level and offset are measured
//     again on it (found there with up to 3 wrong bits). Tuned in after the header (late
//     entry), the decoder locks on that sync and tells of a call after the second one or a
//     header in the slow data,
//   - slow data: the data bits of the 20 frames between two syncs, each octet triple XORed with
//     70 4F 93, two triples make a block: type and count in the first octet, 5 octets of data.
//     4x text (4 x 5 characters, x = 0..3), 5x the radio header again (41 octets, same CRC),
//     3x GPS text: NMEA sentences ($GPGGA / $GPRMC, XOR checksum) and the D-PRS line
//     ("$$CRCxxxx," + an APRS packet, CRC as above over the packet and its CR; of its position
//     formats the uncompressed one is read). 66 is filler,
//   - voice: the 72 bits of a frame are AMBE 3600x2400: three words of 24 bits (A, B, C) whose
//     bits are sent in turn, each word alternating between its first and second half (place p in
//     the frame as MMDVMHost counts it: p mod 6 = 0/1 A, 2/3 B, 4/5 C; bit p/6 of the first half
//     for even p, of the second for odd p), octets low bit first. A is Golay(24,12) (C0), B Golay(24,12) scrambled with a sequence seeded by A's data
//     (C1, mbelib removes it), C the rest. In mbelib's frame A, the first 23 bits of B, then B's
//     parity bit and C follow each other in rows 0..3, highest column first (mbelib reads no
//     bit of B's parity). A frame is handed over at its end once the transmission counts (header
//     with a correct CRC, or two data syncs), unless the header marks data (flag 1 bit 7) or the
//     slow data block the frame belongs to is fast data (types 0x80-0x9C: the voice bits then
//     carry data, Icom "DV fast data"),
//   - end: the pattern 32 x 10 + 000100110101111 + 0, or two data syncs missing in a row,
//   - polarity: the references agree on "1 = lower frequency"; both polarities are accepted
//     since the specification itself was not at hand.
// Constants were checked against MMDVM (DStarRX/DStarTX/DStarDefines: sync words, interleave
// and scramble tables, code, CRC), MMDVMHost (DStarSlowData, DStarDefines: slow data types,
// scrambler octets, header offsets, fast data types; AMBEFEC: the A/B/C places of the voice
// bits), dsd and dsd-fme (dstar_const.h dW/dX: the same places in mbelib's frame; sync strings),
// ircDDBGateway (APRSCollector: GPS lines, D-PRS CRC); all read as references, the code here is
// written for this app.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

class DstarDecoder {
public:
    struct Event {
        enum Kind { Start, Update, End } kind = Start;
        // Each event tells all that is known of the transmission by then.
        bool header = false;           // the callsign fields are there (CRC verified)
        uint8_t flag[3] = {0, 0, 0};
        std::string my, suffix, ur, rpt1, rpt2;  // 8 / 4 / 8 / 8 / 8 characters, printable ASCII
        std::string text;              // the 20-character message ("" = none); the protocol has no checksum for it
        bool position = false;         // from a GPS line with a correct checksum
        double latitude = 0, longitude = 0;  // degrees, north and east positive
    };

    // One voice frame of 20 ms in mbelib's layout (mbe_processAmbe3600x2400Frame); first: the first of
    // a transmission (the codec state starts anew). Called from feed().
    using VoiceSink = std::function<void(const char frame[4][24], bool first)>;
    void setVoiceSink(VoiceSink s) { sink_ = std::move(s); }

    // clears sync and pending events; feed(): discriminator samples at 48 kHz
    void reset();
    void feed(const float* x, size_t n);
    // The receiver is tuned to hz now. Another channel (half the 12.5 kHz spacing the app uses for
    // D-STAR or more from the frequency this was last taken as a new channel at): a transmission
    // being followed ends here (Event::End), what the new channel carries is another one and gets
    // nothing of it. A smaller move is fine tuning: nothing changes. Not to be called during feed().
    void retuned(int64_t hz);
    static constexpr int kChannelHz = 12500;
    // events since the last call (thread-safe)
    std::vector<Event> poll();
    // Frame and data syncs found so far (the channel scan asks for it). The sync that starts
    // the reading counts once a header with a correct CRC or the next data sync confirms it.
    int64_t syncs() const { return syncs_.load(std::memory_order_relaxed); }
    // DC of the discriminator at the last counted sync (AnalogRx: 1.0 = 10 kHz): how far the
    // carrier sits beside the tuned frequency (positive: above). 0 before the first.
    float syncDc() const { return syncDc_.load(std::memory_order_relaxed); }

    // shared with the host test
    static constexpr uint32_t kFrameSync = 0x557650;        // 24 bits in the order sent: end of the bit sync + frame sync
    static constexpr uint32_t kFrameSync32 = 0x55557650;    // the same with 8 more bits of the bit sync: what is searched
    static constexpr uint32_t kDataSync = 0xAAB468;         // 24 bits in the order sent
    static constexpr uint64_t kEndSync = 0xAAAAAAAA135EULL; // 48 bits in the order sent
    static const uint8_t kSlowScramble[3];
    static void scrambler(uint8_t* seq, int n);             // the header's scrambling sequence, one bit per entry
    static int interleave(int i);                           // bit i as sent -> its place in the coded stream
    static uint16_t crc(const uint8_t* d, size_t n);
    // 660 header bits as sent (soft: > 0 = one) -> 41 octets; false when the CRC does not fit
    static bool decodeHeader(const float* soft, uint8_t out[41]);
    // one line of GPS slow data without its line end -> position; false: not a position or checksum wrong
    static bool gpsLine(const std::string& line, double* lat, double* lon);
    // the 72 voice bits of a frame as sent (one per entry) -> mbelib's frame
    static void voiceFrame(const uint8_t bits[72], char frame[4][24]);
    // slow data types whose blocks make the voice bits data (fast data)
    static bool fastData(uint8_t type) { return (type & 0xE0) == 0x80 && type <= 0x9C; }

private:
    float sampleAt(double pos) const;
    void checkSync(int64_t end);
    bool measure(int64_t se, uint32_t word, int n, float pol, float* dc, float* level, float* mu, float* rms) const;
    void takeBit();
    void voiceBit(int bit);
    void syncFrame();
    void slowData(const uint8_t b[3]);
    void block(const uint8_t b[6]);
    bool setHeader(const uint8_t h[41]);
    void emit(Event::Kind k);
    void endCall();

    std::vector<float> hist_, fir_;  // samples after the receive filter (ring); the filter
    float raw_[64];
    int64_t head_ = 0;  // samples since reset(), 64 bit: 32 would last 12 hours
    int64_t tunedHz_ = 0;  // receive thread: where the channel was last taken as new (retuned())
    enum State { Idle, Header, Voice } state_ = Idle;
    float bestCorr_ = 0, bestPol_ = 1;
    int64_t bestEnd_ = -1;
    uint32_t bestWord_ = 0;
    float dc_ = 0, level_ = 1, pol_ = 1;
    double nextBit_ = 0, step_ = 10, lastSync_ = 0;
    std::vector<float> soft_;
    int frame_ = 0, fbit_ = 0, misses_ = 0, goodSyncs_ = 0, unconfirmed_ = 0;
    uint32_t data_ = 0;
    uint64_t endReg_ = 0;
    bool started_ = false, half_ = false;
    uint8_t vbits_[72];
    bool fast_ = false, voiceFirst_ = true;  // the current slow data block is fast data; no frame handed over yet
    VoiceSink sink_;
    uint8_t blk_[6], hdr_[41], textBuf_[20];
    int hdrLen_ = 0;
    unsigned textHave_ = 0;
    std::string gps_;
    bool plausible(bool crcLine, double la, double lo);
    bool nmeaHave_ = false;  // an NMEA position of this transmission waits for a second sentence
    double nmeaLat_ = 0, nmeaLon_ = 0;
    // An NMEA position of a callsign (from a header with a correct CRC) that waits for a second
    // sentence, also from a later transmission: radios that send one sentence per over. At most
    // kPendMax callsigns, each kept for kPendAge.
    struct PendingFix { std::string my; double lat = 0, lon = 0; int64_t at = 0; };
    std::vector<PendingFix> pend_;
    static constexpr size_t kPendMax = 16;
    static constexpr int64_t kPendAge = 5LL * 60 * 48000;  // 5 minutes of samples
    Event call_;
    std::mutex mtx_;
    std::vector<Event> out_;
    // events wait here until poll(); at most 256 (nobody polling must not grow it without end)
    void pushOut(const Event& e) { if (out_.size() >= 256) out_.erase(out_.begin()); out_.push_back(e); }
    std::atomic<int64_t> syncs_{0};  // written by the receive thread, read by the JNI thread
    std::atomic<float> syncDc_{0};  // see syncDc()
};
