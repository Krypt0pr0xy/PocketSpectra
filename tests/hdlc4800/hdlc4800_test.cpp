// SPDX-License-Identifier: GPL-2.0-or-later
// HDLC 4800 data recogniser host test: own transmitter (hdlc4800_tx.h) as u8 I/Q at 240 kS/s ->
// AnalogRx NFM 12.5 kHz -> complex channel samples -> Hdlc4800Decoder, as the app runs it.
//   - building blocks: the FCS against the packet test transmitter's bit-by-bit X.25 FCS, bit
//     errors always caught, the deframer on stuffed frames, the frame grid,
//   - a continuous downlink with a frame every 60 ms (10, 17, 34 octets, phase modulation, 68
//     degrees): every frame counted once, lengths, 60 ms grid, frames per second, SNR; carrier
//     offset, clock error, other phase steps, frames with a wrong FCS,
//   - uplink bursts on a 60 ms grid from many senders (offsets, levels, fades),
//   - frequency modulation (FSK) of the same frames, frames at random times (no grid),
//   - a frame every 30 ms and 4-octet frames back to back (about 120 a second): every frame, the rate,
//   - one good frame alone is not counted, two within 60 s are; a sparse uplink (a burst every
//     11-20 s) reads «sparse» from its second frame on,
//   - a table over the SNR,
//   - noise alone, a bare carrier, analog FM, POCSAG, AFSK 1200 packet, 9600 Bd G3RUH packet,
//     MPT1327, D-STAR, System Fusion, M17, dPMR, P25, Tetrapol, TETRA and DMR give no frame,
//   - samples stopping (stalled stick), random input with NaN and infinity.
// Usage: hdlc4800_test [--noise seconds] [--fuzz seconds (550 blocks each)] [dmr.f32 ...]
#include "dv_signal.h"
#include "hdlc4800.h"
#include "hdlc4800_tx.h"
#include "mpt1327_tx.h"
#include "netid_signals.h"
#include "p25_tx.h"
#include "tetrapol_tx.h"
#include <chrono>
#include <thread>

static std::mt19937 rng(4800);
using St = Hdlc4800Decoder::Stats;

struct Rx {
    St st;
    bool everRecognised = false, everSparse = false;
    std::vector<std::pair<double, int>> states;  // (s, 0 nothing / 1 recognised / 2 sparse) after each block
};

// u8 I/Q at `rate` -> AnalogRx NFM 12.5 kHz -> Hdlc4800Decoder
static Rx receive(const std::vector<uint8_t>& cu8, int rate = (int)kFs, double off = kOff) {
    AudioOut ao;
    AnalogRx rx(ao);
    Hdlc4800Decoder dec;
    rx.setInputRate(rate);
    rx.setOffset(off);
    rx.setDemod(Demod::NFM, 12500);
    rx.setSquelch(-200.f);
    rx.setIqSink([&](const std::complex<float>* p, size_t n) { dec.feed(p, n); });
    Rx r;
    for (size_t i = 0; i < cu8.size(); i += 16384) {
        rx.onSamples(cu8.data() + i, std::min<size_t>(16384, cu8.size() - i));
        const St s = dec.stats();
        r.everRecognised |= s.recognised;
        r.everSparse |= s.sparse;
        r.states.push_back({(i + 16384) / 2.0 / rate, s.recognised ? 1 : s.sparse ? 2 : 0});
    }
    r.st = dec.stats();
    return r;
}

static Rx receiveBursts(const std::vector<htx::Burst>& b, double seconds, double snrDb, double amp = 0.5) {
    return receive(htx::render(b, seconds, kFs, kOff, htx::sigmaFor(snrDb, amp, kFs), rng));
}

static bool sameLengths(const St& st, const htx::Sent& s) {
    long long want[Hdlc4800Decoder::kLenBins] = {};
    for (int l : s.lengths) want[std::min(l, Hdlc4800Decoder::kLenBins - 1)]++;
    for (int i = 0; i < Hdlc4800Decoder::kLenBins; i++) if (st.lengths[i] != want[i]) return false;
    return st.minOctets == s.minOctets() && st.maxOctets == s.maxOctets();
}

