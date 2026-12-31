// SPDX-License-Identifier: GPL-2.0-or-later
// FT8 / FT4 / MSK144: time slot collector and decoding with ft8_lib, see ft8_rx.h.
#include "ft8_rx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

extern "C" {
#include <common/monitor.h>
#include <ft8/decode.h>
#include <ft8/encode.h>
#include <ft8/message.h>
}

namespace {
// Callsigns heard so far by their 22 bit hash: messages with a non-standard callsign carry
// only 10, 12 or 22 bits of the other one ("<...>" until it was heard in full).
std::map<uint32_t, std::string> g_calls;

bool lookupHash(ftx_callsign_hash_type_t type, uint32_t hash, char* callsign) {
    const int shift = type == FTX_CALLSIGN_HASH_10_BITS ? 12 : type == FTX_CALLSIGN_HASH_12_BITS ? 10 : 0;
    for (const auto& [h, call] : g_calls) {
        if ((h >> shift) == hash) {
            strcpy(callsign, call.c_str());  // at most 11 characters, the caller has room for 12
            return true;
        }
    }
    callsign[0] = 0;
    return false;
}

void saveHash(const char* callsign, uint32_t n22) {
    if (g_calls.size() >= 2000) g_calls.clear();
    g_calls[n22 & 0x3FFFFFu] = std::string(callsign).substr(0, 11);
}

ftx_callsign_hash_interface_t g_hashIf = {lookupHash, saveHash};

// Search and decoder settings of ft8_lib's own example decoder.
constexpr int kMinScore = 10, kMaxCandidates = 140, kLdpcIterations = 25, kTimeOsr = 2, kFreqOsr = 2;
// ft8_lib looks for the start of a message from 10 symbols before to 20 symbols after the
// start of its waterfall: FT8 -1.6 to +3.0 s around the nominal 0.5 s. For FT4 that is only
// -0.48 to +0.91 s, so its waterfall starts six symbols (0.29 s) into the slot: +-0.7 s around
// the nominal start.
constexpr int kFt4Skip = 6 * 576;
// Level of a tone in the waterfall against a tone that fills the whole analysis window (one
// symbol in a Hann window of two, FT4 with its softer frequency steps), measured with tests/ft8.
constexpr float kToneLossFt8 = 1.5f, kToneLossFt4 = 2.0f;

float power(uint8_t mag) { return std::pow(10.f, (mag * 0.5f - 120.f) / 10.f); }

// Spectrum of the slot averaged over time, as WSJT-X takes it for its noise baseline: windows
// of one symbol without a taper, in steps of a quarter symbol, in FFT bins of half a tone
// spacing. Scaled like the waterfall of ft8_lib (monitor.c).
std::vector<float> averageSpectrum(const std::vector<float>& s, int symbol) {
    const int nfft = 2 * symbol;
    std::vector<float> avg((size_t)(nfft / 2 + 1), 0.f), in((size_t)nfft, 0.f);
    std::vector<kiss_fft_cpx> out((size_t)(nfft / 2 + 1));
    kiss_fftr_cfg cfg = kiss_fftr_alloc(nfft, 0, nullptr, nullptr);
    int count = 0;
    for (size_t p = 0; p + (size_t)symbol <= s.size(); p += (size_t)(symbol / 4), count++) {
        std::copy(s.begin() + (long)p, s.begin() + (long)p + symbol, in.begin());  // second half stays zero
        kiss_fftr(cfg, in.data(), out.data());
        for (size_t k = 0; k < avg.size(); k++) avg[k] += out[k].r * out[k].r + out[k].i * out[k].i;
    }
    free(cfg);
    const float norm = 4.f / ((float)nfft * (float)nfft) / (float)std::max(count, 1);
    for (float& v : avg) v *= norm;
    return avg;
}

// Noise power per waterfall cell around a signal whose lowest tone is in FFT bin [bin]: the
// lowest tenth of the averaged spectrum within 250 Hz to both sides (the receiver's filter is
// not flat at the band edges). Strong neighbours raise it, as they do in WSJT-X.
float noiseFloor(const std::vector<float>& avg, int bin, float binHz) {
    // 16 bins: the eight tones of FT8
    const int around = (int)(250 / binHz), lo = std::max(bin - around, 1), hi = std::min(bin + 16 + around, (int)avg.size());
    if (hi - lo < 10) return 0;
    std::vector<float> part(avg.begin() + lo, avg.begin() + hi);
    const size_t tenth = part.size() / 10;
    std::nth_element(part.begin(), part.begin() + (long)tenth, part.end());
    // a window of one symbol without taper collects 4/3 of the noise of the waterfall's Hann window of two
    return 0.75f * part[tenth];
}

// SNR in 2500 Hz like WSJT-X: power at the tones the decoded message was sent with, against the noise floor.
int snrDb(const ftx_waterfall_t& wf, const ftx_candidate_t& c, const uint8_t* tones, int first, int last, float noise, float binHz, float toneLoss) {
    double sig = 0;
    int cnt = 0;
    for (int i = first; i < last; i++) {
        const int block = c.time_offset + i;
        if (block < 0 || block >= wf.num_blocks) continue;
        const size_t at = (((size_t)block * wf.time_osr + c.time_sub) * wf.freq_osr + c.freq_sub) * wf.num_bins + c.freq_offset + tones[i];
        sig += power(wf.mag[at]);
        cnt++;
    }
    if (cnt == 0 || noise <= 0) return -30;
    // the cell holds signal plus noise; noise bandwidth of the Hann window: 1.5 bins
    const double ratio = std::max(sig / cnt / noise - 1.0, 1e-3);
    const double snr = 10 * std::log10(ratio) + toneLoss - 10 * std::log10(2500.0 / (1.5 * binHz));
    return (int)std::lround(std::clamp(snr, -30.0, 60.0));
}
}  // namespace

