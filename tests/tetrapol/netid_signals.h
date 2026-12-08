// SPDX-License-Identifier: GPL-2.0-or-later
// Shared by the network display host tests (tetrapol, p25): the other digital signals the test
// tree can make, as u8 I/Q at 240 kS/s the way the stick delivers them, and a receiver that runs
// every decoder of the app on one signal: the network displays (TETRA, Tetrapol, P25 where built)
// on AnalogRx's complex channel samples and DMR, dPMR, D-STAR, System Fusion and M17 on its
// discriminator. Each decoder must stay silent on the signals that are not its own.
#pragma once
#include "dv_signal.h"
#include "dstar_tx.h"
#include "ysf_tx.h"
#include "m17_tx.h"
#include "dstar.h"
#include "ysf.h"
#include "m17.h"
#include "tetra.h"
#include "tetrapol.h"
#ifdef NETID_P25
#include "p25.h"
#endif
#include <complex>
#include <map>
#include <string>

namespace netid {

// 48 kHz deviation -> 240 kHz by linear interpolation
inline std::vector<double> up5(const std::vector<double>& d48) {
    std::vector<double> y;
    y.reserve(d48.size() * 5);
    for (size_t i = 0; i + 1 < d48.size(); i++)
        for (int k = 0; k < 5; k++) y.push_back(d48[i] + (d48[i + 1] - d48[i]) * k / 5.0);
    return y;
}

// A TETRA main carrier as the TETRA host test builds it, shortened: every timeslot a
// synchronization burst (SYNC coded with TetraDecoder's own coder) with random bits around it,
// pi/4-DQPSK, root raised cosine 0.35, 18 kSym/s -> u8 I/Q at 240 kS/s, carrier at kOff
inline std::vector<uint8_t> tetraIq(double seconds, float noise, std::mt19937& rng) {
    std::vector<uint8_t> pdu;
    auto put = [&](long v, int n) { for (int i = n - 1; i >= 0; i--) pdu.push_back((uint8_t)((v >> i) & 1)); };
    put(3, 4); put(17, 6); put(0, 2); put(18, 5); put(7, 6); put(0, 8); put(262, 10); put(1001, 14); put(2, 2); put(1, 2); put(1, 1);
    const std::vector<uint8_t> sb = TetraDecoder::encodeBlock(pdu, 0);
    const int nSlots = (int)(seconds * 18000 / 255);
    std::vector<std::complex<double>> sym;
    double ph = 0.3;
    for (int s = 0; s < nSlots; s++) {
        std::vector<uint8_t> b(510);
        for (auto& v : b) v = (uint8_t)(rng() & 1);
        std::copy(sb.begin(), sb.end(), b.begin() + 94);
        for (int i = 0; i < 38; i++) b[214 + (size_t)i] = TetraDecoder::kSyncSeq[i];
        for (int j = 0; j < 255; j++) {
            int b1 = b[2 * (size_t)j], b2 = b[2 * (size_t)j + 1];
            int d = b1 == 0 ? (b2 == 0 ? 1 : 3) : (b2 == 1 ? 5 : 7);
            ph += d * M_PI / 4;
            sym.push_back(std::polar(1.0, ph));
        }
    }
    auto rrc = [](double t) {
        const double a = 0.35;
        if (std::fabs(t) < 1e-9) return 1 - a + 4 * a / M_PI;
        if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-6)
            return a / std::sqrt(2.0) * ((1 + 2 / M_PI) * std::sin(M_PI / (4 * a)) + (1 - 2 / M_PI) * std::cos(M_PI / (4 * a)));
        return (std::sin(M_PI * t * (1 - a)) + 4 * a * t * std::cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - 16 * a * a * t * t));
    };
    const double sps = kFs / 18000;
    const size_t ns = (size_t)(sym.size() * sps) + 200;
    std::vector<std::complex<double>> bb(ns);
    for (size_t s = 0; s < sym.size(); s++) {
        double c = 100 + s * sps;
        for (long i = (long)(c - 8 * sps); i <= (long)(c + 8 * sps); i++)
            if (i >= 0 && i < (long)ns) bb[(size_t)i] += sym[s] * rrc((i - c) / sps);
    }
    std::normal_distribution<double> nd(0, noise);
    std::vector<uint8_t> cu8(2 * ns);
    for (size_t i = 0; i < ns; i++) {
        std::complex<double> x = bb[i] * 0.25 * std::polar(1.0, 2 * M_PI * kOff * (double)i / kFs);
        cu8[2 * i] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (x.real() + nd(rng))), 0, 255);
        cu8[2 * i + 1] = (uint8_t)std::clamp((int)lrint(127.4 + 100 * (x.imag() + nd(rng))), 0, 255);
    }
    return cu8;
}

