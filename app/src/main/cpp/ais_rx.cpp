// SPDX-License-Identifier: GPL-2.0-or-later
// AIS receiver, see ais_rx.h.
#include "ais_rx.h"
#include <algorithm>

AisRx::AisRx() {
    ch_[0].name = 'A';
    ch_[0].offset = 161975000.0 - kCenterHz;
    ch_[1].name = 'B';
    ch_[1].offset = 162025000.0 - kCenterHz;
    for (auto& c : ch_) {
        c.nco.setFreq(-c.offset, kInputRate);
        c.dec.init(6, 72, 8000.f, kInputRate);  // -> 48 kHz, AIS occupies about +-7 kHz
    }
}

void AisRx::reset() {
    std::lock_guard<std::mutex> l(mtx_);
    out_.clear();
    recent_.clear();
    afc_ = 0;
    // the channels: levels, discriminator, the slicers with a frame begun, the counters the
    // frames are timed with (the filters keep their taps and run in within a few samples)
    for (auto& c : ch_) {
        c.last = {1, 0};
        c.pwr = 1e-9f;
        c.noise = 1e-3f;
        c.dc = c.h1 = c.h2 = 0;
        for (auto& s : c.slicers) s = Slicer();
        c.phase = 0;
        c.sampleNo = c.strongSamples = 0;
    }
}

void AisRx::onSamples(const uint8_t* cu8, size_t nBytes) {
    size_t n = nBytes / 2;
    if (conv_.size() < n) conv_.resize(n);
    cu8ToComplex(cu8, conv_.data(), n);
    process(conv_.data(), n);
}

void AisRx::process(const cf* in, size_t n) {
    for (auto& c : ch_) runChannel(c, in, n);
}

// One AIS channel: mix to 0 Hz, decimate to 48 kHz (5 samples per 9600 bit/s symbol), FM
// discriminator, offset correction. Each sample goes to one of five slicers in turn, so one of
// them always samples near the bit centre without needing clock recovery.
void AisRx::runChannel(Channel& c, const cf* in, size_t n) {
    if (c.mix.size() < n) {
        c.mix.resize(n);
        c.base.resize(n / 6 + 16);
    }
    std::copy(in, in + n, c.mix.begin());
    c.nco.mix(c.mix.data(), n);
    size_t m = c.dec.process(c.mix.data(), n, c.base.data());
    for (size_t i = 0; i < m; i++) {
        cf z = c.base[i];
        // level and noise floor (the floor follows dips quickly, rises slowly)
        c.pwr += 0.02f * (std::norm(z) - c.pwr);
        if (c.pwr < c.noise) c.noise += 0.01f * (c.pwr - c.noise);
        else c.noise += 2e-6f * (c.pwr - c.noise);
        bool strong = c.pwr > 6.f * c.noise;
        if (strong) c.strongSamples++;

        cf d = z * std::conj(c.last);
        c.last = z;
        float f = dsp::fastAtan2(d.imag(), d.real());  // rad/sample, +-0.31 at 2.4 kHz deviation
        // frequency offset of the stick (ppm) learned from strong signals, plus a local DC tracker
        if (strong) {
            afc_ += 4e-4f * (f - afc_);
            afc_ = std::clamp(afc_, -1.5f, 1.5f);
            c.dc += (1.f / 150.f) * (f - afc_ - c.dc);
        } else {
            c.dc *= 0.99f;
        }
        float x = f - afc_ - c.dc;
        // short smoothing (about one third of a bit) against discriminator noise
        float y = (x + c.h1 + c.h2) / 3.f;
        c.h2 = c.h1;
        c.h1 = x;
        slicerBit(c, c.slicers[c.phase], y > 0 ? 1 : 0);
        c.phase = (c.phase + 1) % 5;
        c.sampleNo++;
    }
}

// HDLC layer per slicer: NRZI decoding, flag 0x7E detection, removal of stuffed zeros.
void AisRx::slicerBit(Channel& c, Slicer& s, int level) {
    int b = level == s.prevLevel ? 1 : 0;  // NRZI: no change = 1
    s.prevLevel = level;
    s.shift = (uint8_t)((s.shift >> 1) | (b << 7));
    if (s.shift == 0x7E) {
        // A frame counts only if the channel was mostly above the noise floor while it came in:
        // ten slicers on pure noise find a frame with a matching CRC-16 now and then.
        int64_t len = c.sampleNo - s.startSample;
        bool carried = len > 0 && 2 * (c.strongSamples - s.startStrong) >= len;
        if (s.inFrame && s.bits.size() >= 7 + 8 * 8 && carried) {
            s.bits.resize(s.bits.size() - 7);  // the closing flag's first bits went into the buffer
            frameDone(c, s.bits);
        }
        s.inFrame = true;
        s.startSample = c.sampleNo;
        s.startStrong = c.strongSamples;
        s.bits.clear();
        s.ones = 0;
        return;
    }
    if (!s.inFrame) return;
    if (b) {
        if (++s.ones > 6) { s.inFrame = false; return; }  // abort / noise
        s.bits.push_back(1);
    } else {
        if (s.ones == 5) { s.ones = 0; return; }  // stuffed zero
        s.ones = 0;
        s.bits.push_back(0);
    }
    if (s.bits.size() > 1200) s.inFrame = false;
}

// Packs the bits, checks the CRC (residue 0xF0B8 means OK) and drops duplicates that a
// neighbouring slicer phase decoded as well.
void AisRx::frameDone(Channel& c, const std::vector<uint8_t>& bits) {
    if (bits.size() % 8) return;
    size_t nb = bits.size() / 8;
    std::vector<uint8_t> bytes(nb);
    for (size_t k = 0; k < nb; k++) {
        uint8_t v = 0;
        for (int i = 0; i < 8; i++) v |= bits[8 * k + i] << i;  // LSB first
        bytes[k] = v;
    }
    uint16_t crc = 0xFFFF;
    for (uint8_t v : bytes) {
        crc ^= v;
        for (int i = 0; i < 8; i++) crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
    }
    if (crc != 0xF0B8) {
        if (nb >= 20) badCrc_++;
        return;
    }
    bytes.resize(nb - 2);
    // bytes now hold the AIS message packed MSB first (HDLC sent each octet LSB first)
    uint32_t h = 2166136261u;
    for (uint8_t v : bytes) h = (h ^ v) * 16777619u;
    std::lock_guard<std::mutex> l(mtx_);
    while (!recent_.empty() && c.sampleNo - recent_.front().sample > 48000) recent_.pop_front();
    for (auto& r : recent_)
        if (r.ch == c.name && r.hash == h && c.sampleNo - r.sample < 2000) return;  // other slicer phase
    recent_.push_back({c.name, c.sampleNo, h});
    good_++;
    if (out_.size() < 500) out_.push_back({c.name, 10.f * std::log10(c.pwr + 1e-12f), std::move(bytes)});
}

// Returns and clears the frames received since the last call (polled from Kotlin).
std::vector<AisRx::Frame> AisRx::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Frame> v(out_.begin(), out_.end());
    out_.clear();
    return v;
}