// European VHF contests (type 5): both callsigns by their hash, report and serial number, locator of six characters,
// "<PA3XYZ> <G4ABC/P> R 590003 IO91NP". ft8_lib does not know it.
static bool unpackEuVhf(const uint8_t* p, std::string& text) {
    auto bits = [&](int at, int n) {
        uint32_t v = 0;
        for (int i = at; i < at + n; i++) v = v << 1 | (p[i / 8] >> (7 - i % 8) & 1u);
        return v;
    };
    uint32_t g = bits(49, 25);
    if (g >= 18u * 18 * 100 * 24 * 24) return false;
    char to[12], de[12], end[32], grid[7] = {};
    if (!lookupHash(FTX_CALLSIGN_HASH_12_BITS, bits(0, 12), to)) strcpy(to, "...");
    if (!lookupHash(FTX_CALLSIGN_HASH_22_BITS, bits(12, 22), de)) strcpy(de, "...");
    grid[5] = (char)('A' + g % 24); g /= 24;
    grid[4] = (char)('A' + g % 24); g /= 24;
    grid[3] = (char)('0' + g % 10); g /= 10;
    grid[2] = (char)('0' + g % 10); g /= 10;
    grid[1] = (char)('A' + g % 18);
    grid[0] = (char)('A' + g / 18);
    snprintf(end, sizeof end, " %u%04u %s", 52 + bits(35, 3), bits(38, 11), grid);
    text = std::string("<") + to + "> <" + de + ">" + (bits(34, 1) ? " R" : "") + end;
    return true;
}

bool Ft8Rx::unpack(const uint8_t* payload, std::string& text) {
    ftx_message_t msg = {};
    memcpy(msg.payload, payload, sizeof msg.payload);
    if (ftx_message_get_i3(&msg) == 5) return unpackEuVhf(payload, text);
    char t[FTX_MAX_MESSAGE_LENGTH + 1] = {0};
    ftx_message_offsets_t offsets;
    if (ftx_message_decode(&msg, &g_hashIf, t, &offsets) != FTX_MESSAGE_RC_OK) return false;
    text = t;
    return !text.empty() && text[0] != ' ';
}

