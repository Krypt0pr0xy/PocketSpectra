// SPDX-License-Identifier: GPL-2.0-or-later
// FT8 / FT4 through the app's receive path (see ft8_path.h): several stations in one slot at
// different audio frequencies and levels, noise sweep (also at the narrow input of "Fokus",
// 240 kS/s), empty slots, wrong phone clock, consecutive slots with a late start and lost samples.
// Exit code 1 on any failed check.
#include "ft8_path.h"
#include <algorithm>
#include <cstdio>

static int g_fail = 0;
static void check(bool ok, const char* what) {
    if (!ok) { printf("   FAIL: %s\n", what); g_fail++; }
}

struct Tx { const char* text; double freq, snr; };

static const Ft8Rx::Message* find(const Slot& s, const std::string& text) {
    for (const auto& m : s.msgs) if (m.text == text) return &m;
    return nullptr;
}

static std::vector<cfl> silence(double seconds) { return std::vector<cfl>((size_t)(seconds * kBaseRate) + 1); }

static const int64_t kSlot0 = 1700000010000LL - 1700000010000LL % 15000;

// One slot of stations starting 0.5 s after a slot boundary; the phone clock is [clockErrS] fast.
// Returns what the app decodes for the slot its clock puts them in.
static Slot oneSlot(bool ft4, const std::vector<Tx>& txs, double clockErrS = 0, bool narrow = false) {
    RadioPath path(ft4, narrow);
    const double len = ft4 ? 7.5 : 15.0;
    auto base = silence(len + std::fabs(clockErrS) + 0.4);  // until the app's slot is surely finished
    for (const auto& t : txs) check(addSignal(base, ft4, t.text, t.freq, 0.5, RadioPath::amp(t.snr)), "message encodable");
    Slot got{-1, {}, 0};
    path.run(base, kSlot0 + (int64_t)std::lround(clockErrS * 1000), [&](const Slot& s) { if (s.startMs == kSlot0) got = s; });
    return got;
}

static double g_worstMs = 0, g_sumMs = 0;
static int g_slots = 0;
static void timing(const Slot& s) {
    g_worstMs = std::max(g_worstMs, s.decodeMs);
    g_sumMs += s.decodeMs;
    g_slots++;
}

// Every transmission decoded with text, frequency (one FFT bin: 3.1 / 10.4 Hz), time (the
// decoder's steps are half a symbol: 0.08 / 0.024 s) and level. The level of a station alone on
// the band is right within [snrTol] dB (a strong one reads up to 3 dB low); next to strong stations it reads lower, as in WSJT-X
// (their sidebands raise the noise baseline), but never higher.
static int verify(const char* label, const Slot& s, const std::vector<Tx>& txs, bool ft4, double clockErrS = 0, bool strict = true, double snrTol = 0) {
    int ok = 0;
    double snrErr = 0, snrHigh = 0, worstF = 0, worstDt = 0;
    for (const auto& t : txs) {
        const auto* m = find(s, t.text);
        if (!m) { if (strict) printf("   fehlt: %s (%.0f Hz, %+.0f dB)\n", t.text, t.freq, t.snr); continue; }
        ok++;
        snrErr = std::max(snrErr, std::fabs(m->snr - t.snr));
        snrHigh = std::max(snrHigh, m->snr - t.snr);
        worstF = std::max(worstF, std::fabs(m->freq - t.freq));
        worstDt = std::max(worstDt, std::fabs(m->dt - clockErrS));
    }
    printf("   %s: %d von %zu, %zu Dekodierungen, Frequenz ±%.1f Hz, DT ±%.2f s, SNR ±%.0f dB, %.0f ms\n",
           label, ok, txs.size(), s.msgs.size(), worstF, worstDt, snrErr, s.decodeMs);
    timing(s);
    if (strict) {
        check(ok == (int)txs.size(), "all messages decoded");
        check(s.msgs.size() == txs.size(), "no other decodes");
        check(worstF <= (ft4 ? 10.5 : 3.2), "audio frequency");
        check(worstDt <= (ft4 ? 0.03 : 0.09), "time offset");
        check(snrTol > 0 ? snrErr <= snrTol : (snrHigh <= 3 && snrErr <= 12), "SNR");
    }
    return ok;
}