static void constants() {
    printf("-- Bausteine\n");
    int wrong = 0, missed = 0, deframed = 0;
    for (int i = 0; i < 2000; i++) {
        htx::Bytes f = htx::randomFrame(4 + (int)(rng() % 60), rng);
        if (i % 4 == 0) std::fill(f.begin(), f.end(), 0xFF);  // the most stuffing
        htx::Bytes g = f;
        ptx::appendFcs(g);
        if (!HdlcDeframer::fcsOk(g.data(), g.size())) wrong++;
        for (int e = 1; e <= 3; e++) {
            htx::Bytes h = g;
            for (int k = 0; k < e; k++) h[rng() % h.size()] ^= (uint8_t)(1 << (rng() % 8));
            if (h != g && HdlcDeframer::fcsOk(h.data(), h.size())) missed++;
        }
        HdlcDeframer d(Hdlc4800Decoder::kMaxOctets);
        int frames = 0;
        for (int b : htx::frameBits(f))
            if (d.bit(b) == HdlcDeframer::Frame) { frames++; if (d.frame() == g) deframed++; }
        if (frames != 1) wrong++;
    }
    CHECK(wrong == 0 && deframed == 2000, "FCS wie die X.25-Prüfsumme des Paket-Testsenders, Rahmen durch das Entstopfen (2000 Rahmen, %d falsch, %d gleich)", wrong, deframed);
    CHECK(missed == 0, "1 bis 3 Bitfehler immer erkannt (%d nicht)", missed);

    std::vector<double> iv;
    for (int i = 0; i < 40; i++) iv.push_back(60.0 * (i % 7 == 3 ? 2 : 1) + (i % 3 - 1) * 0.4);
    const float g = Hdlc4800Decoder::gridPeriod(iv);
    CHECK(std::fabs(g - 60) < 0.1, "Raster 60 ms aus Abständen von 60 und 120 ms (±0,4 ms): %.2f ms", g);
    std::vector<double> some(iv.begin(), iv.begin() + Hdlc4800Decoder::kMinIntervals - 1);
    CHECK(Hdlc4800Decoder::gridPeriod(some) == 0, "zu wenige Abstände: kein Raster");
    std::uniform_real_distribution<double> ud(20, 400);
    int found = 0;
    for (int t = 0; t < 2000; t++) {
        std::vector<double> r;
        for (int i = 0; i < Hdlc4800Decoder::kMinIntervals + (t % 50); i++) r.push_back(ud(rng));
        if (Hdlc4800Decoder::gridPeriod(r) > 0) found++;
    }
    CHECK(found == 0, "zufällige Abstände (2000 Versuche): %d Raster gefunden", found);
}

static void downlink() {
    printf("-- Dauerträger, alle 60 ms ein Rahmen (Phasenmodulation 68°)\n");
    struct Case { const char* name; double ferr, ppm, step, snr; };
    const Case cases[] = {
        {"30 dB", 0, 0, 68.3, 30}, {"Ablage +1,5 kHz", 1500, 0, 68.3, 30}, {"Ablage −1,5 kHz", -1500, 0, 68.3, 30},
        {"Takt +100 ppm", 300, 100, 68.3, 30}, {"Takt −100 ppm", 300, -100, 68.3, 30}, {"Phasenschritt 40°", 0, 0, 40, 30},
        {"Phasenschritt 110°", 0, 0, 110, 30}, {"umgekehrte Phase", 0, 0, -68.3, 30},
    };
    for (const Case& c : cases) {
        htx::Sent s;
        htx::Burst b = htx::downlink(20, s, rng);
        b.ferr = c.ferr;
        b.clockPpm = c.ppm;
        b.stepDeg = c.step;
        Rx r = receiveBursts({b}, 20, c.snr);
        CHECK(r.st.frames == s.frames && sameLengths(r.st, s) && std::fabs(r.st.gridMs - 60) < 0.1 && r.st.recognised &&
                  r.st.modulation == Hdlc4800Decoder::ModPhase,
              "%s: %lld/%d Rahmen, %d–%d Oktette, Raster %.2f ms, %.1f/s, SNR %.1f dB", c.name, r.st.frames, s.frames, r.st.minOctets,
              r.st.maxOctets, r.st.gridMs, r.st.perSecond, r.st.snrDb);
    }
    {
        htx::Sent s;
        htx::Burst b = htx::downlink(20, s, rng, 60, 5);
        Rx r = receiveBursts({b}, 20, 30);
        CHECK(r.st.frames == s.frames && sameLengths(r.st, s), "jeder fünfte Rahmen mit falscher FCS (drei Bits): %lld gezählt, %d richtige gesendet", r.st.frames, s.frames);
    }
    {
        htx::Sent s;
        htx::Burst b = htx::downlink(20, s, rng);
        Rx r = receiveBursts({b}, 20, 20);
        const double rate = s.frames / 19.9;
        CHECK(r.st.frames == s.frames && std::fabs(r.st.perSecond - rate) < 1.5 && std::fabs(r.st.snrDb - 20) < 3,
              "20 dB: %lld/%d Rahmen, %.1f Rahmen/s (gesendet %.1f), SNR gemessen %.1f dB (gewählt 20 dB, in 12,5 kHz)", r.st.frames, s.frames,
              r.st.perSecond, rate, r.st.snrDb);
    }
}

