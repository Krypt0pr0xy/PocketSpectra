// SPDX-License-Identifier: GPL-2.0-or-later
// ACARS receiver, see acars_rx.h.
#include "acars_rx.h"
#include <algorithm>

namespace {
constexpr float kSps = 10.f;  // 24 kHz / 2400 bit/s

// CRC-16/KERMIT step (CCITT polynomial, reflected). Over message + CRC the result is 0.
uint16_t crcUpdate(uint16_t crc, uint8_t b) {
    crc ^= b;
    for (int i = 0; i < 8; i++) crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
    return crc;
}
}  // namespace

// Default: the four European ACARS channels around 131.675 MHz.
AcarsRx::AcarsRx() {
    setChannels(131675000, {131525000, 131725000, 131825000, 131850000});
}

// Builds one demodulator chain per channel; all of them run on the same 960 kS/s stream.
std::vector<int64_t> AcarsRx::channels() {
    std::lock_guard<std::mutex> l(cfgMtx_);
    std::vector<int64_t> f;
    for (auto& c : ch_) f.push_back(c.freq);
    return f;
}

void AcarsRx::setChannels(int64_t center, const std::vector<int64_t>& freqs) {
    std::lock_guard<std::mutex> l(cfgMtx_);
    center_ = center;
    ch_.clear();
    ch_.resize(std::min<size_t>(freqs.size(), kMaxChannels));
    for (size_t i = 0; i < ch_.size(); i++) {
        auto& c = ch_[i];
        c.freq = freqs[i];
        c.nco.setFreq(-(double)(freqs[i] - center), kInputRate);
        c.dec1.init(20, 128, 8000.f, kInputRate);   // -> 48 kHz
        c.chan.init(1, 63, 4500.f, 48000.f);        // AM channel, MSK audio reaches ~3.6 kHz
        c.tone.setFreq(-1800.0, 48000.0);
        c.audio.init(2, 160, 1400.f, 48000.f);       // tones at +-600 Hz -> 24 kHz
        for (int h = 0; h < 2; h++) {
            c.dec[h].hyp = h;
            reset(c.dec[h]);
        }
    }
}

void AcarsRx::onSamples(const uint8_t* cu8, size_t nBytes) {
    size_t n = nBytes / 2;
    if (conv_.size() < n) conv_.resize(n);
    cu8ToComplex(cu8, conv_.data(), n);
    process(conv_.data(), n);
}

void AcarsRx::process(const cf* in, size_t n) {
    std::lock_guard<std::mutex> l(cfgMtx_);
    for (auto& c : ch_) runChannel(c, in, n);
}

// One channel: AM demodulation, then the MSK audio (1200/2400 Hz) is shifted by -1800 Hz so the
// two tones sit at -600/+600 Hz; the sign of the FM discriminator then gives the tone.
void AcarsRx::runChannel(Channel& c, const cf* in, size_t n) {
    if (c.mix.size() < n) {
        c.mix.resize(n);
        c.a48.resize(n / 20 + 16);
        c.f48.resize(n / 20 + 16);
        c.aud.resize(n / 20 + 16);
        c.bb.resize(n / 40 + 16);
    }
    std::copy(in, in + n, c.mix.begin());
    c.nco.mix(c.mix.data(), n);
    size_t m = c.dec1.process(c.mix.data(), n, c.a48.data());
    m = c.chan.process(c.a48.data(), m, c.f48.data());
    for (size_t i = 0; i < m; i++) {
        float e = std::abs(c.f48[i]);
        float p = e * e;
        c.level += 0.001f * (p - c.level);
        if (c.level < c.noise) c.noise += 0.01f * (c.level - c.noise);
        else c.noise += 1e-6f * (c.level - c.noise);
        // AM audio: envelope without its DC (carrier), roughly normalised
        c.dc += 0.002f * (e - c.dc);
        float x = e - c.dc;
        c.agc += 0.0005f * (std::fabs(x) - c.agc);
        c.aud[i] = cf(x / (c.agc + 1e-9f), 0.f);
    }
    c.tone.mix(c.aud.data(), m);
    size_t k = c.audio.process(c.aud.data(), m, c.bb.data());
    bool carrier = c.level > 4.f * c.noise;
    for (size_t i = 0; i < k; i++) {
        cf z = c.bb[i];
        cf d = z * std::conj(c.last);
        c.last = z;
        float f = dsp::fastAtan2(d.imag(), d.real());  // > 0: 2400 Hz, < 0: 1200 Hz
        c.ph += 1.f;
        c.acc += f;
        // bit clock: tone changes (zero crossings of f) happen at bit boundaries
        if (carrier && ((f > 0) != (c.prevF > 0)) && std::fabs(f - c.prevF) > 1e-6f) {
            float frac = f / (f - c.prevF);           // part of this sample after the crossing
            float e = c.ph - frac;                     // boundary should be at ph == 0 (mod sps)
            if (e > kSps / 2) e -= kSps;
            c.ph -= 0.12f * e;
        }
        c.prevF = f;
        if (c.ph >= kSps) {
            c.ph -= kSps;
            int tone = c.acc > 0 ? 1 : 0;
            c.acc = 0;
            for (auto& d : c.dec) bit(c, d, tone);
        }
    }
}