int main() {
    // ---- several stations in one slot: 200-3000 Hz, strong to weak
    const std::vector<Tx> ft8 = {
        {"CQ DL1ABC JN48", 320, 5}, {"DL1ABC HB9XYZ JN47", 730, 0}, {"HB9XYZ DL1ABC -07", 1180, -5},
        {"DL1ABC HB9XYZ R-12", 1612.5, -9}, {"HB9XYZ DL1ABC RR73", 2040, -12}, {"CQ DX OE3KAB JN88", 2525, 12},
        {"K1ABC W9XYZ 73", 2931.25, -3},
    };
    const int64_t slot0 = kSlot0;
    Slot s = oneSlot(false, ft8);
    verify("FT8, 7 Stationen", s, ft8, false);
    check(s.startMs == slot0, "slot start time");
    const std::vector<Tx> ft4 = {
        {"CQ DL1ABC JN48", 350, 6}, {"DL1ABC HB9XYZ JN47", 900, 0}, {"HB9XYZ DL1ABC -07", 1500, -4},
        {"DL1ABC HB9XYZ RR73", 2100, -8}, {"CQ TEST OE3KAB JN88", 2850, 10},
    };
    s = oneSlot(true, ft4);
    verify("FT4, 5 Stationen", s, ft4, true);
    check(s.startMs == slot0, "FT4 slot start time");

    // ---- SNR reading of a station alone on the band
    for (double snr : {10.0, 0.0, -8.0, -15.0}) {
        char label[64];
        snprintf(label, sizeof label, "FT8, eine Station %+.0f dB", snr);
        const std::vector<Tx> one = {{"CQ DL1ABC JN48", 1500, snr}};
        verify(label, oneSlot(false, one), one, false, 0, true, 3);
    }
    for (double snr : {10.0, 0.0, -10.0}) {
        char label[64];
        snprintf(label, sizeof label, "FT4, eine Station %+.0f dB", snr);
        const std::vector<Tx> one = {{"CQ DL1ABC JN48", 1500, snr}};
        verify(label, oneSlot(true, one), one, true, 0, true, 3);
    }

    // ---- noise sweep: ten stations of the same level per slot, at the full input and at the narrow
    //      one of "Fokus": the same checks, and there at most one station less per level
    std::vector<int> fullOk;
    for (int pass = 0; pass < 4; pass++) {
        const int mode = pass % 2;
        const bool f4 = mode == 1, narrow = pass >= 2;
        printf("   %s Rauschtest (10 Stationen je Pegel%s):", f4 ? "FT4" : "FT8", narrow ? ", 240 kS/s" : "");
        static const char* calls[10] = {"DL1ABC", "HB9XYZ", "OE3KAB", "F4XYZ", "G4ABC", "I2XYZ", "PA3ABC", "ON4XY", "SM5ABC", "OK1XYZ"};
        for (int snr = -6; snr >= -22; snr -= 2) {
            std::vector<Tx> txs;
            std::vector<std::string> texts;
            for (int i = 0; i < 10; i++) texts.push_back(std::string("CQ ") + calls[i] + " JN" + std::to_string(40 + i + (snr & 7)));
            for (int i = 0; i < 10; i++) txs.push_back({texts[(size_t)i].c_str(), 300.0 + 270 * i, (double)snr});
            const Slot r = oneSlot(f4, txs, 0, narrow);
            int ok = 0;
            for (const auto& t : txs) if (find(r, t.text)) ok++;
            printf(" %d dB %d", snr, ok);
            if (!narrow) fullOk.push_back(ok);
            else check(ok >= fullOk[(size_t)(mode * 9 + (-6 - snr) / 2)] - 1, "240 kS/s decodes as 1.92 MS/s");
            timing(r);
            check((int)r.msgs.size() == ok, "no false decode in the sweep");
            if (snr >= (f4 ? -8 : -12)) check(ok == 10, "all decoded at this level");
            if (snr <= -22) check(ok <= 3, "hardly anything below the threshold of the mode");
        }
        printf("\n");
    }

    // ---- nothing on the band: no decodes (noise only, three slots each)
    for (int mode = 0; mode < 2; mode++) {
        RadioPath path(mode == 1);
        int slots = 0, msgs = 0;
        path.run(silence(mode == 1 ? 23.0 : 45.5), slot0, [&](const Slot& r) { slots++; msgs += (int)r.msgs.size(); timing(r); });
        printf("   %s nur Rauschen: %d Slots, %d Dekodierungen\n", mode == 1 ? "FT4" : "FT8", slots, msgs);
        check(slots == 3 && msgs == 0, "noise gives no decodes");
    }

    // ---- phone clock wrong
    const std::vector<Tx> few8(ft8.begin(), ft8.begin() + 4), few4(ft4.begin(), ft4.begin() + 3);
    for (double err : {-1.0, 1.0}) {
        char label[64];
        snprintf(label, sizeof label, "FT8, Uhr %+.1f s", err);
        verify(label, oneSlot(false, few8, err), few8, false, err);
    }
    for (double err : {-0.5, 0.5}) {
        char label[64];
        snprintf(label, sizeof label, "FT4, Uhr %+.1f s", err);
        verify(label, oneSlot(true, few4, err), few4, true, err);
    }
    for (double err : {-3.0, 3.0}) {  // outside what the decoder searches: must only not crash
        char label[64];
        snprintf(label, sizeof label, "FT8, Uhr %+.1f s", err);
        verify(label, oneSlot(false, few8, err), few8, false, err, false);
        snprintf(label, sizeof label, "FT4, Uhr %+.1f s", err);
        verify(label, oneSlot(true, few4, err), few4, true, err, false);
    }

    // ---- consecutive slots: reception starts 6.2 s into a slot, five full slots follow, each
    // with its own stations; 0.6 s of samples are lost in the fourth
    for (int mode = 0; mode < 2; mode++) {
        const bool f4 = mode == 1;
        const double len = f4 ? 7.5 : 15.0, lead = len - 6.2 + (f4 ? 7.5 : 0);
        RadioPath path(f4);
        auto base = silence(lead + 5 * len + 0.4);
        std::vector<std::vector<std::string>> texts(5);
        for (int k = 0; k < 5; k++) {
            for (int i = 0; i < 3; i++) {
                texts[(size_t)k].push_back("DL" + std::to_string(k) + "ABC HB9XYZ " + (i == 0 ? "JN47" : i == 1 ? "-11" : "RR73"));
                addSignal(base, f4, texts[(size_t)k].back(), 500 + 800 * i + 37 * k, lead + k * len + 0.5, RadioPath::amp(i == 1 ? -6 : 3));
            }
        }
        // the lost samples: cut them out of the signal, the clock runs on
        const size_t cutAt = (size_t)((lead + 3 * len + (f4 ? 6.3 : 13.6)) * kBaseRate), cutLen = (size_t)(0.6 * kBaseRate);
        std::vector<cfl> a(base.begin(), base.begin() + (long)cutAt), b(base.begin() + (long)(cutAt + cutLen), base.end());
        std::vector<Slot> slots;
        const int64_t t0 = slot0 + (int64_t)(6.2 * 1000);
        path.run(a, t0, [&](const Slot& r) { slots.push_back(r); });
        path.run(b, t0 + (int64_t)((cutAt + cutLen) * 1000 / kBaseRate), [&](const Slot& r) { slots.push_back(r); });
        // slot 0 is the partial one before the first full slot (FT4: one more empty one)
        int good = 0, wrongSlot = 0;
        const int64_t first = slot0 + (int64_t)((6.2 + lead) * 1000);
        for (const auto& r : slots) {
            timing(r);
            const long k = (long)((r.startMs - first) / (int64_t)(len * 1000));
            for (const auto& m : r.msgs) {
                bool here = k >= 0 && k < 5 && (r.startMs - first) % (int64_t)(len * 1000) == 0 &&
                            std::find(texts[(size_t)k].begin(), texts[(size_t)k].end(), m.text) != texts[(size_t)k].end();
                if (here) good++; else wrongSlot++;
            }
        }
        printf("   %s Folge: %zu Slots, %d von 15 Nachrichten im richtigen Slot, %d falsch\n", f4 ? "FT4" : "FT8", slots.size(), good, wrongSlot);
        check(slots.size() == (f4 ? 7u : 6u), "number of slots");
        check(good == 15 && wrongSlot == 0, "each message once, in its own slot");
    }

    printf("   Dekodierzeit je Slot: Mittel %.0f ms, längste %.0f ms (%d Slots)\n", g_sumMs / std::max(g_slots, 1), g_worstMs, g_slots);
    printf(g_fail ? "   FT8 FAIL (%d)\n" : "   FT8 ok\n", g_fail);
    return g_fail ? 1 : 0;
}