static void rates() {
    printf("-- Hohe Rahmenraten\n");
    {
        htx::Sent s;
        htx::Burst b = htx::downlink(20, s, rng, 30);
        Rx r = receiveBursts({b}, 20, 30);
        const double rate = s.frames / 19.9;
        CHECK(r.st.frames == s.frames && sameLengths(r.st, s) && std::fabs(r.st.perSecond - rate) < 1.0 && std::fabs(r.st.gridMs - 30) < 0.1,
              "alle 30 ms ein Rahmen: %lld/%d Rahmen, %.1f Rahmen/s (gesendet %.1f/s), Raster %.2f ms", r.st.frames, s.frames, r.st.perSecond, rate, r.st.gridMs);
    }
    {
        // frames of 4 octets back to back for 12 s: the counter's window (10 s) full at the highest rate
        const int n = 1300;
        htx::Burst b = htx::backToBack(0.1, n, 4, rng);
        const double secs = b.bits.size() / htx::kBitRate;
        Rx r = receiveBursts({b}, secs + 0.3, 30);
        const double rate = (n - 1) / ((b.bits.size() - 64.0) / htx::kBitRate);
        CHECK(r.st.frames == n && r.st.minOctets == 4 && r.st.maxOctets == 4 && std::fabs(r.st.perSecond - rate) < rate * 0.03,
              "Rahmen zu 4 Oktetten dicht an dicht: %lld/%d Rahmen, %.1f Rahmen/s (gesendet %.1f/s)", r.st.frames, n, r.st.perSecond, rate);
    }
}

// A good frame counts only with a second one within 60 s: one alone (a wrong frame on noise looks
// like that) is not counted, two 40 s apart are
static void confirmation() {
    printf("-- Einzelner Rahmen\n");
    Rx one = receiveBursts({htx::uplinkBurst(2, 18, rng)}, 20, 30);
    CHECK(one.st.frames == 0 && !one.everRecognised && !one.everSparse, "ein Rahmen allein in 20 s: %lld gezählt", one.st.frames);
    Rx two = receiveBursts({htx::uplinkBurst(2, 18, rng), htx::uplinkBurst(42, 12, rng)}, 43, 30);
    CHECK(two.st.frames == 2 && two.st.minOctets == 12 && two.st.maxOctets == 18 && !two.everRecognised,
          "zwei Rahmen 40 s auseinander: %lld gezählt (%d und %d Oktette), nicht erkannt (2 in 10 s nötig)", two.st.frames, two.st.minOctets, two.st.maxOctets);
}

// A sparse uplink as heard live on 414 MHz: one burst every 11-20 s on the 60 ms grid, at
// different levels. Never 2 frames in 10 s (not «recognised»), but from the second frame on the
// display must say «sparse» all the time, and every frame counts
static void sparseUplink() {
    printf("-- Dünne Verbindung (ein Burst alle 11–20 s)\n");
    std::uniform_real_distribution<double> u(0, 1);
    std::vector<htx::Burst> bursts;
    std::vector<double> ends;
    int slot = 50;
    while (slot * 0.060 < 100) {
        htx::Burst b = htx::uplinkBurst(slot * 0.060, 17 + (int)(rng() % 3), rng);
        b.ferr = 300 + (u(rng) - 0.5) * 450;
        b.amp = 0.5 * std::pow(10.0, -(u(rng) * 15) / 20);  // 20 to 35 dB
        b.phase0 = u(rng) * 2 * M_PI;
        ends.push_back(b.start + b.bits.size() / htx::kBitRate);
        bursts.push_back(b);
        slot += (int)((11 + u(rng) * 9) / 0.060);
    }
    const double secs = ends.back() + 2;
    Rx r = receive(htx::render(bursts, secs, kFs, kOff, htx::sigmaFor(35, 0.5, kFs), rng));
    int shown = 0, after = 0;
    for (auto& [t, s] : r.states)
        if (t > ends[1] + 0.05) { after++; if (s == 2) shown++; }
    CHECK(r.st.frames == (long long)bursts.size() && !r.everRecognised && shown == after && r.st.sparse,
          "%lld/%zu Rahmen in %.0f s, nie «erkannt», ab dem zweiten Rahmen «vereinzelt» in %d von %d Ablesungen", r.st.frames, bursts.size(), secs,
          shown, after);
}

