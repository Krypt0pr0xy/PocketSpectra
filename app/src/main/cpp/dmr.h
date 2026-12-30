// SPDX-License-Identifier: GPL-2.0-or-later
// DMR (ETSI TS 102 361, digital radio used by amateur repeaters and professional users) decoder:
// 4FSK 4800 Bd on the NFM discriminator at 48 kHz (10 samples per symbol).
//   - receive filter: root raised cosine of roll-off 0.2, the counterpart of the transmitter's
//     (TS 102 361-1 clause 10.2.2.2),
//   - finds the 24-symbol sync words (repeater BS, handheld MS, direct mode TS1/TS2; voice and
//     data), symbol timing and the +-3/+-1 levels come from the sync itself, the timing then
//     also from the symbols of the burst,
//   - burst = 132 symbols: 54 payload | 24 sync or embedded signalling | 54 payload; bursts of
//     the same time slot follow every 60 ms (288 symbols), voice superframes A-F where only A
//     carries a sync, so B-F are taken at the expected time, in the slot and with the levels
//     of their burst A, each moved a little to where its symbols sit (clock offset),
//   - a voice transmission is followed from superframe to superframe: a burst A whose sync is
//     not found is looked for at its place, and its superframe is read by the EMB fields
//     (QR code and colour code) until six bursts in a row fail; a data burst that fails its
//     checks in between costs one burst,
//   - time slot: from the sync word in TDMA direct mode, from the CACH before the burst for a
//     repeater, from the 60 ms rhythm for handhelds (no CACH there),
//   - voice burst: 3 AMBE+2 frames of 72 bits, de-interleaved into the 4x24 layout of mbelib
//     (tables rW/rX/rY/rZ as in DSD); the frames are handed to a callback (speech synthesis
//     with mbelib in the app),
//   - data burst: slot type (colour code, data type) with Golay(20,8) correction and BPTC(196,96)
//     with Hamming(15,11)/(13,9) correction; Voice LC header / terminator give talk group (or
//     target) and source ID. A header or terminator counts only if the slot type is within
//     three bit errors of a code word, the BPTC block is a code word after correction and the
//     Reed-Solomon (12,9) checksum of the LC fits,
//   - late entry: voice bursts B-F carry, where burst A has its sync, the EMB field (colour
//     code, PI, LCSS under the quadratic residue (16,7,6) code) around 32 bits of embedded
//     signalling; the four fragments of bursts B-E are the Full LC again (BPTC with Hamming
//     (16,11,4) rows and column parity, 5-bit checksum). A call joined after its header gets
//     its colour code from the first EMB received as a code word and talk group / source after
//     one whole superframe. Shown is only what passed the QR code and, for the LC, the BPTC as
//     a code word and the checksum,
//   - encrypted calls: the standard leaves privacy to the manufacturers but names where it is
//     announced: the Privacy bit of the service options in the Full LC (TS 102 361-2 table
//     7.11) and the PI header burst (data type 0, TS 102 361-1 clause 5.1.2.1, tables 6.1 and
//     B.21). Either one, verified, marks the call as encrypted; its voice frames are then not
//     handed out (they would be noise). Nothing is decrypted. The PI bit of the EMB is not a
//     privacy flag (table 9.19: pre-emption and power control indicator),
//   - talker alias and position: embedded LCs with FLCO 4-7 (alias header and blocks 1-3) and
//     FLCO 8 (GPS Info), TS 102 361-2 clauses 5.4.3, 7.1.1.3-7.1.1.5, 7.2.15-7.2.19. An alias
//     is given out when its header and all blocks its length asks for are there,
//   - Motorola Capacity Plus: CSBKs (data type 3, BPTC and the CRC-CCITT under the mask A5A5 of
//     TS 102 361-1 table B.21) with the feature set ID 10h. The repeater's site status (opcode
//     3Eh) and neighbour report (3Bh) say that the carrier belongs to such a system, which logical
//     slot is the rest channel, which logical slots are busy with which talk group (or radio ID
//     of a private or data call), the site number and the neighbour sites with their rest
//     channels; see capacityPlus(). A status spread over several CSBKs is joined per time slot
//     or not shown. The layout is Motorola's own; it is taken from SDRTrunk and DSD-FME (see
//     dmr.cpp).
// Tables and code layout of the voice frames follow the DSD/dsd-fme sources (read as
// reference); the Golay and Reed-Solomon parts and all of the embedded signalling are written
// from ETSI TS 102 361-1 V2.7.1 (clauses 6.1, 7.1.3, 9.1.2, 9.3.2-9.3.4, annexes B, D and E)
// and TS 102 361-2 V2.5.1 (clause 7).
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#define DMR_DECODER_TRACE 1  // DmrDecoder::setTrace exists (dmr_file also builds against older decoders)
#define DMR_DECODER_EMB 1    // EMB and embedded LC are read; Burst and Event carry their results
#define DMR_DECODER_PRIVACY 1  // PI headers and the Privacy bit are read: Event::encrypted, Burst::privacy
#define DMR_DECODER_ALIAS 1  // talker alias and GPS Info of the embedded LC: Event::alias, Event::position
#define DMR_DECODER_CHAIN 1  // superframes are read without a found burst A: Burst::dropped, index 0 with sync -1
#define DMR_DECODER_CAPPLUS 1  // CSBKs are checked: Burst::Csbk, capacityPlus()