void AcarsRx::reset(Decoder& d) {
    d.state = 0;
    d.nbits = 0;
    d.raw.clear();
}

// Bit layer: differential decoding, then search for SYN (0x16) also inverted, which fixes the
// polarity of the decoder.
void AcarsRx::bit(Channel& c, Decoder& d, int tone) {
    int r = d.prevBit ^ tone ^ d.hyp;  // MSK: the tone tells whether the data bit changed
    d.prevBit = r;
    int b = r ^ (d.invert ? 1 : 0);
    d.shift = (uint8_t)((d.shift >> 1) | (b << 7));  // LSB first
    if (d.state == 0) {
        if (d.shift == 0x16) {
            d.state = 1;
            d.nbits = 0;
        } else if (d.shift == (uint8_t)~0x16) {
            d.invert = !d.invert;
            d.shift = 0x16;
            d.state = 1;
            d.nbits = 0;
        }
        return;
    }
    if (++d.nbits < 8) return;
    d.nbits = 0;
    byte(c, d, d.shift);
}

// Byte layer as a small state machine: SYN SYN SOH <text> ETX|ETB <CRC lo> <CRC hi>.
void AcarsRx::byte(Channel& c, Decoder& d, uint8_t b) {
    switch (d.state) {
        case 1:  // second SYN
            if (b == 0x16) d.state = 2;
            else if (b == (uint8_t)~0x16) { d.invert = !d.invert; d.state = 2; }
            else reset(d);
            break;
        case 2:  // SOH
            if (b == 0x01) { d.state = 3; d.raw.clear(); }
            else if (b != 0x16) reset(d);
            break;
        case 3:  // text up to ETX / ETB
            d.raw.push_back(b);
            if (b == 0x83 || b == 0x97) d.state = 4;
            else if (d.raw.size() > 250) reset(d);
            break;
        case 4:
            d.crc[0] = b;
            d.state = 5;
            break;
        case 5: {
            d.crc[1] = b;
            uint16_t crc = 0;
            for (uint8_t v : d.raw) crc = crcUpdate(crc, v);
            crc = crcUpdate(crc, d.crc[0]);
            crc = crcUpdate(crc, d.crc[1]);
            if (crc != 0 || d.raw.size() < 13) {
                if (d.raw.size() >= 13) badCrc_++;
                reset(d);
                break;
            }
            Message msg;
            msg.freq = c.freq;
            msg.levelDb = 10.f * std::log10(c.level + 1e-12f);
            msg.more = d.raw.back() == 0x97;
            msg.parityErrors = 0;
            for (size_t i = 0; i + 1 < d.raw.size(); i++) {
                if ((__builtin_popcount(d.raw[i]) & 1) == 0) msg.parityErrors++;
                msg.bytes.push_back(d.raw[i] & 0x7F);
            }
            reset(d);
            std::lock_guard<std::mutex> l(mtx_);
            // both bit conventions cannot pass the CRC with the same bytes, but stay safe
            for (auto& o : out_)
                if (o.freq == msg.freq && o.bytes == msg.bytes) return;
            if (out_.size() < 300) out_.push_back(std::move(msg));
            break;
        }
        default:
            reset(d);
    }
}

std::vector<AcarsRx::Message> AcarsRx::poll() {
    std::lock_guard<std::mutex> l(mtx_);
    std::vector<Message> v(out_.begin(), out_.end());
    out_.clear();
    return v;
}

// Signal-to-noise ratio per channel in dB, shown as level bars in the ACARS screen.
std::vector<float> AcarsRx::levels() {
    std::lock_guard<std::mutex> l(cfgMtx_);
    std::vector<float> v;
    for (auto& c : ch_) v.push_back(10.f * std::log10(c.level / (c.noise + 1e-12f) + 1e-12f));
    return v;
}
