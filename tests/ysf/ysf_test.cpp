// System Fusion host test: own transmitter (ysf_tx.h) as u8 I/Q -> AnalogRx NFM -> YsfDecoder
// behind the receiver's signalling sink, as in the app. Checks the constants against the
// references' tables, the Golay code, header / V/D mode 1 / V/D mode 2 / Voice FR /
// terminator with all fields, late entry, frequency offset, clock error, half deviation, noise
// (table), bit errors (never a wrong callsign), noise alone, and that DMR, dPMR and D-STAR
// signals do not start it and its signal does not start their decoders. The voice: known codec
// bits, coded and placed with the references' tables (MMDVMHost AMBEFEC / YSFPayload), reach the
// codec callback unchanged in all three voice modes, also on late entry; Data FR hands over none.
// Usage: ysf_test [DMR recordings]     (.wav / .f32 written by tests/dmr/dmr_test --samples <dir>)
//        ysf_test --filters [Hz [n]]   header success by channel filter width and noise
//        ysf_test --noise <minutes>    syncs and events in noise alone
#include "dv_signal.h"
#include "dstar_tx.h"
#include "ysf_tx.h"

static std::mt19937 rng(13);
constexpr int kBw = 12500;  // the app's "Auto" for System Fusion (Radio.kt voiceFilter)

struct Heard {
    std::vector<YsfDecoder::Event> ev;
    long syncs = 0, dstarSyncs = 0;
    float dcHz = 0;  // syncDc() in Hz: the carrier's offset at the last sync
    size_t dstarEvents = 0;
    Others others;
    const YsfDecoder::Event* last(YsfDecoder::Event::Kind k) const {
        for (size_t i = ev.size(); i-- > 0;) if (ev[i].kind == k) return &ev[i];
        return nullptr;
    }
};

static Heard hear(const std::vector<uint8_t>& cu8, int bw = kBw, bool others = false) {
    YsfDecoder dec;
    DstarDecoder dstar;
    Heard h;
    receive(cu8, bw, [&](const float* x, size_t n) { dec.feed(x, n); if (others) dstar.feed(x, n); },
            [&] { for (auto& e : dec.poll()) h.ev.push_back(e); h.dstarEvents += dstar.poll().size(); }, others ? &h.others : nullptr);
    h.syncs = dec.syncs();
    h.dcHz = dec.syncDc() * 10000.f;
    h.dstarSyncs = dstar.syncs();
    return h;
}

static const YsfTx::Call kCall{"ALL       ", "N0CALL    ", "DB0XYZ    ", "DB0ABC    "};
static bool isCall(const YsfDecoder::Event& e) { return e.dst == "ALL       " && e.src == "N0CALL    " && e.down == "DB0XYZ    " && e.up == "DB0ABC    "; }
static bool wrongCall(const YsfDecoder::Event& e) {
    return (!e.dst.empty() && e.dst != "ALL       ") || (!e.src.empty() && e.src != "N0CALL    ") || (!e.down.empty() && e.down != "DB0XYZ    ") ||
           (!e.up.empty() && e.up != "DB0ABC    ") || (!e.rem12.empty() && e.rem12 != "E0Abc     ") || (!e.rem34.empty() && e.rem34 != "F5xyZ     ");
}
static std::vector<int> symbols(const YsfTx::Call& c, int dt, int frames, bool header = true, bool terminator = true) {
    YsfTx tx;
    tx.rng.seed(rng());
    tx.call(c, dt, frames, header, terminator);
    return tx.sym;
}

// ---- the test's own voice coder, from MMDVMHost's tables
// AMBEFEC.cpp DMR_A/B/C_TABLE: places of the bits of A (24), B (23), C (25) in a 72-bit AMBE+2 frame
static const int kA[24] = {0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56, 60, 64, 68, 1, 5, 9, 13, 17, 21};
static const int kB[23] = {25, 29, 33, 37, 41, 45, 49, 53, 57, 61, 65, 69, 2, 6, 10, 14, 18, 22, 26, 30, 34, 38, 42};
static const int kC[25] = {46, 50, 54, 58, 62, 66, 70, 3, 7, 11, 15, 19, 23, 27, 31, 35, 39, 43, 47, 51, 55, 59, 63, 67, 71};
// YSFPayload.cpp INTERLEAVE_TABLE_26_4: bit i of a V/D mode 2 VCH is sent at place kVd2At[i]
static const int kVd2At[104] = {
    0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56, 60, 64, 68, 72, 76, 80, 84, 88, 92, 96, 100,
    1, 5, 9, 13, 17, 21, 25, 29, 33, 37, 41, 45, 49, 53, 57, 61, 65, 69, 73, 77, 81, 85, 89, 93, 97, 101,
    2, 6, 10, 14, 18, 22, 26, 30, 34, 38, 42, 46, 50, 54, 58, 62, 66, 70, 74, 78, 82, 86, 90, 94, 98, 102,
    3, 7, 11, 15, 19, 23, 27, 31, 35, 39, 43, 47, 51, 55, 59, 63, 67, 71, 75, 79, 83, 87, 91, 95, 99, 103};