class DmrDecoder {
public:
    struct Event {
        enum Kind { VoiceStart, VoiceEnd, Header } kind;
        int slot = 0;          // 1 or 2 (0 = unknown)
        int colorCode = -1;
        uint32_t src = 0, dst = 0;
        bool group = true;     // group call (FLCO 0) or private call (FLCO 3)
        // Header only: from the embedded signalling of the voice bursts (late entry) instead of
        // a Voice LC header. It tells all that is known of the running call by then: the colour
        // code alone (src = dst = 0) or with the IDs of the embedded LC. Sent only when that
        // differs from what the last Header of the call said.
        bool embedded = false;
        // Header, VoiceEnd: the call is announced as encrypted; no voice frames are handed out
        bool encrypted = false;
        // Header from embedded signalling: talker alias (UTF-8, "" = none or not complete) and
        // position of the talking radio in degrees (north and east positive)
        std::string alias;
        bool position = false;
        double latitude = 0, longitude = 0;
    };
    using VoiceSink = std::function<void(int slot, const char frame[4][24])>;

    // clears sync, slots and pending events
    void reset();
    // Host test: go on as if this many samples had passed since reset() (sample positions are 64-bit:
    // a 32-bit count would wrap after 12 h 25 min at 48 kHz).
    void skipForTest(int64_t samples) { head_ += samples; }
    void setVoiceSink(VoiceSink s) { sink_ = std::move(s); }
    // discriminator samples at 48 kHz
    void feed(const float* x, size_t n);
    // header/voice/end events since the last call (thread-safe)
    std::vector<Event> poll();
    int64_t syncs() const { return syncs_.load(std::memory_order_relaxed); }
    // Bursts after a sync that passed a check: a data burst whose slot type is a Golay code word
    // (within its three correctable errors), a voice burst B-F whose EMB is a QR code word. The
    // automatic choice of the voice mode (voice_auto.h) counts these, not bare syncs.
    int64_t checked() const { return checked_.load(std::memory_order_relaxed); }
    // DC of the discriminator at the last counted sync (AnalogRx: 1.0 = 10 kHz): how far the
    // carrier sits beside the tuned frequency (positive: above). 0 before the first.
    float syncDc() const { return syncDc_.load(std::memory_order_relaxed); }

    // Motorola Capacity Plus (single site trunking; Linked Capacity Plus joins several sites),
    // as the repeater broadcasts it about itself. Only what passed BPTC and CRC counts.
    struct CapacityPlus {
        int colorCode = -1;
        int rest = 0;          // rest channel: logical slot number 1-16 (repeater (n+1)/2, time slot 2-n%2), 0 = not known
        int site = 0;          // own site number of a neighbour report, 0 = none received
        bool linked = false;   // a neighbour report named other sites: Linked Capacity Plus
        int neighbours = 0;    // of the last neighbour report
        int neighbourSite[6] = {}, neighbourRest[6] = {};  // their site numbers and rest channels (0 = not sent)
        // Busy logical slots of the last complete site status, in LSN order: lsn 1-16, a talk group
        // (1-255) or, priv, the radio ID (1-65535) a private or data call goes to. busyKnown false:
        // no complete status yet, the last one could not be read without doubt, a newer one was
        // missed, or the last complete one is older than 5 s (dmr.cpp).
        bool busyKnown = false;
        int busyCount = 0;
        int64_t busyAt = -1;     // sample of the complete status the list came from
        int busySlot = -1;       // time slot the list follows (0 = not known), -1 = none yet
        int64_t busySlotAt = -1; // sample of the last site status CSBK of that slot
        struct Busy { int lsn, id; bool priv; } busy[16] = {};
        int sightings = 0;     // CSBKs that passed their checks, each within kCapAge of the one before
        int64_t lastAt = -1;   // sample of the last one
    };
    // True if a Capacity Plus CSBK passed its checks since the last call and the system has been
    // seen at least twice (one CSBK is never enough); *out = what is known of it (thread-safe).
    bool capacityPlus(CapacityPlus* out);
    // The busy list of a site status from bit 24 on (octets 3-9 of the first CSBK, then 3-9 of each
    // continuation): sets c->busy*, false if it cannot be read without doubt (shared with the host test)
    static bool capStatusBusy(const uint8_t* d, int n, CapacityPlus* c);
    // The receiver is tuned to hz now. Another channel (half the channel spacing or more from the
    // frequency this was last taken as a new channel at): what was heard of a Capacity Plus system
    // is forgotten, and no CSBK of a burst that began before this call (or within 30 ms after it)
    // counts. A running call ends here (Event::VoiceEnd), as in the other voice decoders: what the
    // new channel carries is another call. A smaller move is fine tuning on the same carrier and
    // changes nothing: the call goes on, the system is the same. Not to be called during feed().
    void retuned(int64_t hz);
    static constexpr int kChannelHz = 12500;

