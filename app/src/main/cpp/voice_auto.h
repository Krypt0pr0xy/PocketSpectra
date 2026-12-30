// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Automatic choice of the digital voice mode ("Auto" in Digitale Sprache, and the rate of NXDN):
// the sync searches of all candidate decoders run side by side on the same channel, and a mode
// wins only when its decoder counts a frame that passed its own check after its sync word:
//   DMR     a burst with a Golay slot type or a QR-coded EMB (DmrDecoder::checked), twice
//   dPMR    a frame whose CCH passed Hamming and CRC-7 or carried the channel code (DpmrDecoder::syncs)
//   NXDN    a frame with a valid LICH and a SACCH/FACCH1/CAC CRC (NxdnDecoder::syncs), each rate
//   D-STAR  a header with its CRC or a data sync confirmed by the next one (DstarDecoder::syncs), three
//   YSF     a FICH through Golay and CRC (YsfDecoder::syncs)
//   M17     an LSF with its CRC or a stream frame that passed its checks (M17Decoder::syncs)
// Then only the winner is fed (and its voice played); when it has counted nothing for kQuiet the
// others listen again beside it, and after kHold it is let go: every transmission is detected
// anew, so a shared channel or a mixed repeater shows each mode in turn. Until a mode wins no
// voice is played at all.
//
// Narrow modes (dPMR, NXDN48, D-STAR: 8 kHz) are fed from a narrow filter of their own while the
// receiver's channel filter is wider (12.5 kHz while detecting): they keep the 2-3 dB a wide
// filter would cost them.
//
// With kNetworks the systems the app shows but never decodes are recognised as well, only by
// their type: TETRA (a base station's continuous main carrier: TetraDecoder, recognising only and
// decoding no block, locked with a burst in nearly every timeslot), TETRA Direct
// Mode (TetraDmoDetector: synchronization bursts), Tetrapol (TetrapolDecoder locked) and P25 (frame
// sync with a valid NID). A cheap check on the samples before the channel filter decides whether
// their decoders run at all: the ratio of the fourth moment of the envelope to the square of the
// second, E|z|^4 / (E|z|^2)^2 (1 for a constant envelope, 2 for noise, about 1.2 for TETRA's
// pi/4-DQPSK; far more for the bursts of Direct Mode with the carrier off between them), and the
// share of the power inside the channel filter (TETRA is twice as wide as the 12.5 kHz channel). Nothing of these systems is decoded here beyond what their network display
// decoders already read, and nothing of it is passed on but the type; TETRA voice is never decoded.
//
// Threads: feed() on the receiver's thread under its lock (AnalogRx::mtx_, as the decoders' own
// feeds and retunes), start() and stop() while nothing feeds; plays(), state() and retuned() from
// any thread.
#include "dsp.h"
#include "tetra_dmo.h"
#include <atomic>
#include <climits>
#include <cstdint>
#include <cstdlib>

class DmrDecoder;
class DpmrDecoder;
class NxdnDecoder;
class DstarDecoder;
class YsfDecoder;
class M17Decoder;
class TetraDecoder;
class TetrapolDecoder;
class P25Decoder;