static void frequencyModulation() {
    printf("-- Frequenzmodulation (FSK) derselben Rahmen\n");
    for (double dev : {1200.0, 2000.0}) {
        htx::Sent s;
        htx::Burst b = htx::downlink(20, s, rng);
        b.fskDev = dev;
        b.ferr = 400;
        Rx r = receiveBursts({b}, 20, 20);
        CHECK(r.st.frames == s.frames && sameLengths(r.st, s) && std::fabs(r.st.gridMs - 60) < 0.1 && r.st.modulation == Hdlc4800Decoder::ModFrequency &&
                  r.st.minSnrDb - 2 <= 20 && r.st.maxSnrDb + 2 >= 20 && std::fabs(r.st.snrDb - 20) < 6,
              "Hub ±%.0f Hz, 20 dB: %lld/%d Rahmen, Raster %.2f ms, als %s erkannt, SNR %.1f dB (%.1f … %.1f; auf dem FM-Pfad grob)", dev, r.st.frames,
              s.frames, r.st.gridMs, r.st.modulation == Hdlc4800Decoder::ModFrequency ? "FM" : "PM", r.st.snrDb, r.st.minSnrDb, r.st.maxSnrDb);
    }
}

static void uplink() {
    printf("-- Bursts im 60-ms-Raster von vielen Sendern\n");
    std::vector<htx::Burst> bursts;
    htx::Sent s;
    std::uniform_real_distribution<double> u(0, 1);
    for (int slot = 2; slot < 30 * 1000 / 60 - 2; slot++) {
        if (u(rng) > 0.3) continue;
        const int len = 17 + (int)(rng() % 3);
        htx::Burst b = htx::uplinkBurst(slot * 0.060 + (u(rng) - 0.5) * 0.001, len, rng);
        b.ferr = 300 + (u(rng) - 0.5) * 450;
        b.amp = 0.5 * std::pow(10.0, -(u(rng) * 23) / 20);  // 20 to 43 dB
        b.fadeDb = -u(rng) * 10;
        b.phase0 = u(rng) * 2 * M_PI;
        bursts.push_back(b);
        s.frames++;
        s.lengths.push_back(len);
        slot++;  // a burst fills its slot: the next one starts a slot later at the earliest
    }
    Rx r = receive(htx::render(bursts, 30, kFs, kOff, htx::sigmaFor(43, 0.5, kFs), rng));
    CHECK(r.st.frames == s.frames && sameLengths(r.st, s) && std::fabs(r.st.gridMs - 60) < 0.2 && r.st.recognised,
          "%lld/%d Bursts, %d–%d Oktette, Raster %.2f ms, SNR %.1f bis %.1f dB", r.st.frames, s.frames, r.st.minOctets, r.st.maxOctets, r.st.gridMs,
          r.st.minSnrDb, r.st.maxSnrDb);

    // the same frames at random times: no grid
    std::vector<htx::Burst> loose;
    double t = 0.1;
    int n = 0;
    while (t < 29.8) {
        loose.push_back(htx::uplinkBurst(t, 12, rng, 5));
        n++;
        t += 0.050 + u(rng) * 0.4;
    }
    Rx q = receiveBursts(loose, 30, 30);
    CHECK(q.st.frames == n && q.st.gridMs == 0, "Rahmen zu zufälligen Zeiten: %lld/%d, kein Raster (%.2f ms)", q.st.frames, n, q.st.gridMs);
}

