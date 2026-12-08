#pragma once
// P25 (APCO Project 25) phase 1 network display: recognises a P25 carrier by its frame
// synchronisation and the BCH-protected network identifier (NID: network access code NAC and data
// unit ID), describes the carrier by the kinds of data units it sends (control channel, voice,
// data) without decoding them, and on a control channel reads only the broadcasts in which the
// site describes itself.
//
// Sources (TIA-102 is not freely available; every constant below was taken from two independent
// public sources and is cross-checked in tests/p25): the open-source decoders SDRTrunk
// (github.com/DSheirer/sdrtrunk, GPL) and OP25 (github.com/boatbod/op25, GPL), read for the facts
// only, no code taken; both cite TIA-102.BAAA (common air interface) and TIA-102.AABC (trunking
// control channel messages). Received TSBKs published in SDRTrunk's CRC test are test vectors.
//   - frame sync 0x5575F5FF77FF (24 symbols, +-3 only), dibit <-> symbol 01 +3, 00 +1, 10 -1, 11 -3,
//     4800 symbols/s, C4FM +-600/+-1800 Hz (CQPSK gives the same phase steps per symbol);
//   - status symbol after every 35 dibits counted from the start of the sync;
//   - NID: NAC 12 bits + DUID 4 bits, BCH(63,16,23), generator octal 6331 1413 6723 5453, and a
//     64th bit that is 1 for DUID 5 and 10 (the LDUs), else 0;
//   - DUID 0 HDU, 3 TDU, 5 LDU1, 7 TSDU, 10 LDU2, 12 PDU, 15 TDULC;
//   - TSBK: 98 dibits, interleaved in pairs (4 columns of 13, 12, 12, 12 pairs), rate 1/2 trellis
//     with 4 states, 12 octets: LB, P, opcode(6), MFID, 8 octets of arguments, CRC-CCITT (no
//     preset, sent inverted).
//
// Scope, enforced in frame() and tsbk(): data units other than the TSDU are counted by their DUID
// and skipped - no header, link control, encryption sync or voice is read (no IMBE/AMBE). A TSDU is
// read only from a base station's outbound control channel: the same opcodes are subscriber
// requests on the inbound channel (0x38, 0x3A, 0x3B carry a unit address there). Outbound means
// kOutboundFrames TSDUs of one NAC in a row, each sync exactly one TSDU (180, 288 or 360 dibits,
// SDRTrunk P25P1DataUnitID) after the previous one, and status symbols that signal the inbound
// channel busy (01) or idle (11): only a repeater or base station sends these, a subscriber unit
// sends "unknown" (10 inbound, 00 talk-around) (TIA TSB102.BAAD section 4; the values as in the
// open-source decoder dsd-neo). Isolated transmissions and inbound ones are counted and skipped
// without channel decoding, as are the blocks of any other NAC than the one shown; when another
// NAC takes over the channel, the shown values start afresh. Each TSBK is checked by its CRC
// and then demultiplexed by its opcode before any field is read; only
// these standard (MFID 0, unprotected) opcodes are parsed, every other one is counted and dropped:
//   0x3B network status broadcast (WACN, system, LRA, control channel, service class)
//   0x3A RFSS status broadcast (system, RFSS, site, LRA, control channel, service class)
//   0x3D, 0x34, 0x33 identifier updates (channel plan: base, spacing, offset, bandwidth/type)
//   0x3C adjacent status broadcast (system, RFSS, site, LRA, channel, flags)
//   0x38 system service broadcast (services available and supported, request priority)
// Grants, updates of grants, registrations, affiliations, unit IDs, talkgroups, link control
// and vendor messages are never parsed.
// Phase 2 (TDMA) is identified only as far as a phase 1 control channel announces TDMA channels in
// its channel plan (identifier update for TDMA); phase 2 carriers themselves are not read.
#include <complex>
#include <cstdint>
#include <mutex>
#include <vector>

class P25Decoder {
public:
    using cf = std::complex<float>;
    static constexpr int kRate = 48000;     // input: complex channel samples
    static constexpr int kSps = 10;         // 4800 symbols/s
    static constexpr int kLockFrames = 3;
    static constexpr int kOutboundFrames = 4;  // TSDUs in a row before the first is read

    enum Du { DuHdu, DuTdu, DuLdu, DuTsdu, DuPdu, DuTdulc, DuCount };
    enum Drop { DropOpcode, DropVendor, DropProtected, DropCount };