class VoiceAuto {
public:
    // the order of VoiceMode in the app (sdr/DigitalVoice.kt)
    enum Kind { Dmr, Dpmr, Nxdn48, Nxdn96, Dstar, Ysf, M17, kKinds };
    enum System { NoSystem = -1, Tetra, TetraDmo, Tetrapol, P25, kSystems };
    static constexpr unsigned kNetworks = 1u << kKinds;
    static constexpr int kRate = 48000;
    struct Decoders {
        DmrDecoder* dmr = nullptr;
        DpmrDecoder* dpmr = nullptr;
        NxdnDecoder* nxdn48 = nullptr;
        NxdnDecoder* nxdn96 = nullptr;
        DstarDecoder* dstar = nullptr;
        YsfDecoder* ysf = nullptr;
        M17Decoder* m17 = nullptr;
        TetraDecoder* tetra = nullptr;
        TetrapolDecoder* tetrapol = nullptr;
        P25Decoder* p25 = nullptr;
    };
    // mask: bit k = Kind k is a candidate, kNetworks = recognise the network systems; 0 stops.
    // Only while nothing feeds: the decoders of the mask are reset (NXDN set to its rate) by the
    // first feed(), on the thread that feeds them; detection starts afresh.
    void start(unsigned mask, const Decoders& d);
    void stop() { start(0, Decoders()); }
    bool on() const { return mask_.load() != 0; }
    // the receiver was tuned to hz (any thread): on another channel (half the 6.25 kHz spacing or
    // more away) detection starts afresh with the next block; fine tuning changes nothing (the
    // decoders handle the retune themselves)
    void retuned(int64_t hz) {
        const int64_t was = tunedHz_.exchange(hz);
        if (was == INT64_MIN || std::llabs(hz - was) >= 3125) retuned_.store(true);
        else tunedHz_.store(was);  // fine tuning: the channel stays where it began
    }
    // One block of n samples: pre = complex channel samples (48 kHz) before the receiver's channel
    // filter, chan = after it (width chanHz), disc = the FM discriminator of chan (1.0 = 10 kHz).
    void feed(const cf* pre, const cf* chan, const float* disc, size_t n, int chanHz);
    // voice frames of kind k may go to speech now: the mode that won (always true when off)
    bool plays(int k) const { return mask_.load() == 0 || kind_.load() == k; }
    // plays(k) for D-STAR and YSF, which share one speech synthesis (mbelib) outside AnalogRx: true
    // when a frame of kind k may go to speech now; sets first when the synthesis must start afresh
    // (the decoder's first frame of a call, or another kind spoke last, e.g. Auto found D-STAR in
    // the middle of a call). Called on the thread that feeds the decoders.
    bool speaks(int k, bool& first) {
        if (!plays(k)) return false;
        if (spoke_.exchange(k) != k) first = true;
        return true;
    }
    struct State {
        int kind = -1;            // the voice mode that won, -1: none
        int system = NoSystem;    // a network system recognised (only while no voice mode won)
        float dmoPerSecond = 0;   // TETRA DMO: bursts per second over the last 5 s
        long long dmoAgeMs = -1;  // since the last DMO burst, -1: none
    };
    State state() const;
    // the channel filter each kind is best with (the same as VoiceMode.filter)
    static int filterHz(int k) { return k == Dpmr || k == Nxdn48 || k == Dstar ? 8000 : k == M17 ? 10000 : 12500; }
    // checks a kind needs within window(k) to win. D-STAR three: its data sync is short (24 bits,
    // three may be wrong) and two in their 420 ms rhythm also come from some other signals; a
    // third, or a header with its CRC and a data sync, does not
    static int needed(int k) { return k == Dmr ? 2 : k == Dstar ? 3 : 1; }
    static int64_t window(int k) { return k == Dstar ? kRate * 3 / 2 : kRate; }
    static constexpr int kNarrowHz = 8000;
    static constexpr int64_t kResume = kRate * 3 / 10;     // a decoder not fed this long starts afresh
    static int64_t quiet(int k) { return k == Dstar ? kRate : kRate * 4 / 10; }       // others listen again
    static int64_t hold(int k) { return k == Dstar ? kRate * 2 : kRate * 3 / 2; }     // let go
    // the pre-check over one window: the envelope ratio and the share of the power in the channel
    static constexpr int kCheckWin = kRate / 10;
    // TETRA (main carrier or the bursts of Direct Mode, whose gaps raise the ratio far above 2):
    // an envelope that is not constant and power outside the channel, more than noise has there
    static bool wideCandidate(float kappa, float inChannel) { return kappa > 1.1f && inChannel > kNoiseShare && inChannel < 0.88f; }
    static constexpr float kNoiseShare = 0.36f;  // noise alone: about 0.29 (the host test measures it)
    static bool narrowCandidate(float kappa, float inChannel) { return kappa < 1.5f && inChannel > 0.8f; }
    // host test: what the pre-check measured over the last window
    float lastKappa() const { return lastKappa_; }
    float lastInChannel() const { return lastShare_; }
    // host test: which decoders were fed in the last block (bit k), network decoders from bit 8
    unsigned lastFed() const { return lastFed_; }
    // host test: the narrow modes take the receiver's discriminator instead of their own filter
    void setNarrowPathForTest(bool on) { narrowPath_ = on; }

private:
    long long evidence(int k) const;
    void resetKind(int k);
    void begin();      // the first feed() after start()
    void restart();    // after a retune
    void netDecide();
    bool begun_ = false;
    bool narrowPath_ = true;
    std::atomic<bool> retuned_{false};
    std::atomic<int64_t> tunedHz_{INT64_MIN};
    Decoders d_;
    std::atomic<unsigned> mask_{0};
    std::atomic<int> kind_{-1}, system_{NoSystem};
    std::atomic<int> spoke_{-1};            // the kind speaks() last let through, -1: none since start()
    int64_t now_ = 0;                       // samples fed since start()
    long long seen_[kKinds] = {};           // evidence count at the last block
    int64_t hits_[kKinds][4] = {};          // sample of the last checks (ring of 4)
    int nHits_[kKinds] = {};
    int64_t lastHit_[kKinds] = {};
    int64_t fedAt_[kKinds] = {};            // end of the last block fed (-1: never)
    // narrow path
    dsp::DecimatorC narrow_;
    cf narrowPrev_{1, 0};
    std::vector<float> narrowDisc_;
    // network systems
    dsp::DecimatorC wide25_;                 // the 25 kHz channel of TETRA
    std::vector<cf> wideBuf_;
    TetraDmoDetector dmo_;
    double ePre_ = 0, ePre4_ = 0, eChan_ = 0;
    int nCheck_ = 0;
    float lastKappa_ = 0, lastShare_ = 0;
    int64_t tetraUntil_ = -1, netUntil_ = -1, narrowSince_ = -1;
    bool tetraFed_ = false, netFed_ = false;
    long long p25Syncs_ = 0, dmoSeen_ = 0;
    long tetraBursts_ = 0, tetraSlots_ = 0;  // TetraDecoder's counts at the last window
    int64_t sysAt_[kSystems] = {};
    bool sysSeen_[kSystems] = {};
    unsigned lastFed_ = 0;
    // DMO bursts per 0.5 s window, ten windows: the last 5 s
    long long dmoWin_[10] = {};
    int64_t dmoWinStart_ = 0;
    int dmoWinPos_ = 0;
    std::atomic<float> dmoRate_{0};
    std::atomic<long long> dmoLast_{-1}, nowPub_{0};
};