static void noiseTable() {
    printf("-- SNR in 12,5 kHz (Dauerträger, 10 s, Anteil gezählter Rahmen)\n");
    bool wrong = false;
    for (double snr : {4.0, 6.0, 8.0, 10.0, 11.0, 12.0, 13.0, 14.0, 16.0, 20.0}) {
        htx::Sent s;
        htx::Burst b = htx::downlink(10, s, rng);
        b.ferr = 300;
        Rx r = receiveBursts({b}, 10, snr);
        printf("   SNR %4.1f dB: %5.1f %% (%lld/%d), gemessen %5.1f dB, %s\n", snr, 100.0 * r.st.frames / s.frames, r.st.frames, s.frames, r.st.snrDb,
               r.st.recognised ? "erkannt" : "nicht erkannt");
        if (r.st.frames > s.frames || (r.st.frames && !sameLengths(r.st, s) && r.st.maxOctets > 34)) wrong = true;
        if (snr >= 16) CHECK(r.st.frames >= s.frames * 99 / 100, "SNR %.0f dB: mindestens 99 %% der Rahmen", snr);
        if (snr == 14.0) CHECK(r.st.frames >= s.frames * 90 / 100, "SNR 14 dB: mindestens 90 %% der Rahmen");
        if (snr == 11.0) CHECK(r.st.recognised, "SNR 11 dB: erkannt");
    }
    CHECK(!wrong, "nie mehr Rahmen als gesendet, keine fremden Längen");
    // where the table falls off, the same at the full input (1.92 MS/s, without "Fokus", the carrier
    // 300 kHz beside the centre): the narrow input of "Fokus" counts at least as many frames (2 % less
    // at most). Carrier and noise are turned down together where the noise would pass 35 converter
    // steps, as the gain control keeps the converter out of clipping: the same S/N at both rates
    // without the clipping of the 8 bits (at 1.92 MS/s the noise is 2.8 times as high per sample).
    printf("-- SNR bei 240 kS/s und 1,92 MS/s (Dauerträger, 10 s, ohne Übersteuerung)\n");
    bool asGood = true;
    for (double snr : {8.0, 10.0, 12.0, 14.0}) {
        htx::Sent s;
        htx::Burst b = htx::downlink(10, s, rng);
        b.ferr = 300;
        auto at = [&](double fs, double off) {
            const double sigma = htx::sigmaFor(snr, b.amp, fs), k = std::min(1.0, 0.35 / sigma);
            htx::Burst c = b;
            c.amp *= k;
            return receive(htx::render({c}, 10, fs, off, sigma * k, rng), (int)fs, off);
        };
        Rx n = at(kFs, kOff), f = at(AnalogRx::kInputRate, -300000);
        printf("   SNR %4.1f dB: 240 kS/s %5.1f %%, 1,92 MS/s %5.1f %%\n", snr, 100.0 * n.st.frames / s.frames, 100.0 * f.st.frames / s.frames);
        asGood &= n.st.frames * 100 >= f.st.frames * 100 - 2 * s.frames && n.st.frames <= s.frames && f.st.frames <= s.frames;
    }
    CHECK(asGood, "240 kS/s mindestens wie 1,92 MS/s");
}

static void none(const char* name, const std::vector<uint8_t>& cu8, int rate = (int)kFs, double off = kOff) {
    Rx r = receive(cu8, rate, off);
    CHECK(r.st.frames == 0 && !r.everRecognised && !r.everSparse, "%s (%.1f s): %lld Rahmen", name, cu8.size() / 2.0 / rate, r.st.frames);
}

// deviation in Hz at kFs from NRZ symbols (+1/-1) at `baud`, raised-cosine edges of a fifth symbol
static std::vector<double> nrzFsk(const std::vector<int>& sym, double baud, double dev) {
    const double sps = kFs / baud;
    std::vector<double> d((size_t)(sym.size() * sps));
    for (size_t i = 0; i < d.size(); i++) {
        const double pos = i / sps;
        const size_t k = (size_t)pos;
        const double frac = pos - (double)k, w = frac < 0.2 ? (1 - std::cos(M_PI * frac / 0.2)) / 2 : 1;
        const double prev = k ? sym[k - 1] : sym[k];
        d[i] = dev * (prev + (sym[k] - prev) * w);
    }
    return d;
}