// AMBEFEC.cpp IMBE_INTERLEAVE: bit i of an IMBE frame is sent at place kImbeAt[i]
static const int kImbeAt[144] = {
    0, 7, 12, 19, 24, 31, 36, 43, 48, 55, 60, 67, 72, 79, 84, 91, 96, 103, 108, 115, 120, 127, 132, 139,
    1, 6, 13, 18, 25, 30, 37, 42, 49, 54, 61, 66, 73, 78, 85, 90, 97, 102, 109, 114, 121, 126, 133, 138,
    2, 9, 14, 21, 26, 33, 38, 45, 50, 57, 62, 69, 74, 81, 86, 93, 98, 105, 110, 117, 122, 129, 134, 141,
    3, 8, 15, 20, 27, 32, 39, 44, 51, 56, 63, 68, 75, 80, 87, 92, 99, 104, 111, 116, 123, 128, 135, 140,
    4, 11, 16, 23, 28, 35, 40, 47, 52, 59, 64, 71, 76, 83, 88, 95, 100, 107, 112, 119, 124, 131, 136, 143,
    5, 10, 17, 22, 29, 34, 41, 46, 53, 58, 65, 70, 77, 82, 89, 94, 101, 106, 113, 118, 125, 130, 137, 142};
static const uint8_t kWhite[13] = {0x93, 0xD7, 0x51, 0x21, 0x9C, 0x2F, 0x6C, 0xD0, 0xEF, 0x0F, 0xF8, 0x3D, 0xF1};  // YSFPayload.cpp WHITENING_DATA
static std::vector<int> dibitsOf(const std::vector<int>& bits) {
    std::vector<int> d;
    for (size_t i = 0; i < bits.size(); i += 2) d.push_back(bits[i] << 1 | bits[i + 1]);
    return d;
}
// one voice frame as the codec gets it (mbelib's layout), and its dibits on the air
struct VoiceFrame { int codec = 0; char ambe[4][24] = {}; char data[49] = {}; char imbe[8][23] = {}; std::vector<int> air; };
static VoiceFrame vd1Frame(std::mt19937& r) {
    VoiceFrame v;
    v.codec = YsfDecoder::kAmbe;
    std::vector<int> bits(72);
    for (int j = 0; j < 24; j++) bits[(size_t)kA[j]] = v.ambe[0][23 - j] = (char)(r() & 1);
    for (int j = 0; j < 23; j++) bits[(size_t)kB[j]] = v.ambe[1][22 - j] = (char)(r() & 1);
    for (int j = 0; j < 25; j++) bits[(size_t)kC[j]] = (j < 11 ? v.ambe[2][10 - j] : v.ambe[3][13 - (j - 11)]) = (char)(r() & 1);
    v.air = dibitsOf(bits);
    return v;
}
static VoiceFrame vd2Frame(std::mt19937& r) {
    VoiceFrame v;
    v.codec = YsfDecoder::kAmbeData;
    std::vector<int> vch(104, 0), bits(104);
    for (int t = 0; t < 49; t++) v.data[t] = (char)(r() & 1);
    for (int t = 0; t < 27; t++) vch[(size_t)(3 * t)] = vch[(size_t)(3 * t + 1)] = vch[(size_t)(3 * t + 2)] = v.data[t];
    for (int j = 0; j < 22; j++) vch[(size_t)(81 + j)] = v.data[27 + j];
    for (int i = 0; i < 104; i++) bits[(size_t)kVd2At[i]] = vch[(size_t)i] ^ ((kWhite[i >> 3] >> (7 - (i & 7))) & 1);
    v.air = dibitsOf(bits);
    return v;
}
static VoiceFrame frFrame(std::mt19937& r) {
    VoiceFrame v;
    v.codec = YsfDecoder::kImbe;
    std::vector<int> vch, bits(144);
    // dsd-fme ysf.c: the bits fill imbe_fr rows 0-3 (23), 4-6 (15) and 7 (7) from the highest column down
    for (int n = 0; n < 8; n++) for (int m = (n < 4 ? 22 : n < 7 ? 14 : 6); m >= 0; m--) vch.push_back(v.imbe[n][m] = (char)(r() & 1));
    for (int i = 0; i < 144; i++) bits[(size_t)kImbeAt[i]] = vch[(size_t)i];
    v.air = dibitsOf(bits);
    return v;
}
static bool sameVoice(const YsfDecoder::Voice& got, const VoiceFrame& want) {
    if ((int)got.codec != want.codec) return false;
    if (want.codec == YsfDecoder::kAmbe) return !memcmp(got.ambe, want.ambe, sizeof want.ambe);
    if (want.codec == YsfDecoder::kAmbeData) return !memcmp(got.data, want.data, sizeof want.data);
    return !memcmp(got.imbe, want.imbe, sizeof want.imbe);
}
// a transmitter whose voice channels carry known frames (kept in sent, in the order sent)
struct VoiceTx {
    YsfTx tx;
    std::vector<VoiceFrame> sent;
    std::vector<size_t> frameAt;  // first entry of sent of each 100 ms frame with voice
    std::mt19937 r{21};
    VoiceTx() {
        tx.rng.seed(rng());
        tx.voiceOf = [this](int dt, int fn, int ft, int block) {
            if (dt == 1 || (dt == 3 && fn == 0 && ft == 1 && block < 3)) return std::vector<int>();
            if (block == 0 || (dt == 3 && fn == 0 && ft == 1 && block == 3)) frameAt.push_back(sent.size());
            sent.push_back(dt == 0 ? vd1Frame(r) : dt == 2 ? vd2Frame(r) : frFrame(r));
            return sent.back().air;
        };
    }
};
struct Spoken { std::vector<YsfDecoder::Voice> v; std::vector<size_t> firsts; };
static Spoken speak(const std::vector<int>& sym, float noise = 0.02f) {
    YsfDecoder dec;
    Spoken out;
    dec.setVoiceSink([&](const YsfDecoder::Voice& v) { if (v.first) out.firsts.push_back(out.v.size()); out.v.push_back(v); });
    receive(fmIq(c4fm(sym, kFs), 0, noise, rng), kBw, [&](const float* x, size_t n) { dec.feed(x, n); }, [&] { dec.poll(); });
    return out;
}
// the frames handed over are sent[from..from + n) in order, nothing else
static bool sameVoices(const Spoken& s, const std::vector<VoiceFrame>& sent, size_t from, size_t n) {
    if (s.v.size() != n || from + n > sent.size()) return false;
    for (size_t i = 0; i < n; i++) if (!sameVoice(s.v[i], sent[from + i])) return false;
    return true;
}