    // What became of one burst: for host tools that replay recordings (tests/dmr/dmr_file.cpp);
    // the app does not use it. Called from feed().
    struct Burst {
        // Voice ... RsBad: one per burst. EmbLc ... EmbLcChecksum: in addition, before the Voice
        // record of the burst that completed an embedded LC (accepted / BPTC not a code word
        // after correction / 5-bit checksum wrong).
        // PiHeader: PI header that passed its checks; CrcBad: one (or a CSBK) whose CRC is wrong.
        // Csbk: a CSBK that passed BPTC and CRC (fid, csbko).
        enum Result { Voice, Lc, OtherData, SlotTypeBad, BptcBad, RsBad, EmbLc, EmbLcBptc, EmbLcChecksum, PiHeader, CrcBad, Csbk } result;
        int64_t syncEnd;   // sample (48 kHz, counted from reset()) after the sync field of the burst
        int sync;       // index into kSync, -1 = voice burst B-F taken at its expected time
        int origin;     // sync of the burst that started the superframe (= sync if that is >= 0)
        int slot;
        int colorCode = -1, dataType = -1;  // data bursts with a readable slot type
        int flco = -1, fid = -1;            // result Lc: the Full LC; Csbk: fid = feature set ID
        int csbko = -1;                     // result Csbk: the opcode
        uint32_t src = 0, dst = 0;
        // voice bursts: place in the superframe (0 = A ... 5 = F) and, for B-F, the EMB field
        int index = -1;
        enum Emb { NoEmb, EmbBad, EmbFixed, EmbClean } emb = NoEmb;  // not read / no code word within 2 bits / corrected / as sent
        int embCc = -1, embPi = -1, lcss = -1;  // EmbFixed, EmbClean
        bool privacy = false;  // Lc, EmbLc: Privacy bit of the service options; Voice: frames withheld
        // Voice: a burst of a superframe whose burst A was not found, itself not confirmed (see
        // voice chain in dmr.cpp): its frames are not handed out
        bool dropped = false;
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
    // EMB as received (first bit = bit 15) -> the 7 data bits (CC, PI, LCSS) of the code word
    // within two bit errors, -1 if there is none; *errors = bits corrected
    static int embDecode(uint16_t rx, int* errors);
    // The 128 bits of four embedded LC fragments in the order sent -> 9 octets of Full LC.
    // 0 = accepted, 1 = BPTC not a code word after correction, 2 = checksum wrong.
    static int embLcDecode(const uint8_t in[128], uint8_t lc[9]);
    // Octets 2-8 of the talker alias LCs (header, blocks 1-3; bit i of `have` = part i is
    // there) -> the alias as UTF-8, "" while a part its length asks for is missing
    static std::string talkerAlias(const uint8_t parts[4][7], unsigned have);

private:
    float sampleAt(int64_t pos) const;
    int dibitAt(int64_t pos) const;
    void checkSync(int64_t end);
    struct Pending {
        int64_t due, syncEnd;
        int type;            // index into kSync, -1 = voice burst B-F taken at its expected time
        bool voice;
        int slot;            // B-F: slot of their burst A
        int origin;          // sync type of the burst that started the superframe (= type for a sync)
        int index;           // voice: place in the superframe, 0 = A ... 5 = F
        bool shadow;         // B-F / expected A: a data sync was found at this place
        float dc, level, mu; // from that sync; mu: fractional timing (samples)
    };
    // The voice transmission of a slot, followed along its 60 ms rhythm (see processBurst)
    struct Chain {
        bool synced = false;   // the superframe being read started with a found sync
        int misses = 0;        // bursts in a row that were not confirmed
        double lastA = -1;     // time (samples) of the last burst A measured, -1: none
        int sinceA = 0;        // bursts since then
        float drift = 0;       // samples per burst the transmitter's clock is off
        int nDrift = 0;        // measurements in it
    };
    Chain chain_[3];
    void endChain(int slot);
    void expect(const Pending& from, int slot, int origin, int index);
    bool measureSync(int64_t se, int type, float* dc, float* level, float* mu) const;
    bool expectedSync(Pending& q);
    float timingError(int64_t se) const;
    void processBurst(const Pending& q);
    void voiceBurst(int64_t syncEnd, int slot);
    bool embedded(int64_t syncEnd, int slot, Burst& tr);  // true: the call has news to tell
    void tell(int slot, bool embedded);
    void capacityPlusCsbk(const uint8_t b[12], int cc, int64_t se, int slot);
    int slotOf(int64_t syncEnd, int type);
    int cachSlot(int64_t syncEnd, bool* clean) const;  // 1/2 from the TC bit of the CACH before the burst

