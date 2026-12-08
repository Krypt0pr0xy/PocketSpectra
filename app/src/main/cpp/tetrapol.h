#pragma once
// Tetrapol network display: recognises a Tetrapol control channel (GMSK, 8 kbit/s, 160-bit frames
// of 20 ms) and reads the one message the base station broadcasts about itself on its broadcast
// channel BCH: D_SYSTEM_INFO (country, system, location area, base network, cell, radio parameters,
// time, cell state). Own implementation after the TETRAPOL Publicly Available Specification:
//   PAS 0001-2 V3.0.0 (Radio Air Interface): clauses 5.2/5.3 superframe and BCH frames, 6.2 data
//     frames (CRC, convolutional code, UHF interleaving and differential precoding, scrambling,
//     frame synchronisation), 7.2/7.3 differential coding and spectral inversion of the downlink;
//   PAS 0001-3-3 V2.0.6 (Air Interface Transport Protocol): 5.1.3 multiplex (BCH = blocks 0-3 and
//     100-103), 6.2 multi-block frames (FN, closing parity block), 7.4.1 HDLC frame and FCS,
//     7.4.1.4 address "all STs", 7.5.4 UI command, 9.5.1 DU header;
//   PAS 0001-3-2 V2.3.9 (Air Interface Application Messages): 4.4.76 D_SYSTEM_INFO, 5.3 elements.
// Cross-checked against tetrapol-kit (GPL, brmlab.cz / github.com/aeburriel/tetrapol-kit), whose
// published frames are among the test vectors; no code was taken from it.
//
// Scope, enforced by the structure of process(): only the frames the multiplex assigns to the BCH
// are ever channel-decoded. Before the superframe position is known, a BCH is found by comparing
// the received (still coded, still scrambled) bits with the coded form of the fixed BCH header
// (address "all STs", UI, broadcast DU, length 17, code D_SYSTEM_INFO) - nothing is decoded for
// this. Once the position is known, frames are selected by their number in the superframe alone;
// the paging channel PCH, the random access answers RCH and the signalling and data channel SDCH
// (with its group lists, addresses and other operational messages), and every traffic channel
// frame, are counted by kind and dropped before channel decoding. A decoded BCH frame whose header
// is not that of D_SYSTEM_INFO is dropped before any of its fields is read.
//
// The UHF version (above 150 MHz) is read; on the VHF version, which has no differential
// precoding, the carrier is recognised but nothing is decoded.
#include <complex>
#include <cstdint>
#include <mutex>
#include <vector>

class TetrapolDecoder {
public:
    using cf = std::complex<float>;
    static constexpr int kRate = 48000;     // input: complex channel samples
    static constexpr int kBitRate = 8000;
    static constexpr int kSps = kRate / kBitRate;
    static constexpr int kFrameBits = 160;
    static constexpr int kLockFrames = 8;   // consecutive frames with an exact synchronisation pattern

    struct Cell {
        bool valid = false;                 // the same identity was decoded twice in a row
        int mode = 0;                       // CELL_STATE MODE: 0 normal, 1 inter-BN, 2 main switch, 3 radioswitch, 4 BSC disconnected
        bool ncsKo = false, homeOnly = false, experimental = false;
        int countryCode = -1;               // -1: not sent (BSC-disconnected mode)
        int network = -1, version = -1;     // SYSTEM_ID
        int laMode = -1, locId = -1;        // LOC_AREA_ID
        int bnId = 0;
        int cellFormat = 0, rswId = 0, bsId = 0;
        int cellBn = -1;                    // R1 R2 R3 as 12 bits, -1 not sent
        int txMax = 0, linkTimeout = 0, pwrTxAdjust = 0, rxlevAccess = 0;
        int systemTime = -1, minRegClass = -1, minServiceClass = -1, superframeCpt = -1;
        int muxType = 0;
        bool simulcast = false, doubleCoverage = false;
        int channelId = -1, band = -1;      // BSC-disconnected mode only
        int scr = -1;                       // downlink control channel scrambling (system constant)
    };
    enum Drop { DropSearch, DropPch, DropRch, DropSdch, DropNotSysinfo, DropCount };
    struct Stats {
        long long frames = 0;               // 20 ms frames while locked
        long long syncs = 0;                // of these with the synchronisation pattern
        long long sysinfos = 0;             // D_SYSTEM_INFO with good CRCs and FCS
        long long crcErrors = 0;            // BCH blocks or frames failing their check
        long long dropped[DropCount] = {};  // frames dropped before decoding, by kind
        long long decodedFrames = 0;        // frames that went through the channel decoder (BCH only)
        bool locked = false;
        bool superframe = false;            // frame number known
        bool uhf = false;                   // a BCH was decoded (UHF version)
        float freqErrHz = 0;
    };

    TetrapolDecoder();
    void reset();
    void feed(const cf* x, size_t n);
    Cell cell() const { std::lock_guard<std::mutex> l(mtx_); return cell_; }
    Stats stats() const { std::lock_guard<std::mutex> l(mtx_); return st_; }

    // ---- building blocks, public for the host test ----
    static const uint8_t kInterleave[152];  // PAS 0001-2 6.2.4.1, UHF: e(K(j)) = c(j)
    static bool preCod(int k);              // PAS 0001-2 6.2.4.2
    static int scrambleBit(int scr, int k); // PAS 0001-2 6.2.5.1: S(SCR, k)
    static bool crc5ok(const uint8_t* d74);                       // PAS 0001-2 6.2.1
    static bool fcsOk(const uint8_t* bits, int nbits);            // PAS 0001-3-3 7.4.1.1, over transmitted bits incl. FCS
    // 152 soft coded bits c(j) (> 0 = 1) -> 74 bits d(j); false if the CRC or the discriminator fails
    static bool decodeFrame(const float* c152, uint8_t* d74);
    // received frame (160 soft bits after the modulator's differential coding, > 0 = 1) -> c(j)
    static void receivedToCoded(const float* m160, int scr, float* c152);
    // D_SYSTEM_INFO from the 24 octets of the HDLC frame (FCS included); false if it is not one
    static bool parseSysinfo(const uint8_t* o24, Cell& c);

private:
    void process();
    bool search();
    void frame(long long start);
    bool bchHeader(const float* m160, int& scr) const;
    void decodeBch();
    float soft(long long s) const { return f_[(size_t)s & kMask] * pol_; }

    static constexpr size_t kRing = 1 << 15, kMask = kRing - 1;
    std::vector<float> f_;                  // discriminator, one-bit boxcar, DC removed (ring)
    long long n_ = 0;                       // input samples seen
    cf prev_{1, 0};
    std::vector<float> box_;                // last kSps discriminator values
    float boxSum_ = 0, dc_ = 0;
    long long scan_ = 0;                    // next search position
    long long next_ = -1;                   // first sample of the next frame, -1 = searching
    float pol_ = 1;                         // +1 downlink (spectrally inverted), -1 the other way
    int misses_ = 0;
    int frameNo_ = -1;                      // number in the superframe of the next frame
    int bchFails_ = 0;
    int scr_ = -1;
    int mux_ = 0;                           // multiplex type of the last D_SYSTEM_INFO
    float bch_[4][kFrameBits] = {};         // the four frames of a BCH block (soft bits)
    int bchHave_ = -1;                      // frames of the current BCH block collected, -1 none
    long long lastGood_ = -1;               // sample of the last confirmed D_SYSTEM_INFO
    Cell pending_;
    bool pendingSet_ = false;
    mutable std::mutex mtx_;
    Cell cell_;
    Stats st_;
};