static void notOurs(double noiseSeconds, const std::vector<std::string>& dmrFiles) {
    printf("-- Fremde Signale\n");
    std::normal_distribution<float> nd(0, 0.3f);
    {
        std::vector<uint8_t> cu8((size_t)(2 * kFs * noiseSeconds));
        for (auto& v : cu8) v = (uint8_t)std::clamp((int)lrint(127.4 + 100 * nd(rng)), 0, 255);
        none("Rauschen allein", cu8);
    }
    none("unmodulierter Träger, 10 dB", fmIq(std::vector<double>((size_t)(20 * kFs), 0.0), 200, (float)htx::sigmaFor(10, 0.5, kFs), rng));
    {
        // analog FM: speech-like tones gliding 300-3000 Hz, ±2.5 kHz, and a CTCSS tone
        std::vector<double> d((size_t)(20 * kFs));
        double p1 = 0, p2 = 0, p3 = 0;
        for (size_t i = 0; i < d.size(); i++) {
            const double t = i / kFs, f1 = 300 + 2700 * (0.5 + 0.5 * std::sin(2 * M_PI * 0.7 * t)), f2 = 900 + 600 * std::sin(2 * M_PI * 3.1 * t);
            p1 += 2 * M_PI * f1 / kFs; p2 += 2 * M_PI * f2 / kFs; p3 += 2 * M_PI * 88.5 / kFs;
            d[i] = 1500 * std::sin(p1) * (0.6 + 0.4 * std::sin(2 * M_PI * 4 * t)) + 800 * std::sin(p2) + 300 * std::sin(p3);
        }
        none("analoges FM (Sprachtöne, CTCSS)", fmIq(d, 0, 0.02f, rng));
    }
    for (double baud : {512.0, 1200.0, 2400.0}) {
        std::vector<int> sym;
        for (int i = 0; i < 576; i++) sym.push_back(i & 1 ? 1 : -1);  // preamble
        while (sym.size() < baud * 15) sym.push_back(rng() & 1 ? 1 : -1);
        char name[64];
        snprintf(name, sizeof name, "POCSAG %.0f (2-FSK ±4,5 kHz)", baud);
        none(name, fmIq(nrzFsk(sym, baud, 4500), 0, 0.02f, rng));
    }
    {
        // AFSK 1200 packet (APRS): AX.25 frames, HDLC, NRZI on the tones 1200/2200 Hz, ±3 kHz
        std::vector<ptx::Bytes> frames;
        for (int i = 0; i < 40; i++)
            frames.push_back(ptx::ax25({{"APRS", 0, false}, {"N0CALL", 9, false}, {"WIDE2", 1, false}}, 0x03, 0xF0, htx::randomFrame(40, rng)));
        auto bits = ptx::hdlcBits(frames, 30, 20);
        std::vector<double> d;
        double ph = 0;
        int tone = 0;
        for (int b : bits) {
            if (!b) tone ^= 1;
            for (int k = 0; k < 40; k++) { ph += 2 * M_PI * (tone ? 2200.0 : 1200.0) / 48000; d.push_back(3000 * std::sin(ph)); }
        }
        none("AFSK 1200 Packet (AX.25)", fmIq(netid::up5(d), 0, 0.02f, rng));
    }
    {
        // 9600 Bd packet (G3RUH: NRZI, scrambler, FSK ±3 kHz)
        std::vector<ptx::Bytes> frames;
        for (int i = 0; i < 60; i++)
            frames.push_back(ptx::ax25({{"APRS", 0, false}, {"N0CALL", 9, false}}, 0x03, 0xF0, htx::randomFrame(60, rng)));
        ptx::Channel c;
        c.fs = kFs;
        c.carrier = kOff;
        std::vector<uint8_t> iq;
        ptx::transmit(iq, ptx::line(ptx::hdlcBits(frames, 30, 4)), c, 0.05, rng);
        none("9600 Bd Packet (G3RUH)", iq);
    }
    {
        mpttx::Sent s;
        auto dev = mpttx::ffsk(mpttx::controlChannel(0x1234, 200, s, rng), kFs);
        for (auto& v : dev) v *= 1500;
        none("MPT1327 (FFSK 1200)", fmIq(dev, 0, 0.02f, rng));
    }
    none("D-STAR (GMSK 4800)", fmIq(netid::dstarDev(rng), 0, 0.02f, rng));
    none("System Fusion", fmIq(netid::ysfDev(rng), 0, 0.02f, rng));
    none("M17", fmIq(netid::m17Dev(rng), 0, 0.02f, rng));
    none("dPMR", fmIq(dpmrDeviation(40, rng), 0, 0.02f, rng));
    {
        p25tx::Dibits d;
        for (int i = 0; i < 4800 * 10; i++) d.push_back((uint8_t)(rng() & 3));
        none("P25-artiges C4FM 4800 (zufällig)", fmIq(p25tx::c4fm(d, kFs), 0, 0.02f, rng));
    }
    {
        tptx::ControlChannel cc;
        cc.frames(400, 0);
        none("Tetrapol", fmIq(tptx::gmsk(cc.bits, kFs), 0, 0.03f, rng));
    }
    none("TETRA", netid::tetraIq(6, 0.02f, rng));
    for (auto& f : dmrFiles) {
        auto d = netid::dmrDev(f);
        if (!d.empty()) none(("DMR (" + f.substr(f.find_last_of('/') + 1) + ")").c_str(), fmIq(d, 0, 0.02f, rng));
    }
}