void Ft8Rx::start(int mode) {
    std::lock_guard<std::mutex> d(decodeMtx_);
    std::lock_guard<std::mutex> l(mtx_);
    mode_ = mode;
    msk_.reset();
    fill_.clear();
    blocks_.clear();
    dec_.init(4, 95, 4500.f, 48000.f);  // 48 -> 12 kHz, flat to 3.3 kHz, down at 9 kHz where aliases start
    buf_.assign((size_t)(slotMs() * kRate / 1000), 0.f);
    pos_ = -1;
    hasReady_ = false;
    g_calls.clear();
}

bool Ft8Rx::feed(const float* audio48k, size_t n, int64_t utcMs) {
    std::lock_guard<std::mutex> l(mtx_);
    if (buf_.empty() || n == 0) return false;
    if (tmp_.size() < n / 4 + 1) tmp_.resize(n / 4 + 1);
    const long m = (long)dec_.process(audio48k, n, tmp_.data());
    if (mode_ == MSK144) return feedMsk(tmp_.data(), m, utcMs - m * 1000 / kRate);
    const long len = (long)buf_.size();
    const int64_t slot = slotMs();
    bool ready = false;
    auto finish = [&] {
        ready_.swap(buf_);
        readyStart_ = slotStart_;
        hasReady_ = ready = true;
        buf_.assign((size_t)len, 0.f);
        slotStart_ += slot;
        pos_ = 0;
    };
    // where the clock puts the first of these samples
    const int64_t firstMs = utcMs - m * 1000 / kRate;
    if (pos_ >= 0) {
        const long want = (long)((firstMs - slotStart_) * kRate / 1000);
        if (std::labs(want - pos_) > kRate / 5) {
            // a gap or a clock step inside the slot: go on at the right place, the slot may still
            // decode; anything bigger starts a new slot from the clock
            if (want > pos_ && want < len) pos_ = want;
            else if (want >= len && want < 2 * len) { finish(); pos_ = want - len; }
            else pos_ = -1;
        }
    }
    if (pos_ < 0) {
        slotStart_ = firstMs - ((firstMs % slot) + slot) % slot;
        pos_ = (long)((firstMs - slotStart_) * kRate / 1000);
        std::fill(buf_.begin(), buf_.end(), 0.f);
    }
    for (long i = 0; i < m;) {
        const long take = std::min(len - pos_, m - i);
        std::copy(tmp_.begin() + i, tmp_.begin() + i + take, buf_.begin() + pos_);
        pos_ += take;
        i += take;
        if (pos_ >= len) finish();
    }
    return ready;
}

bool Ft8Rx::feedMsk(const float* x, long n, int64_t firstMs) {
    const int64_t want = firstMs * (kRate / 1000);
    // lost samples or a clock step: a new block from here, the rest of the old one is dropped
    if (fill_.empty() || std::llabs(want - (fillStart_ + (int64_t)fill_.size())) > kRate / 5) {
        fill_.clear();
        fillStart_ = want;
    }
    fill_.insert(fill_.end(), x, x + n);
    bool ready = false;
    while (fill_.size() >= (size_t)msk144::kBlock) {
        if (blocks_.size() >= 50) blocks_.erase(blocks_.begin());  // 15 s behind: the phone does not keep up
        blocks_.push_back({fillStart_ / (kRate / 1000), std::vector<float>(fill_.begin(), fill_.begin() + msk144::kBlock)});
        fill_.erase(fill_.begin(), fill_.begin() + msk144::kStep);
        fillStart_ += msk144::kStep;
        ready = true;
    }
    return ready;
}