    std::vector<float> hist_;    // the samples after the receive filter
    std::vector<float> fir_;     // receive filter (root raised cosine), see reset()
    float raw_[128];             // the last samples fed (ring)
    int64_t head_ = 0;  // samples since reset(); positions are 64-bit, the history is indexed with a mask
    float dc_ = 0, level_ = 1, mu_ = 0;  // of the burst being read (Pending)
    float corrAt(int64_t end, int type) const;
    bool invert_ = false;
    float bestCorr_ = 0;
    int64_t bestEnd_ = -1;
    int bestType_ = -1;
    std::vector<Pending> pending_;
    int64_t slotRef_[2] = {-1, -1};  // a burst position of slot 1: repeater / handheld timing
    // What is known of the call in a slot: only data that passed its checks.
    struct Call {
        int cc = -1;              // colour code
        int ccOther = -1;         // colour code of the last EMB, received as a code word, that differed from cc
        bool lc = false;          // group/src/dst are those of a verified Full LC
        bool group = true;
        uint32_t src = 0, dst = 0;
        bool encLc = false;       // Privacy bit of that LC
        uint8_t ta[4][7];         // talker alias header and blocks 1-3 (octets 2-8 of their LCs)
        unsigned taHave = 0;      // which of them are there (bit mask)
        std::string alias;        // the alias once complete
        bool position = false;    // GPS Info received
        double latitude = 0, longitude = 0;
        int64_t piAt = -1;           // sample of the call's PI header (-1: none)
        bool encrypted() const { return encLc || piAt >= 0; }
        int64_t headerAt = -1;       // sample of the last Voice LC header or PI header (-1: none)
        uint8_t frag[128];        // embedded LC fragments collected so far
        int nFrag = 0;            // 0-3
        int fragCc = -1;          // colour code of their EMBs
        int64_t fragAt = 0;          // burst of the last fragment
    };
    Call call_[3];
    bool inCall_[3] = {false, false, false};
    int64_t lastVoice_[3] = {0, 0, 0};
    VoiceSink sink_;
    std::function<void(const Burst&)> trace_;
    std::mutex mtx_;
    std::vector<Event> out_;
    // events wait here until poll(); at most 256 (nobody polling must not grow it without end)
    void pushOut(const Event& e) { if (out_.size() >= 256) out_.erase(out_.begin()); out_.push_back(e); }
    std::atomic<int64_t> syncs_{0};  // written by the receive thread, read by the JNI thread
    std::atomic<int64_t> checked_{0};  // see checked(), written by the receive thread
    std::atomic<float> syncDc_{0};  // see syncDc()
    CapacityPlus cap_;  // guarded by mtx_
    bool capFresh_ = false;  // a CSBK of it since the last capacityPlus()
    // a site status being joined, per time slot (receive thread)
    struct CapFrag { int n = 0, cc = -1; int64_t lastAt = 0; uint8_t data[7 * 7]; };
    CapFrag capFrag_[3];
    int64_t tunedHz_ = 0;    // receive thread: where the channel was last taken as new (retuned())
    int64_t capFrom_ = 0;    // receive thread: CSBKs of bursts that began before this sample do not count (retuned())
};