// The other FM signals of the test tree as deviation at kFs
inline std::vector<double> dstarDev(std::mt19937& rng) {
    DstarTx tx;
    tx.rng.seed(rng());
    tx.bitSync(); tx.frameSync();
    tx.sendHeader(DstarTx::header("DB0XYZ G", "DB0XYZ B", "CQCQCQ  ", "N0CALL  ", "ID51", 0x40));
    size_t at = 0;
    tx.superframes(8, {}, &at);
    tx.end();
    return gmsk(tx.bits, kFs);
}
inline std::vector<double> ysfDev(std::mt19937& rng) {
    YsfTx tx;
    tx.rng.seed(rng());
    tx.call(YsfTx::Call{"ALL       ", "N0CALL    ", "DB0XYZ    ", "DB0ABC    "}, 2, 24);
    return c4fm(tx.sym, kFs);
}
inline std::vector<double> m17Dev(std::mt19937& rng) {
    m17tx::Lsf l("@ALL", "N0CALL", m17tx::streamType(2, 0));
    std::vector<std::array<uint8_t, 16>> frames(60);
    for (auto& f : frames) for (auto& b : f) b = (uint8_t)rng();
    return up5(m17tx::baseband(m17tx::transmission(l, frames)));
}
// tests/dmr/dmr_test --samples writes discriminator samples at 48 kHz, 1.0 = 10 kHz
inline std::vector<double> dmrDev(const std::string& path) {
    std::vector<double> d;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return d;
    float v;
    while (fread(&v, 4, 1, f) == 1) d.push_back(v * 10000.0);
    fclose(f);
    return up5(d);
}

// What every decoder made of one signal
struct Heard {
    long long tetrapolSyncs = 0, tetrapolFrames = 0, tetrapolSysinfos = 0;
    bool tetrapolLocked = false, tetrapolCell = false;
    long tetraBursts = 0;
    bool tetraCell = false;
#ifdef NETID_P25
    long long p25Syncs = 0, p25Nids = 0;
    bool p25Locked = false, p25Site = false;
#endif
    long dmrSyncs = 0, dpmrSyncs = 0, dstarSyncs = 0, ysfSyncs = 0, m17Syncs = 0;
    size_t dmrEv = 0, dpmrEv = 0, dstarEv = 0, ysfEv = 0, m17Ev = 0;
};

// u8 I/Q at kFs (carrier at kOff) -> AnalogRx NFM 12.5 kHz (Tetrapol, P25, DMR, dPMR, D-STAR, YSF,
// M17) and AnalogRx AM 25 kHz (TETRA, as the app runs it)
inline Heard listen(const std::vector<uint8_t>& cu8) {
    AudioOut ao1, ao2;
    AnalogRx rx(ao1), rxT(ao2);
    TetrapolDecoder tp;
    TetraDecoder te;
    DstarDecoder ds;
    YsfDecoder ys;
    M17Decoder m17;
#ifdef NETID_P25
    P25Decoder p25;
#endif
    Heard h;
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(kOff);
    rx.setDemod(Demod::NFM, 12500);
    rx.setSquelch(-200.f);
    rx.setIqSink([&](const std::complex<float>* p, size_t n) {
        tp.feed(p, n);
#ifdef NETID_P25
        p25.feed(p, n);
#endif
    });
    rx.setSignallingSink([&](const float* x, size_t n) { ds.feed(x, n); ys.feed(x, n); m17.feed(x, n); });
    rx.setDmrDecoder(true);
    rx.setDpmrDecoder(true);
    rxT.setInputRate(AnalogRx::kNarrowRate);
    rxT.setOffset(kOff);
    rxT.setDemod(Demod::AM, 25000);
    rxT.setSquelch(-200.f);
    rxT.setIqSink([&](const std::complex<float>* p, size_t n) { te.feed(p, n); });
    for (size_t i = 0; i < cu8.size(); i += 16384) {
        const size_t n = std::min<size_t>(16384, cu8.size() - i);
        rx.onSamples(cu8.data() + i, n);
        rxT.onSamples(cu8.data() + i, n);
        h.dmrEv += rx.dmr.poll().size();
        h.dpmrEv += rx.dpmr.poll().size();
        h.dstarEv += ds.poll().size();
        h.ysfEv += ys.poll().size();
        h.m17Ev += m17.poll().size();
        h.tetrapolLocked |= tp.stats().locked;
        h.tetrapolCell |= tp.cell().valid;
        h.tetraCell |= te.cell().valid;
#ifdef NETID_P25
        h.p25Locked |= p25.stats().locked;
        h.p25Site |= p25.site().valid;
#endif
    }
    auto st = tp.stats();
    h.tetrapolSyncs = st.syncs;
    h.tetrapolFrames = st.frames;
    h.tetrapolSysinfos = st.sysinfos;
    h.tetraBursts = te.stats().bursts;
#ifdef NETID_P25
    h.p25Syncs = p25.stats().syncs;
    h.p25Nids = p25.stats().nids;
#endif
    h.dmrSyncs = rx.dmr.syncs();
    h.dpmrSyncs = rx.dpmr.syncs();
    h.dstarSyncs = ds.syncs();
    h.ysfSyncs = ys.syncs();
    h.m17Syncs = m17.syncs();
    return h;
}

}  // namespace netid