int64_t Ft8Rx::decodeMsk(std::vector<Message>& out) {
    std::vector<Block> blocks;
    {
        std::lock_guard<std::mutex> l(mtx_);
        blocks.swap(blocks_);
    }
    for (const Block& b : blocks)
        for (const msk144::Decode& d : msk_.block(b.audio.data())) out.push_back({d.snr, d.at + (float)(b.start - blocks[0].start) / 1000, d.freq, d.text});
    return blocks.empty() ? -1 : blocks[0].start;
}

int64_t Ft8Rx::decode(std::vector<Message>& out) {
    std::lock_guard<std::mutex> d(decodeMtx_);
    out.clear();
    std::vector<float> s;
    int64_t start;
    bool ft4;
    {
        std::unique_lock<std::mutex> l(mtx_);
        if (mode_ == MSK144) {
            l.unlock();
            return decodeMsk(out);
        }
        if (!hasReady_) return -1;
        s.swap(ready_);
        start = readyStart_;
        hasReady_ = false;
        ft4 = mode_ == FT4;
    }
    monitor_config_t cfg = {};
    cfg.f_min = 200;
    cfg.f_max = 3000;
    cfg.sample_rate = kRate;
    cfg.time_osr = kTimeOsr;
    cfg.freq_osr = kFreqOsr;
    cfg.protocol = ft4 ? FTX_PROTOCOL_FT4 : FTX_PROTOCOL_FT8;
    monitor_t mon;
    monitor_init(&mon, &cfg);
    const size_t skip = ft4 ? kFt4Skip : 0;
    for (size_t p = skip; p + (size_t)mon.block_size <= s.size(); p += (size_t)mon.block_size) monitor_process(&mon, s.data() + p);

    const std::vector<float> avg = averageSpectrum(s, mon.block_size);
    const float binHz = (float)kRate / mon.nfft;

    const ftx_waterfall_t& wf = mon.wf;
    std::vector<ftx_candidate_t> cands(kMaxCandidates);
    const int found = ftx_find_candidates(&wf, kMaxCandidates, cands.data(), kMinScore);
    std::vector<ftx_message_t> seen;
    for (int i = 0; i < found; i++) {
        const ftx_candidate_t& c = cands[(size_t)i];
        ftx_message_t msg;
        ftx_decode_status_t status;
        if (!ftx_decode_candidate(&wf, &c, kLdpcIterations, &msg, &status)) continue;
        // the same message is found at neighbouring times and frequencies: keep the first (best sync)
        if (std::any_of(seen.begin(), seen.end(), [&](const ftx_message_t& o) { return memcmp(o.payload, msg.payload, sizeof msg.payload) == 0; })) continue;
        seen.push_back(msg);
        char text[FTX_MAX_MESSAGE_LENGTH + 1] = {0};
        ftx_message_offsets_t offsets;
        if (ftx_message_decode(&msg, &g_hashIf, text, &offsets) != FTX_MESSAGE_RC_OK) continue;
        uint8_t tones[FT4_NN];
        if (ft4) ft4_encode(msg.payload, tones); else ft8_encode(msg.payload, tones);
        Message r;
        const float noise = noiseFloor(avg, (mon.min_bin + c.freq_offset) * wf.freq_osr + c.freq_sub, binHz);
        // FT4 sends a ramp symbol without power first and last
        r.snr = ft4 ? snrDb(wf, c, tones, 1, FT4_NN - 1, noise, binHz, kToneLossFt4) : snrDb(wf, c, tones, 0, FT8_NN, noise, binHz, kToneLossFt8);
        r.freq = (mon.min_bin + c.freq_offset + (float)c.freq_sub / wf.freq_osr) / mon.symbol_period;
        // the waterfall row of a symbol is the window that ends one symbol after its start
        r.dt = (c.time_offset - 1 + (float)c.time_sub / wf.time_osr) * mon.symbol_period + (float)skip / kRate - 0.5f;
        r.text = text;
        out.push_back(r);
    }
    monitor_free(&mon);
    return start;
}