    struct Iden {
        bool valid = false;
        int kind = 0;                       // 0x3D, 0x34 or 0x33
        long long baseHz = 0, offsetHz = 0;
        int spacingHz = 0, bandwidthHz = 0;
        int slots = 1;                      // TDMA: timeslots per carrier
        bool tdma = false;
    };
    struct Adjacent {
        int sysid = 0, rfss = 0, site = 0, lra = 0, channel = 0, ssc = 0, flags = 0;
        long long last = 0;                 // input sample
    };
    struct Site {
        bool valid = false;                 // a broadcast of the site was confirmed
        int nac = -1;
        bool nsb = false;                   // network status broadcast
        int wacn = 0, sysid = 0, lra = 0, channel = 0, ssc = 0;
        bool rfssValid = false;             // RFSS status broadcast
        int rfss = 0, site = 0, rfssSysid = 0, rfssLra = 0, rfssChannel = 0, rfssSsc = 0;
        bool netActive = false;
        Iden iden[16];
        std::vector<Adjacent> adjacent;
        bool ssb = false;                   // system service broadcast
        int svcAvail = 0, svcSupp = 0, prio = 0;
        long long frequencyOf(int channel) const;  // downlink Hz, 0 = plan not known
    };
    struct Stats {
        long long syncs = 0;                // frame sync with a valid NID
        long long nids = 0;                 // of these with the confirmed NAC
        long long du[DuCount] = {};         // data units by kind: what the carrier sends
        long long tsbks = 0, crcErrors = 0, parsed = 0;
        long long dropped[DropCount] = {};  // TSBKs dropped before their fields were read
        long long notOutbound = 0;          // TSDUs skipped undecoded: not (yet) a base station's control channel, or another NAC
        bool locked = false;
        bool outbound = false;              // the TSDUs come as a base station's control channel
        bool inverted = false;
        float freqErrHz = 0;
    };

    P25Decoder();
    void reset();
    void feed(const cf* x, size_t n);
    Site site() const { std::lock_guard<std::mutex> l(mtx_); return site_; }
    Stats stats() const { std::lock_guard<std::mutex> l(mtx_); return st_; }

    // ---- building blocks, public for the host test ----
    static const int8_t kSync[24];          // +3 / -3
    static uint64_t nidEncode(int nac, int duid);   // 63 bits, first sent bit in bit 62
    // 64 received NID bits (first in bit 63) -> NAC, DUID; false if not within 8 bit errors of a codeword
    static bool nidDecode(uint64_t rx64, int& nac, int& duid, int& errors);
    // 98 received dibits of a TSBK -> 12 octets; returns the trellis path metric (bit errors)
    static int tsbkDecode(const uint8_t* dibits98, uint8_t* out12);
    static bool crcOk(const uint8_t* b12);
    // one TSBK that passed its CRC: demultiplexed by opcode, parsed only if on the list. Returns the
    // opcode parsed, or -1 with `drop` set
    static int parseTsbk(const uint8_t* b12, Site& s, long long now, int& drop);

private:
    void process();
    bool frame(long long s, float dc, float unit, float pol);
    bool tsbk(const uint8_t* dibits, long long now);
    float at(long long i) const { return y_[(size_t)i & kMask]; }
    int dibitAt(long long s, float dc, float unit, float pol) const;

    static constexpr size_t kRing = 1 << 15, kMask = kRing - 1;
    std::vector<float> y_;                  // phase step over one symbol, in units of pi/4 (ring)
    std::vector<cf> x_;                     // last kSps input samples (offset removed)
    cf prev_{1, 0};
    float off_ = 0, rot_ = 0;               // carrier offset (rad per sample) and the phase turned back
    long long n_ = 0, scan_ = 0;
    long long lastGood_ = -1;
    int run_ = 0;                           // consecutive good frames
    int nacCand_ = -1, nacCount_ = 0;
    long long chainStart_ = -1;             // sync of the last TSDU
    int chainNac_ = -1, chain_ = 0;         // its NAC, TSDUs in a row back to back
    int chainBusyIdle_ = 0, chainTalk_ = 0; // status symbols 01/11 and 00 in that run
    Site pend_;                             // first reading of each broadcast, waiting to be confirmed
    mutable std::mutex mtx_;
    Site site_;
    Stats st_;
};