// The samples stop on a recognised channel (a stalled stick): no longer recognised after kStallMs,
// again as soon as samples come
static void stall() {
    printf("-- Stillstand der Abtastwerte\n");
    htx::Sent s;
    auto cu8 = htx::render({htx::downlink(3, s, rng)}, 3, kFs, kOff, htx::sigmaFor(30, 0.5, kFs), rng);
    AudioOut ao;
    AnalogRx rx(ao);
    Hdlc4800Decoder dec;
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(kOff);
    rx.setDemod(Demod::NFM, 12500);
    rx.setSquelch(-200.f);
    rx.setIqSink([&](const std::complex<float>* p, size_t n) { dec.feed(p, n); });
    const size_t half = cu8.size() / 2 & ~(size_t)1;
    for (size_t i = 0; i < half; i += 16384) rx.onSamples(cu8.data() + i, std::min<size_t>(16384, half - i));
    const bool before = dec.stats().recognised;
    std::this_thread::sleep_for(std::chrono::milliseconds(Hdlc4800Decoder::kStallMs / 2));
    const bool shortPause = dec.stats().recognised;
    std::this_thread::sleep_for(std::chrono::milliseconds(Hdlc4800Decoder::kStallMs / 2 + 200));
    const bool stalled = dec.stats().recognised;
    rx.onSamples(cu8.data() + half, 16384);
    const bool back = dec.stats().recognised;
    CHECK(before && shortPause && !stalled && back, "erkannt %d, nach %d ms ohne Abtastwerte %d, nach %d ms %d, mit neuen Abtastwerten %d", before,
          Hdlc4800Decoder::kStallMs / 2, shortPause, Hdlc4800Decoder::kStallMs + 200, stalled, back);
}

// A fixed number of blocks (550 for each second asked for, what the sanitizer build did on the CI
// runner): the same inputs on every machine, not as many as its speed allows.
static long long fuzz(double seconds) {
    long long blocks = 0;
    const long long want = (long long)(seconds * 550);
    Hdlc4800Decoder dec;
    std::vector<std::complex<float>> c(4096);
    std::normal_distribution<float> nd(0, 1);
    while (blocks < want) {
        for (auto& v : c) v = {nd(rng) * 3, nd(rng) * 3};
        if (rng() % 3 == 0) c[rng() % c.size()] = {NAN, 0};
        if (rng() % 5 == 0) c[rng() % c.size()] = {INFINITY, -INFINITY};
        if (rng() % 7 == 0) std::fill(c.begin(), c.begin() + 1000, std::complex<float>(0, 0));
        dec.feed(c.data(), c.size());
        if (rng() % 50 == 0) dec.reset();
        blocks++;
    }
    return blocks;
}

int main(int argc, char** argv) {
    double noiseSeconds = 60, fuzzSeconds = 3;
    std::vector<std::string> dmrFiles;
    for (int i = 1; i < argc; i++) {
        std::string o = argv[i];
        if (o == "--noise" && i + 1 < argc) noiseSeconds = atof(argv[++i]);
        else if (o == "--fuzz" && i + 1 < argc) fuzzSeconds = atof(argv[++i]);
        else dmrFiles.push_back(o);
    }
    constants();
    downlink();
    rates();
    confirmation();
    sparseUplink();
    frequencyModulation();
    uplink();
    noiseTable();
    stall();
    notOurs(noiseSeconds, dmrFiles);
    long long n = fuzz(fuzzSeconds);
    printf("   OK   Zufallseingaben mit NaN und Unendlich: %lld Blöcke ohne Absturz\n", n);
    printf(fails ? "HDLC4800 TEST FAILED (%d)\n" : "hdlc4800: all checks passed\n", fails);
    return fails ? 1 : 0;
}