static int filters(double ferr, int count) {
    printf("Kopf gelesen von %d, Ablage %.0f Hz (Rauschen je I/Q-Komponente bei Träger 0,5 und 240 kS/s)\n   Filter     0.10  0.20  0.30  0.40  0.50  0.60\n", count, ferr);
    for (int bw : {8000, 10000, 12500, 16000}) {
        printf("   %5d Hz ", bw);
        for (float noise : {0.10f, 0.20f, 0.30f, 0.40f, 0.50f, 0.60f}) {
            int ok = 0;
            for (int i = 0; i < count; i++) {
                Heard h = hear(fmIq(c4fm(symbols(kCall, 2, 0, true, false), kFs), ferr, noise, rng), bw);
                ok += !h.ev.empty() && isCall(h.ev[0]);
            }
            printf(" %4d ", ok);
        }
        printf("\n");
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 2 && std::string(argv[1]) == "--filters") return filters(argc > 2 ? atof(argv[2]) : 0, argc > 3 ? atoi(argv[3]) : 40);
    if (argc == 3 && std::string(argv[1]) == "--noise") {
        // minutes of noise alone (not part of the test run: for the numbers in the documentation)
        YsfDecoder dec;
        size_t events = 0;
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(kOff);
        rx.setDemod(Demod::NFM, kBw);
        rx.setSquelch(-200.f);
        rx.setSignallingSink([&](const float* x, size_t n) { dec.feed(x, n); });
        std::normal_distribution<float> nd(0, 0.3f);
        std::vector<uint8_t> cu8(65536);
        for (long left = (long)(atof(argv[2]) * 60 * AnalogRx::kNarrowRate * 2); left > 0; left -= (long)cu8.size()) {
            for (auto& v : cu8) v = (uint8_t)std::clamp((int)lrint(127.4 + 100 * nd(rng)), 0, 255);
            rx.onSamples(cu8.data(), cu8.size());
            events += dec.poll().size();
            ao.L.clear(); ao.R.clear();
        }
        printf("%s Minuten Rauschen: %zu Ereignisse, %ld Syncs\n", argv[2], events, dec.syncs());
        return 0;
    }

    // ---- constants against the references' tables
    {
        // MMDVMHost YSFPayload.cpp WHITENING_DATA
        static const uint8_t white[20] = {0x93, 0xD7, 0x51, 0x21, 0x9C, 0x2F, 0x6C, 0xD0, 0xEF, 0x0F, 0xF8, 0x3D, 0xF1, 0x73, 0x20, 0x94, 0xED, 0x1E, 0x7C, 0xD8};
        uint8_t w[20];
        YsfDecoder::whitening(w, 20);
        CHECK(!memcmp(w, white, 20), "Whitening (PN9): 20 Oktette wie MMDVMHost WHITENING_DATA (93 D7 51 21 9C 2F ...)");
        // MMDVMHost Golay24128.cpp ENCODING_TABLE_24128: entries 1, 2, 3, 4, 0x0BE, 0x0C0, 0x100, 0x1DF,
        // 0x5A3, 0x801, 0xFFF (all 4096 entries were compared once with a script)
        static const uint32_t gol[] = {0x0018EB, 0x00293E, 0x0031D5, 0x004A97, 0x0BE81F, 0x0C0E43, 0x1007B4, 0x1DFC14, 0x5A354D, 0x80149E, 0xFFFFFF};
        bool ok = true;
        for (uint32_t g : gol) ok = ok && YsfDecoder::golay(g >> 12) == g;
        CHECK(ok, "Golay(24,12): 11 Codewörter wie MMDVMHost ENCODING_TABLE_24128");
        // CRC-16/XMODEM (check value 0x31C3), inverted = MMDVMHost CCRC::addCCITT162
        CHECK(YsfDecoder::crc(reinterpret_cast<const uint8_t*>("123456789"), 9) == (uint16_t)~0x31C3, "CRC: invertierter Prüfwert 0x31C3 für \"123456789\" (CRC-16/XMODEM)");
        // sync: D4 71 C9 63 4D (MMDVM, MMDVMHost) as dibits; dsd-fme FUSION_SYNC ('1' positive, '3'
        // negative). MMDVM's YSF_SYNC_SYMBOLS_VALUES has +3 for the 15th symbol where the dibit 00
        // of 0x63 is +1; the octets decide here.
        static const uint8_t sync[5] = {0xD4, 0x71, 0xC9, 0x63, 0x4D};
        static const int lv[4] = {1, 3, -1, -3};
        const char* dsd = "31111311313113131131";
        ok = true;
        for (int i = 0; i < 20; i++) {
            int dibit = (sync[i / 4] >> (6 - 2 * (i % 4))) & 3;
            ok = ok && YsfDecoder::kSync[i] == lv[dibit] && (YsfDecoder::kSync[i] > 0) == (dsd[i] == '1');
        }
        CHECK(ok, "Sync D4 71 C9 63 4D als Symbole (-3 +3 +3 +1 ...), Vorzeichen wie dsd-fme (31111311313113131131)");
        // MMDVMHost interleave tables (bit places = 2 x dibit places): 9 x 20 and 5 x 20
        auto place = [](int i, int rows) { return 2 * ((i % rows) * 20 + i / rows); };
        CHECK(place(1, 9) == 40 && place(8, 9) == 320 && place(9, 9) == 2 && place(17, 9) == 322 && place(179, 9) == 358 && place(1, 5) == 40 && place(4, 5) == 160 &&
              place(5, 5) == 2 && place(99, 5) == 198, "Verschachtelung 20 x 9 und 20 x 5: Stichproben wie MMDVMHost INTERLEAVE_TABLE_9_20 / _5_20");
    }
    // ---- Golay: every pattern of up to 3 errors is corrected, 4 errors are noticed
    {
        int bad = 0, missed = 0;
        for (uint32_t data : {0x000u, 0xFFFu, 0x5A3u, 0x801u}) {
            uint32_t cw = YsfDecoder::golay(data), out;
            for (int a = 0; a < 24; a++) for (int b = a; b < 24; b++) for (int c = b; c < 24; c++) {
                uint32_t e = 1u << a | 1u << b | 1u << c;
                if (!YsfDecoder::golayDecode(cw ^ e, &out) || out != data) bad++;
                for (int d = c + 1; d < 24; d++) if (a < b && b < c && YsfDecoder::golayDecode(cw ^ e ^ 1u << d, &out)) missed++;
            }
        }
        CHECK(bad == 0 && missed == 0, "Golay(24,12): alle Muster mit 1-3 Bitfehlern korrigiert, alle 10626 mit 4 erkannt (%d / %d daneben)", bad, missed);
    }

    // ---- whole transmissions
    {
        Heard h = hear(fmIq(c4fm(symbols(kCall, 2, 16), kFs), 0, 0.02f, rng), kBw, true);
        const auto* end = h.last(YsfDecoder::Event::End);
        bool ok = !h.ev.empty() && h.ev[0].kind == YsfDecoder::Event::Start && isCall(h.ev[0]) && h.ev[0].dataType == 2 && h.ev[0].callMode == 0;
        ok = ok && end && end == &h.ev.back() && isCall(*end) && end->rem12 == "E0Abc     " && end->rem34 == "F5xyZ     ";
        CHECK(ok && h.syncs == 18, "V/D-Modus 2: Kopf (Ziel ALL, Quelle N0CALL, Downlink DB0XYZ, Uplink DB0ABC), Rem-Felder, Terminator; %ld von 18 Rahmen, %zu Ereignisse", h.syncs, h.ev.size());
        CHECK(h.others.dmrSyncs == 0 && h.others.dpmrSyncs == 0 && h.others.dmrEvents == 0 && h.others.dpmrEvents == 0 && h.dstarSyncs == 0 && h.dstarEvents == 0,
              "DMR-, dPMR- und D-STAR-Decoder bleiben bei System Fusion still: Syncs %ld / %ld / %ld, Ereignisse %zu / %zu / %zu", h.others.dmrSyncs, h.others.dpmrSyncs,
              h.dstarSyncs, h.others.dmrEvents, h.others.dpmrEvents, h.dstarEvents);
    }
    {
        YsfTx::Call c = kCall;
        c.cm = 3; c.sq = 42; c.dst = "DL9XYZ/P  ";
        Heard h = hear(fmIq(c4fm(symbols(c, 0, 8), kFs), 0, 0.02f, rng));
        const auto* end = h.last(YsfDecoder::Event::End);
        CHECK(!h.ev.empty() && end && h.ev[0].dst == "DL9XYZ/P  " && h.ev[0].src == "N0CALL    " && end->dataType == 0 && end->callMode == 3 && end->squelch == 42 &&
              end->rem12 == "E0Abc     " && end->down == "DB0XYZ    " && h.syncs == 10, "V/D-Modus 1, Einzelruf an DL9XYZ/P, DG-ID 42: Kopf, Rem-Felder, Terminator");
    }
    // late entry: no header frame
    {
        Heard h = hear(fmIq(c4fm(symbols(kCall, 2, 16, false), kFs), 0, 0.02f, rng));
        bool ok = h.ev.size() >= 5 && h.ev[0].kind == YsfDecoder::Event::Start && h.ev[0].dst == "ALL       " && h.ev[0].src.empty();
        ok = ok && h.ev[1].src == "N0CALL    " && h.ev[1].down.empty() && h.ev[2].down == "DB0XYZ    " && isCall(h.ev[3]);
        CHECK(ok, "Späteinstieg V/D-Modus 2: Ziel, Quelle, Downlink, Uplink aus den Rahmen 0-3 (nach 0,4 s vollständig)");
        h = hear(fmIq(c4fm(symbols(kCall, 0, 8, false), kFs), 0, 0.02f, rng));
        ok = h.ev.size() >= 3 && h.ev[0].dst == "ALL       " && h.ev[0].src == "N0CALL    " && h.ev[0].down.empty() && isCall(h.ev[1]);
        CHECK(ok, "Späteinstieg V/D-Modus 1: Ziel und Quelle aus Rahmen 0, Downlink und Uplink aus Rahmen 1");
        h = hear(fmIq(c4fm(symbols(kCall, 3, 8, false), kFs), 0, 0.02f, rng));
        const auto* end = h.last(YsfDecoder::Event::End);
        CHECK(h.ev.size() == 3 && h.ev[0].src.empty() && h.ev[0].dataType == 3 && end && isCall(*end), "Späteinstieg Voice FR: Gespräch ohne Rufzeichen, sie kommen mit dem Terminator");
    }
    // ---- the voice: known codec bits in, the same bits out to the codec callback
    {
        // the decoder's own places of the voice bits against the references' tables, bit by bit
        bool ok1 = true, ok2 = true, ok3 = true;
        std::mt19937 r(3);
        for (int k = 0; k < 20; k++) {
            VoiceFrame a = vd1Frame(r), b = vd2Frame(r), c = frFrame(r);
            float soft[288];
            YsfDecoder::Voice v;
            for (size_t i = 0; i < a.air.size(); i++) { soft[2 * i] = a.air[i] >> 1 ? 1.f : -1.f; soft[2 * i + 1] = a.air[i] & 1 ? 1.f : -1.f; }
            YsfDecoder::vd1Voice(soft, v.ambe);
            v.codec = YsfDecoder::kAmbe;
            ok1 = ok1 && sameVoice(v, a);
            for (size_t i = 0; i < b.air.size(); i++) { soft[2 * i] = b.air[i] >> 1 ? 1.f : -1.f; soft[2 * i + 1] = b.air[i] & 1 ? 1.f : -1.f; }
            v.codec = YsfDecoder::kAmbeData;
            ok2 = ok2 && YsfDecoder::vd2Voice(soft, v.data) == 0 && sameVoice(v, b);
            // one wrong bit in every triple (a different one each time): the majority repairs all 27
            for (int t = 0; t < 27; t++) {
                const int i = 3 * t + (t + k) % 3, at = kVd2At[i];
                soft[at] = -soft[at];
            }
            ok2 = ok2 && YsfDecoder::vd2Voice(soft, v.data) == 27 && sameVoice(v, b);
            for (size_t i = 0; i < c.air.size(); i++) { soft[2 * i] = c.air[i] >> 1 ? 1.f : -1.f; soft[2 * i + 1] = c.air[i] & 1 ? 1.f : -1.f; }
            YsfDecoder::frVoice(soft, v.imbe);
            v.codec = YsfDecoder::kImbe;
            ok3 = ok3 && sameVoice(v, c);
        }
        CHECK(ok1, "V/D-Modus 1: 72 Bits je VCH an ihren Platz in mbelibs AMBE+2-Rahmen (MMDVMHost DMR_A/B/C_TABLE), 20 Rahmen");
        CHECK(ok2, "V/D-Modus 2: VCH entschachtelt (INTERLEAVE_TABLE_26_4), Whitening ab Beginn, 27 Dreifach-Bits und 22 Bits -> 49 Bits; je ein falsches Bit in allen 27 Dreiern repariert");
        CHECK(ok3, "Voice FR: 144 Bits entschachtelt (IMBE_INTERLEAVE) in mbelibs IMBE-Rahmen, Zeilen wie dsd-fme");
    }
    for (int dt : {0, 2, 3}) {
        static const char* name[4] = {"V/D-Modus 1", "", "V/D-Modus 2", "Voice FR"};
        VoiceTx t;
        t.tx.call(kCall, dt, 8);
        Spoken s = speak(t.tx.sym);
        CHECK(t.sent.size() == 40 && sameVoices(s, t.sent, 0, 40) && s.firsts == std::vector<size_t>{0},
              "%s: %zu von 40 Sprachrahmen an den Codec, Bit für Bit wie gesendet, nur der erste als Beginn markiert", name[dt], s.v.size());
        // late entry: the receiver comes in 2.5 frames into the transmission (header and frame 0 and half of frame 1 missed)
        VoiceTx u;
        u.tx.call(kCall, dt, 8);
        std::vector<int> sym(u.tx.sym.begin() + 1200, u.tx.sym.end());
        s = speak(sym);
        CHECK(u.frameAt.size() == 8 && sameVoices(s, u.sent, u.frameAt[2], 30) && s.firsts == std::vector<size_t>{0},
              "%s, Späteinstieg nach 2,5 Rahmen: die Sprache ab dem ersten ganzen Rahmen (%zu von 30)", name[dt], s.v.size());
    }
    {
        // Voice FR: the frame after the header with FN 0 / FT 1 has voice only in blocks 3 and 4
        VoiceTx t;
        t.tx.edge(kCall, 0, 3);
        t.tx.voiceFr(kCall, 0, 1);
        for (int fn = 1; fn < 4; fn++) t.tx.voiceFr(kCall, fn);
        t.tx.edge(kCall, 2, 3);
        Spoken s = speak(t.tx.sym);
        CHECK(t.sent.size() == 17 && sameVoices(s, t.sent, 0, 17), "Voice FR, Rahmen FN 0 / FT 1 nach dem Kopf: nur die Blöcke 3 und 4 als Sprache (%zu von 17 Rahmen)", s.v.size());
        // another mode within a transmission starts the codec anew
        VoiceTx m;
        m.tx.edge(kCall, 0, 2);
        for (int fn = 0; fn < 2; fn++) m.tx.vd2(kCall, fn);
        for (int fn = 0; fn < 2; fn++) m.tx.voiceFr(kCall, fn + 2);
        m.tx.edge(kCall, 2, 3);
        s = speak(m.tx.sym);
        CHECK(sameVoices(s, m.sent, 0, 20) && s.firsts == (std::vector<size_t>{0, 10}), "Wechsel von V/D-Modus 2 zu Voice FR in einer Sendung: Codec beginnt neu (Beginn bei Rahmen 0 und 10)");
        // Data FR, header and terminator carry no voice
        VoiceTx d;
        d.tx.call(kCall, 1, 8);
        s = speak(d.tx.sym);
        CHECK(s.v.empty(), "Data FR mit Kopf und Terminator: %zu Rahmen an den Codec", s.v.size());
        // a damaged FICH: that frame's voice is not handed over, the others are
        VoiceTx b;
        b.tx.call(kCall, 2, 4);
        std::vector<int> sym = b.tx.sym;
        for (int i = 0; i < 30; i++) sym[(size_t)(2 * 480 + 20 + 3 * i)] ^= 3;  // FICH of frame 1 (after header and frame 0)
        s = speak(sym);
        std::vector<YsfDecoder::Voice> got = s.v;
        bool ok = got.size() == 15;
        for (size_t i = 0; ok && i < 15; i++) ok = sameVoice(got[i], b.sent[i < 5 ? i : i + 5]);
        CHECK(ok, "FICH eines Rahmens zerstört: seine Sprache geht nicht an den Codec, die der anderen schon (%zu von 15)", got.size());
    }
    // the transmitter just stops
    {
        Heard h = hear(fmIq(c4fm(symbols(kCall, 2, 8, true, false), kFs, 900, 0, 0.05, 1.5), 0, 0.02f, rng));
        CHECK(h.ev.size() >= 2 && h.ev.back().kind == YsfDecoder::Event::End && isCall(h.ev.back()), "Sender ohne Terminator (nur Träger danach): Ende nach 0,5 s ohne Rahmen");
    }
    // a retune in a call onto a channel where another call runs (Voice FR: no callsigns until its
    // terminator). Another channel (half the 12.5 kHz spacing or more): the call ends there and the
    // frames that follow are a call of their own, without the old callsigns. Fine tuning: it goes on.
    for (int move : {12500, -6250, 6249, -300}) {
        const bool far = std::abs(move) >= 6250;
        const YsfTx::Call b{"CQCQCQ    ", "DL1BBB    ", "DB0BBB    ", "DB0CCC    "};
        std::vector<int> sym = symbols(kCall, 3, 6, true, false), sb = symbols(b, 3, 10, false, true);
        sym.insert(sym.end(), sb.begin(), sb.end());
        const size_t at = 2400 + 7 * 4800 + 7200;  // discriminator samples: lead, header + 6 frames, 1.5 frames of the second call
        YsfDecoder dec;
        dec.retuned(433000000);
        std::vector<YsfDecoder::Event> ev;
        size_t fed = 0, evBefore = 0, evAt = 0;
        bool done = false;
        receive(fmIq(c4fm(sym, kFs), 0, 0.02f, rng), kBw, [&](const float* x, size_t n) {
            for (size_t i = 0; i < n; i++, fed++) {
                if (fed == at) {
                    for (auto& e : dec.poll()) ev.push_back(e);
                    evBefore = ev.size();
                    dec.retuned(433000000 + move);
                    for (auto& e : dec.poll()) ev.push_back(e);
                    evAt = ev.size() - evBefore;
                    done = true;
                }
                dec.feed(x + i, 1);
            }
        }, [&] { for (auto& e : dec.poll()) ev.push_back(e); });
        int starts = 0, ends = 0;
        bool oldAfter = false;
        for (size_t i = 0; i < ev.size(); i++) {
            starts += ev[i].kind == YsfDecoder::Event::Start;
            ends += ev[i].kind == YsfDecoder::Event::End;
            if (i > evBefore) oldAfter |= ev[i].src == "N0CALL    " || ev[i].down == "DB0XYZ    ";
        }
        const bool before = evBefore == 1 && ev[0].kind == YsfDecoder::Event::Start && isCall(ev[0]);
        const bool last = !ev.empty() && ev.back().kind == YsfDecoder::Event::End && ev.back().src == "DL1BBB    ";
        if (far)
            CHECK(done && before && evAt == 1 && ev[evBefore].kind == YsfDecoder::Event::End && isCall(ev[evBefore]) && starts == 2 && ends == 2 && !oldAfter && last,
                  "Kanalwechsel im Gespräch (%d Hz): Ende beim Umstimmen (%zu Ereignis), danach ein eigenes Gespräch ohne die alten Rufzeichen (%d Beginn, %d Ende)", move, evAt, starts, ends);
        else
            CHECK(done && before && evAt == 0 && starts == 1 && ends == 1 && last, "Feinabstimmung im Gespräch (%d Hz): kein Ereignis beim Umstimmen (%zu), das Gespräch läuft weiter (%d Beginn, %d Ende)",
                  move, evAt, starts, ends);
    }
    for (double ferr : {-1500.0, -1000.0, -500.0, 500.0, 1000.0, 1500.0}) {
        Heard h = hear(fmIq(c4fm(symbols(kCall, 2, 16, false), kFs), ferr, 0.05f, rng));
        const auto* end = h.last(YsfDecoder::Event::End);
        CHECK(end && isCall(*end) && h.syncs == 17, "Ablage %+.0f Hz: %ld von 17 Rahmen, Rufzeichen", ferr, h.syncs);
        CHECK(std::fabs(h.dcHz - ferr) <= 150, "Ablage %+.0f Hz: der Decoder misst %+.0f Hz (freie Kanalsuche)", ferr, h.dcHz);
    }
    {
        YsfTx::Call c = kCall;
        c.dev = true;
        Heard h = hear(fmIq(c4fm(symbols(c, 2, 16), kFs, 450), 0, 0.05f, rng));
        const auto* end = h.last(YsfDecoder::Event::End);
        CHECK(end && isCall(*end) && end->narrow && h.syncs == 18, "halber Hub (+-450 / +-1350 Hz, Dev-Bit): %ld von 18 Rahmen, Rufzeichen", h.syncs);
        h = hear(fmIq(c4fm(symbols(kCall, 2, 16), kFs, 900, 0, 0.05, 0.05, true), 0, 0.05f, rng));
        CHECK(h.ev.empty() && h.syncs == 0, "umgekehrte Polarität (in der Norm nicht vorgesehen): nichts dekodiert");
    }
    for (double clock : {-150e-6, 150e-6}) {
        Heard h = hear(fmIq(c4fm(symbols(kCall, 2, 300), kFs, 900, clock), 300, 0.05f, rng));
        bool wrong = false;
        for (auto& e : h.ev) wrong = wrong || wrongCall(e);
        CHECK(h.syncs == 302 && !wrong && h.ev.back().kind == YsfDecoder::Event::End, "Symboltakt %+.0f ppm, 30 s: %ld von 302 Rahmen", clock * 1e6, h.syncs);
    }

    // ---- bit errors: within the codes' ability the fields are read, beyond it nothing wrong is shown
    {
        std::mt19937 rng(99);  // its own generator: the same trials with every compiler
        std::vector<int> f = YsfTx::fich(1, 0, 5, 7, 2, false, 17);
        auto d20 = YsfTx::two("ALL       ", "N0CALL    ");
        std::vector<int> d = YsfTx::dch(d20.data(), 20), d10 = YsfTx::dch(d20.data() + 10, 10);
        struct Part { const char* name; const std::vector<int>* dibits; } parts[] = {{"FICH (200 Bits)", &f}, {"DCH 20 Oktette (360 Bits)", &d}, {"DCH 10 Oktette (200 Bits)", &d10}};
        int wrong = 0;
        bool few = true;
        for (auto& p : parts) {
            const size_t n = 2 * p.dibits->size();
            printf("   Bitfehler %s, zufällig verteilt, je 400 Versuche, gelesen: ", p.name);
            for (int errors : {0, 3, 6, 10, 15, 20, 30, 50, 100}) {
                int ok = 0;
                for (int trial = 0; trial < 400; trial++) {
                    std::vector<float> soft(n);
                    for (size_t i = 0; i < n; i++) soft[i] = ((*p.dibits)[i / 2] >> (1 - i % 2)) & 1 ? 1.f : -1.f;
                    std::vector<bool> hit(n, false);
                    for (int k = 0; k < errors;) { size_t at = rng() % n; if (!hit[at]) { hit[at] = true; soft[at] = -soft[at]; k++; } }
                    uint8_t out[20];
                    if (p.dibits == &f) {
                        if (YsfDecoder::decodeFich(soft.data(), out)) { if (out[0] == 0x40 && out[1] == 0x2F && out[2] == 0x02 && out[3] == 17) ok++; else wrong++; }
                    } else if (p.dibits == &d) {
                        if (YsfDecoder::decodeDch(soft.data(), 180, out)) { if (!memcmp(out, d20.data(), 20)) ok++; else wrong++; }
                    } else {
                        if (YsfDecoder::decodeDch(soft.data(), 100, out)) { if (!memcmp(out, d20.data() + 10, 10)) ok++; else wrong++; }
                    }
                }
                printf("%d: %d  ", errors, ok);
                if (errors <= 3 && ok != 400) few = false;
            }
            printf("\n");
        }
        int accepted = 0;
        for (int trial = 0; trial < 20000; trial++) {
            float soft[360];
            for (auto& v : soft) v = rng() & 1 ? 1.f : -1.f;
            uint8_t out[20];
            accepted += YsfDecoder::decodeFich(soft, out) + YsfDecoder::decodeDch(soft, 180, out) + YsfDecoder::decodeDch(soft, 100, out);
        }
        CHECK(few && wrong == 0 && accepted <= 2, "bis 3 verstreute Bitfehler immer gelesen, in 10800 Versuchen %d falsche Inhalte; 60000 Felder aus Zufallsbits: %d angenommen (CRC-16: im Mittel 0,9)",
              wrong, accepted);
    }

    // ---- noise: header alone, and 8 frames of V/D mode 2 without header (late entry)
    {
        printf("   Rauschen (I/Q, Träger 0,5; S/N im 12,5-kHz-Kanal), je 50 Sendungen: Kopfrahmen gelesen / Späteinstieg V/D 2 in 0,8 s Ziel+Quelle / falsches Rufzeichen\n");
        int wrong = 0, clean = 0;
        for (float noise : {0.05f, 0.10f, 0.20f, 0.30f, 0.40f, 0.50f, 0.60f, 0.70f}) {
            int hdr = 0, late = 0;
            for (int i = 0; i < 50; i++) {
                Heard h = hear(fmIq(c4fm(symbols(kCall, 2, 0, true, false), kFs), 0, noise, rng));
                for (auto& e : h.ev) wrong += wrongCall(e);
                hdr += !h.ev.empty() && isCall(h.ev[0]);
                h = hear(fmIq(c4fm(symbols(kCall, 2, 8, false, false), kFs), 0, noise, rng));
                bool both = false;
                for (auto& e : h.ev) { wrong += wrongCall(e); both = both || (e.dst == "ALL       " && e.src == "N0CALL    "); }
                late += both;
            }
            printf("     %.2f (%4.1f dB): %2d / %2d\n", noise, 10 * std::log10(0.25 / (2 * noise * noise * 12500 / kFs)), hdr, late);
            if (noise <= 0.101f) clean += hdr + late;
        }
        // the noise differs from compiler to compiler (std::normal_distribution): one miss is allowed
        CHECK(clean >= 199 && wrong == 0, "Rauschen bis 0,10: %d von 200 gelesen; über die ganze Reihe %d falsche Rufzeichen", clean, wrong);
    }

    // ---- noise alone, and signals of the other modes
    {
        YsfDecoder dec;
        size_t events = 0;
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setInputRate(AnalogRx::kNarrowRate);
        rx.setOffset(kOff);
        rx.setDemod(Demod::NFM, kBw);
        rx.setSquelch(-200.f);
        rx.setSignallingSink([&](const float* x, size_t n) { dec.feed(x, n); });
        std::normal_distribution<float> nd(0, 0.3f);
        std::vector<uint8_t> cu8(65536);
        for (long left = 180L * AnalogRx::kNarrowRate * 2; left > 0; left -= (long)cu8.size()) {
            for (auto& v : cu8) v = (uint8_t)std::clamp((int)lrint(127.4 + 100 * nd(rng)), 0, 255);
            rx.onSamples(cu8.data(), cu8.size());
            events += dec.poll().size();
            ao.L.clear(); ao.R.clear();
        }
        CHECK(events == 0 && dec.syncs() == 0, "3 Minuten Rauschen: %zu Ereignisse, %ld Syncs", events, dec.syncs());
    }
    {
        Heard h = hear(fmIq(dpmrDeviation(40, rng), 0, 0.03f, rng), kBw, true);
        CHECK(h.ev.empty() && h.syncs == 0, "dPMR-Signal (6,4 s): System Fusion %zu Ereignisse, %ld Syncs", h.ev.size(), h.syncs);
        // a D-STAR transmission of 4 s
        DstarTx tx;
        tx.bitSync(); tx.frameSync();
        tx.sendHeader(DstarTx::header("DB0XYZ G", "DB0XYZ B", "CQCQCQ  ", "N0CALL  ", "ID51"));
        size_t at = 0;
        tx.superframes(9, {}, &at);
        tx.end();
        h = hear(fmIq(gmsk(tx.bits, kFs), 0, 0.03f, rng), kBw, true);
        CHECK(h.ev.empty() && h.syncs == 0 && h.dstarSyncs == 10, "D-STAR-Signal (4 s, vom D-STAR-Decoder mit %ld Syncs gelesen): System Fusion %zu Ereignisse, %ld Syncs", h.dstarSyncs, h.ev.size(), h.syncs);
    }
    for (int a = 1; a < argc; a++) {
        std::vector<float> x = readAudio(argv[a]);
        YsfDecoder dec;
        DmrDecoder dmr;
        for (size_t i = 0; i < x.size(); i += 4096) { size_t n = std::min<size_t>(4096, x.size() - i); dec.feed(&x[i], n); dmr.feed(&x[i], n); }
        const char* name = strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a];
        CHECK(x.size() > 48000 && dmr.syncs() > 10 && dec.poll().empty() && dec.syncs() == 0,
              "DMR-Testsender %s (%.1f s, vom DMR-Decoder mit %ld Syncs gelesen): System Fusion 0 Ereignisse, %ld Syncs", name, (double)x.size() / 48000, dmr.syncs(), dec.syncs());
    }
    if (argc < 2) printf("   (ohne DMR-Aufnahmen: ysf_test <Dateien aus dmr_test --samples> prüft auch DMR-Signale)\n");
    printf(fails ? "YSF TEST FAILED (%d)\n" : "ysf: all checks passed\n", fails);
    return fails ? 1 : 0;
}
