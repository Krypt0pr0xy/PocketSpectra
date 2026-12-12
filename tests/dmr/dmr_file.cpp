// dmr_file: replays a recording through the app's DMR receive path on the host and prints what
// the decoder makes of it, so recordings of real radios can be compared between two versions of
// the decoder.
//
// Input (by file name):
//   *.cu8   raw I/Q as the app records it (Extras > Aufnahmen > Rohsignal): unsigned 8 bit I/Q.
//           PS_<FUNCTION>_<centre Hz>_<sample rate>_<tuned Hz>_<date>.cu8 carries rate and channel
//           in its name; for other files give --rate and --offset. Goes through AnalogRx NFM
//           (12.5 kHz, squelch open) into its DmrDecoder, in blocks as the engine delivers them.
//           The rate must be 240000 (fixed channel) or 1920000 (channel scan), as in the app.
//   *.wav   discriminator audio, 48 kHz, 16 bit PCM (first channel), straight into DmrDecoder
//   other   discriminator audio, 48 kHz mono, raw float32
// Options:
//   --offset <Hz>   channel minus centre frequency (default: from the file name)
//   --rate <S/s>    sample rate of a .cu8 file (default: from the file name)
//   --bw <Hz>       NFM filter (default 12500, the app's "Auto" for DMR)
//   --afc           automatic fine tuning on (the app keeps the setting of the analog radio)
//   --compare       only what every version of the decoder can report, times in 10 ms steps:
//                   two runs can be compared with diff
//
// Output, one line per item, time in seconds from the start of the file:
//   EVENT       what the app gets (DigitalVoiceScreen): Header (talk group or target, source,
//               colour code, slot), VoiceStart, VoiceEnd. "from=embedded": a Header made of the
//               embedded signalling of the voice bursts (late entry), with the colour code
//               alone (tg=0 src=0) or with the IDs of the embedded LC. "encrypted": the call
//               is announced as encrypted (Privacy bit of an LC or a PI header); its voice
//               frames are not handed out, so there are no VOICE lines for it. alias="...",
//               position=latitude,longitude: talker alias and GPS Info of the embedded LC
//               (EMB-LC lines with flco 4-7 and 8). Capacity-Plus / Linked-Capacity-Plus: the
//               Motorola system as the app shows it (colour code, rest channel, site, neighbours,
//               busy logical slots with talk group G or radio ID P of a private or data call)
//   VOICE       a run of voice bursts in one slot without a gap (60 ms apart)
//   LC          header / terminator that passed all checks: sync, slot, colour code, FLCO, FID,
//               target, source, "privacy" if the Privacy bit of the service options is set
//   PI          PI header (announces an encrypted call) that passed all checks
//   REJECT      data burst left out: slot type not correctable (Golay), BPTC block not
//               correctable, LC checksum wrong (RS), CRC of a PI header wrong; embedded LC
//               whose BPTC block is not a code word or whose 5-bit checksum is wrong
//   EMB-LC      embedded LC of voice bursts B-E that passed all checks: slot, colour code of
//               the EMB, FLCO, FID, target, source
//   SUPERFRAME  voice superframe: sync of its burst A, slot, bursts handed out of 6, EMB fields
//               read (as a code word or corrected) of its bursts B-F. "sync-not-found": the
//               search did not find its burst A; it was read at its expected time, and of
//               its bursts only those confirmed (sync symbols, EMB) are handed out
//   SUMMARY     totals. "played / dropped": the app plays the slot that talks first and drops
//               the frames of the other one meanwhile (AnalogRx::voicePcm).
// LC, REJECT, SUPERFRAME and their totals need a decoder with DmrDecoder::setTrace.
//
// Build and run (from the repository root; on Linux leave out the three -D):
//   D=$(mktemp -d); A=app/src/main/cpp; mkdir $D/android; cp tests/android/log.h $D/android/
//   cp $A/{dsp,analog_rx,noise_reduction,rs41,sonde_fsk,dfm,m10,m20,vdl2,dmr,dpmr,rds,fifo_writer}.cpp $A/{dsp,analog_rx,wfm_monitor,signal_detector,voice_out,tone_squelch,noise_reduction,rs41,sonde_fsk,dfm,m10,m20,vdl2,dmr,dpmr,rds,common,fifo_writer}.h \
//      tests/dsp/audio_out.h tests/dmr/dmr_file.cpp $D/
//   g++ -O2 -std=c++17 -DF_SETPIPE_SZ=1031 -DSOCK_CLOEXEC=0 -DMSG_NOSIGNAL=0 -I$D -o $D/dmr_file $D/*.cpp -pthread
//   $D/dmr_file recording.cu8
// The decoder of another commit for a comparison: before the g++ line,
//   git show <commit>:app/src/main/cpp/dmr.cpp > $D/dmr.cpp; git show <commit>:app/src/main/cpp/dmr.h > $D/dmr.h
// then: diff <($D1/dmr_file --compare x.cu8) <($D2/dmr_file --compare x.cu8)
// Sample recordings: build tests/dmr/dmr_test.cpp the same way and run it with --samples <dir>.
#include "analog_rx.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

namespace {
bool endsWith(const std::string& s, const char* e) { return s.size() >= strlen(e) && s.compare(s.size() - strlen(e), strlen(e), e) == 0; }

const char* const kSyncName[8] = {"BS-data", "BS-voice", "MS-data", "MS-voice", "DM1-data", "DM1-voice", "DM2-data", "DM2-voice"};
// ETSI TS 102 361-1 table 9.22
const char* const kDataType[16] = {"PI-Header", "Voice-LC-Header", "Terminator-with-LC", "CSBK", "MBC-Header", "MBC-Continuation", "Data-Header", "Rate-1/2-Data",
                                   "Rate-3/4-Data", "Idle", "Rate-1-Data", "Unified-Single-Block", "reserved-12", "reserved-13", "reserved-14", "reserved-15"};

struct Report {
    bool compare = false;
    std::vector<std::pair<double, std::string>> lines;
    long now = 0;  // 48 kHz samples fed so far

    void add(double t, const char* fmt, ...) __attribute__((format(printf, 3, 4))) {
        char b[256];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(b, sizeof b, fmt, ap);
        va_end(ap);
        lines.push_back({compare ? std::round(t * 100) / 100 : t, b});
    }
    void print() {
        std::stable_sort(lines.begin(), lines.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (auto& l : lines) printf(compare ? "%8.2f %s\n" : "%9.3f %s\n", l.first, l.second.c_str());
    }

    // voice frames as the sink gets them: runs per slot, and the app's choice of the slot to play
    struct Run { long first = 0, last = -1; int frames = 0; } run[3];
    long frames[3] = {0, 0, 0}, runs[3] = {0, 0, 0};
    int playSlot = 0;
    long lastPlayed = 0, played = 0, dropped = 0;
    // More than this between two frames of a slot = a burst is missing. Bursts are 60 ms apart
    // and the time is only known per block (10 to 34 ms): 85 ms separates one from two periods.
    static constexpr long kGap = 4080;
    void closeRun(int s) {
        Run& r = run[s];
        if (r.frames) {
            add(r.first / 48000.0, "VOICE      slot=%d bursts=%d", s, (r.frames + 2) / 3);
            runs[s]++;
        }
        r = Run();
    }
    void frame(int slot) {
        if (slot < 0 || slot > 2) return;
        Run& r = run[slot];
        if (r.frames && now - r.last > kGap) closeRun(slot);
        if (!r.frames) r.first = now;
        r.last = now;
        r.frames++;
        frames[slot]++;
        // AnalogRx: sink filter (analog_rx.cpp, the lambda in the constructor) and voicePcm()
        if (playSlot == 0 || now - lastPlayed > 24000) playSlot = slot;
        if (slot != playSlot) { dropped++; return; }
        lastPlayed = now;
        played++;
    }

    void event(const DmrDecoder::Event& e) {
        double t = now / 48000.0;
        if (e.kind == DmrDecoder::Event::VoiceStart) return add(t, "EVENT      VoiceStart slot=%d", e.slot);
        const char* from = "";
#ifdef DMR_DECODER_EMB
        if (e.embedded && !compare) from = " from=embedded";
#endif
        const char* enc = "";
#ifdef DMR_DECODER_PRIVACY
        if (e.encrypted && !compare) enc = " encrypted";
#endif
        std::string more;
#ifdef DMR_DECODER_ALIAS
        if (!compare && !e.alias.empty()) more += " alias=\"" + e.alias + "\"";
        if (!compare && e.position) { char b[64]; snprintf(b, sizeof b, " position=%.5f,%.5f", e.latitude, e.longitude); more += b; }
#endif
        add(t, "EVENT      %s slot=%d cc=%d %s=%u src=%u%s%s%s", e.kind == DmrDecoder::Event::Header ? "Header" : "VoiceEnd", e.slot, e.colorCode, e.group ? "tg" : "to", e.dst, e.src, from, enc, more.c_str());
    }
#ifdef DMR_DECODER_CAPPLUS
    // Capacity Plus as the app gets it: printed when it is first known and when it changes
    std::string capLast;
    void capacityPlus(DmrDecoder& dec) {
        DmrDecoder::CapacityPlus c;
        if (!dec.capacityPlus(&c)) return;
        std::string s = (c.linked ? "Linked-Capacity-Plus" : "Capacity-Plus") + std::string(" cc=") + std::to_string(c.colorCode) +
                        " rest=" + std::to_string(c.rest) + " site=" + std::to_string(c.site) + " neighbours=";
        for (int i = 0; i < c.neighbours; i++) s += (i ? "," : "") + std::to_string(c.neighbourSite[i]) + ":" + std::to_string(c.neighbourRest[i]);
        s += " busy=";
        if (!c.busyKnown) s += "?";
        for (int i = 0; c.busyKnown && i < c.busyCount; i++)
            s += (i ? "," : "") + std::to_string(c.busy[i].lsn) + (c.busy[i].priv ? ":P:" : ":G:") + std::to_string(c.busy[i].id);
        if (s != capLast) add(now / 48000.0, "EVENT      %s", s.c_str());
        capLast = s;
    }
#else
    void capacityPlus(DmrDecoder&) {}
#endif

#ifdef DMR_DECODER_TRACE
    struct Sf { long start = -1; int sync = 0, bursts = 0, emb = 0, read = 0; bool found = true; } sf[3];
    long sfNotFound = 0, droppedBursts = 0;
    long emb[4] = {0, 0, 0, 0}, embLc[3] = {0, 0, 0}, pi = 0, rejCrc = 0, withheld = 0;
    long sfStarted = 0, sfComplete = 0, lcOk[3] = {0, 0, 0}, rejSlotType = 0, rejBptc = 0, rejRs = 0;
    std::map<int, long> csbk;  // FID << 8 | CSBKO -> CSBKs that passed BPTC and CRC
    long csbkBptc = 0, csbkCrc = 0;  // CSBKs rejected (not in the header / PI lines)
    std::map<int, long> otherData;
    void closeSf(int s) {
        Sf& f = sf[s];
        if (f.start >= 0 && f.bursts > 0) {  // (nothing handed out: the transmission had ended)
#ifdef DMR_DECODER_EMB
            add(f.start / 48000.0, "SUPERFRAME slot=%d sync=%s bursts=%d/6 emb=%d/%d%s", s, kSyncName[f.sync], f.bursts, f.emb, f.read - 1, f.found ? "" : " sync-not-found");
            sfNotFound += !f.found;
#else
            add(f.start / 48000.0, "SUPERFRAME slot=%d sync=%s bursts=%d/6", s, kSyncName[f.sync], f.bursts);
#endif
            sfStarted++;
            sfComplete += f.bursts == 6;
        }
        f = Sf();
    }
    void burst(const DmrDecoder::Burst& b) {
        double t = b.syncEnd / 48000.0;
        const char* sync = kSyncName[b.sync >= 0 ? b.sync : b.origin];
        const char* privacy = "";
#ifdef DMR_DECODER_PRIVACY
        if (b.privacy) privacy = " privacy";
        withheld += b.result == DmrDecoder::Burst::Voice && b.privacy;
#endif
        switch (b.result) {
            case DmrDecoder::Burst::Voice:
                if (b.sync >= 0) { closeSf(b.slot); sf[b.slot].start = b.syncEnd; sf[b.slot].sync = b.sync; }
#ifdef DMR_DECODER_CHAIN
                if (b.sync < 0 && b.index == 0) { closeSf(b.slot); sf[b.slot].start = b.syncEnd; sf[b.slot].sync = b.origin; sf[b.slot].found = false; }
                if (b.dropped) { droppedBursts++; sf[b.slot].bursts--; }
#endif
                sf[b.slot].read++;
                sf[b.slot].bursts++;
#ifdef DMR_DECODER_EMB
                emb[b.emb]++;
                sf[b.slot].emb += b.emb == DmrDecoder::Burst::EmbFixed || b.emb == DmrDecoder::Burst::EmbClean;
#endif
                break;
#ifdef DMR_DECODER_EMB
            case DmrDecoder::Burst::EmbLc:
                embLc[0]++;
                add(t, "EMB-LC     slot=%d sync=%s cc=%d flco=%d fid=%d dst=%u src=%u%s", b.slot, sync, b.colorCode, b.flco, b.fid, b.dst, b.src, privacy);
                break;
            case DmrDecoder::Burst::EmbLcBptc: embLc[1]++; add(t, "REJECT     slot=%d sync=%s cc=%d embedded LC BPTC", b.slot, sync, b.embCc); break;
            case DmrDecoder::Burst::EmbLcChecksum: embLc[2]++; add(t, "REJECT     slot=%d sync=%s cc=%d embedded LC checksum", b.slot, sync, b.embCc); break;
#endif
#ifdef DMR_DECODER_PRIVACY
            case DmrDecoder::Burst::PiHeader: pi++; add(t, "PI         PI-Header slot=%d sync=%s cc=%d", b.slot, sync, b.colorCode); break;
            case DmrDecoder::Burst::CrcBad:
                (b.dataType == 3 ? csbkCrc : rejCrc)++;
                add(t, "REJECT     slot=%d sync=%s cc=%d %s CRC", b.slot, sync, b.colorCode, kDataType[b.dataType]);
                break;
#endif
            case DmrDecoder::Burst::Lc:
                lcOk[b.dataType]++;
                add(t, "LC         %s slot=%d sync=%s cc=%d flco=%d fid=%d dst=%u src=%u%s", kDataType[b.dataType], b.slot, sync, b.colorCode, b.flco, b.fid, b.dst, b.src, privacy);
                break;
            case DmrDecoder::Burst::OtherData: otherData[b.dataType]++; break;
#ifdef DMR_DECODER_CAPPLUS
            case DmrDecoder::Burst::Csbk: otherData[b.dataType]++; csbk[b.fid << 8 | b.csbko]++; break;
#endif
            case DmrDecoder::Burst::SlotTypeBad: rejSlotType++; add(t, "REJECT     slot=%d sync=%s slot-type (Golay)", b.slot, sync); break;
            case DmrDecoder::Burst::BptcBad: (b.dataType == 3 ? csbkBptc : rejBptc)++; add(t, "REJECT     slot=%d sync=%s cc=%d %s BPTC", b.slot, sync, b.colorCode, kDataType[b.dataType]); break;
            case DmrDecoder::Burst::RsBad: rejRs++; add(t, "REJECT     slot=%d sync=%s cc=%d %s checksum (RS)", b.slot, sync, b.colorCode, kDataType[b.dataType]); break;
        }
    }
#endif

    void summary(long syncs) {
        for (int s = 0; s < 3; s++) closeRun(s);
#ifdef DMR_DECODER_TRACE
        if (!compare) for (int s = 0; s < 3; s++) closeSf(s);
#endif
        print();
        printf("SUMMARY length=%.2f s syncs=%ld\n", now / 48000.0, syncs);
        for (int s = 1; s <= 2; s++) printf("SUMMARY slot=%d voice-bursts=%ld runs=%ld\n", s, (frames[s] + 2) / 3, runs[s]);
        printf("SUMMARY app-audio frames played=%ld dropped-other-slot=%ld\n", played, dropped);
#ifdef DMR_DECODER_TRACE
        if (compare) return;
        printf("SUMMARY superframes started=%ld complete-6/6=%ld incomplete=%ld\n", sfStarted, sfComplete, sfStarted - sfComplete);
        printf("SUMMARY headers=%ld terminators=%ld rejected: slot-type=%ld bptc=%ld checksum=%ld\n", lcOk[1], lcOk[2], rejSlotType, rejBptc, rejRs);
        for (auto& o : otherData) printf("SUMMARY other data bursts: %s=%ld\n", kDataType[o.first], o.second);
#ifdef DMR_DECODER_CAPPLUS
        printf("SUMMARY csbk rejected: bptc=%ld crc=%ld\n", csbkBptc, csbkCrc);
        for (auto& o : csbk) printf("SUMMARY csbk passed crc: fid=%02X opcode=%02X n=%ld\n", o.first >> 8, o.first & 0x3F, o.second);
#endif
#ifdef DMR_DECODER_EMB
        printf("SUMMARY emb as-sent=%ld corrected=%ld unreadable=%ld embedded-lc: accepted=%ld rejected: bptc=%ld checksum=%ld\n",
               emb[DmrDecoder::Burst::EmbClean], emb[DmrDecoder::Burst::EmbFixed], emb[DmrDecoder::Burst::EmbBad], embLc[0], embLc[1], embLc[2]);
#endif
#ifdef DMR_DECODER_PRIVACY
        printf("SUMMARY privacy: pi-headers=%ld rejected-crc=%ld voice-bursts-withheld=%ld\n", pi, rejCrc, withheld);
#endif
#ifdef DMR_DECODER_CHAIN
        printf("SUMMARY superframes read without a found sync=%ld voice bursts not confirmed and dropped=%ld\n", sfNotFound, droppedBursts);
#endif
#endif
    }
};

void attach(DmrDecoder& dec, Report& rep) {
    dec.setVoiceSink([&rep](int slot, const char[4][24]) { rep.frame(slot); });
#ifdef DMR_DECODER_TRACE
    if (!rep.compare) dec.setTrace([&rep](const DmrDecoder::Burst& b) { rep.burst(b); });
#endif
}
}  // namespace

int main(int argc, char** argv) {
    Report rep;
    std::string path;
    double offset = NAN;
    long rate = 0;
    int bw = 12500;
    bool afc = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--compare") rep.compare = true;
        else if (a == "--afc") afc = true;
        else if (a == "--offset" && i + 1 < argc) offset = atof(argv[++i]);
        else if (a == "--rate" && i + 1 < argc) rate = atol(argv[++i]);
        else if (a == "--bw" && i + 1 < argc) bw = atoi(argv[++i]);
        else if (a[0] != '-' && path.empty()) path = a;
        else path.clear(), i = argc;
    }
    if (path.empty()) {
        fprintf(stderr, "usage: dmr_file [--compare] [--offset Hz] [--rate S/s] [--bw Hz] [--afc] <file.cu8 | file.wav | file.f32>\n");
        return 2;
    }
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { perror(path.c_str()); return 1; }
    const std::string name = path.substr(path.find_last_of('/') + 1);

    if (endsWith(name, ".cu8")) {
        // PS_<FUNCTION>_<centre Hz>_<sample rate>_<tuned Hz>_<date>.cu8 (Recordings.kt)
        long long centre = 0, tuned = 0;
        long nameRate = 0;
        char fn[32];
        if (sscanf(name.c_str(), "PS_%31[A-Z0-9]_%lld_%ld_%lld_", fn, &centre, &nameRate, &tuned) == 4) {
            if (!rate) rate = nameRate;
            if (std::isnan(offset)) offset = (double)(tuned - centre);
        }
        if (rate != AnalogRx::kNarrowRate && rate != AnalogRx::kInputRate) {
            fprintf(stderr, "sample rate %ld: AnalogRx takes %d or %d S/s (--rate)\n", rate, AnalogRx::kNarrowRate, AnalogRx::kInputRate);
            return 2;
        }
        if (std::isnan(offset)) { fprintf(stderr, "no channel offset in the file name: give --offset <Hz>\n"); return 2; }
        printf("INPUT %s: I/Q %ld S/s, channel %+.0f Hz, NFM %d Hz%s\n", name.c_str(), rate, offset, bw, afc ? ", AFC" : "");
        AudioOut ao;
        AnalogRx rx(ao);
        rx.setInputRate((int)rate);  // as Engine::setMode / Radio.tuneVoice
        rx.setOffset(offset);
        rx.setDemod(Demod::NFM, bw);
        rx.setSquelch(-200.f);       // Radio.voiceSquelchNative(): "Aus"
        rx.setAfc(afc);
        attach(rx.dmr, rep);
        rx.setDmrDecoder(true);
        std::vector<uint8_t> buf(rate == AnalogRx::kNarrowRate ? 4 * 4096 : 16 * 4096);  // Engine::setMode
        size_t n;
        while ((n = fread(buf.data(), 1, buf.size(), f)) > 1) {
            rx.onSamples(buf.data(), n & ~(size_t)1);
            rep.now += (long)ao.L.size();
            ao.L.clear();
            ao.R.clear();
            for (auto& e : rx.dmr.poll()) rep.event(e);
            rep.capacityPlus(rx.dmr);
        }
        rep.summary(rx.dmr.syncs());
    } else {
        std::vector<float> x;
        if (endsWith(name, ".wav")) {
            uint8_t h[12];
            uint32_t fmtRate = 0;
            uint16_t channels = 0, bits = 0, format = 0;
            bool data = false;
            if (fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) {
                uint8_t c[8];
                while (!data && fread(c, 1, 8, f) == 8) {
                    uint32_t len = c[4] | c[5] << 8 | c[6] << 16 | (uint32_t)c[7] << 24;
                    if (!memcmp(c, "fmt ", 4) && len >= 16) {
                        uint8_t m[16];
                        if (fread(m, 1, 16, f) != 16) break;
                        format = (uint16_t)(m[0] | m[1] << 8);
                        channels = (uint16_t)(m[2] | m[3] << 8);
                        fmtRate = m[4] | m[5] << 8 | m[6] << 16 | (uint32_t)m[7] << 24;
                        bits = (uint16_t)(m[14] | m[15] << 8);
                        fseek(f, (long)(len - 16 + (len & 1)), SEEK_CUR);
                    } else if (!memcmp(c, "data", 4)) {
                        data = true;
                    } else {
                        fseek(f, (long)(len + (len & 1)), SEEK_CUR);
                    }
                }
            }
            if (!data || format != 1 || bits != 16 || fmtRate != 48000 || channels < 1) {
                fprintf(stderr, "%s: need a 48 kHz 16 bit PCM WAV (this one: format %u, %u Hz, %u bit, %u channels)\n", name.c_str(), format, fmtRate, bits, channels);
                return 2;
            }
            std::vector<int16_t> s(channels);
            while (fread(s.data(), 2, channels, f) == channels) x.push_back(s[0] / 32768.f);
        } else {
            float v[4096];
            size_t n;
            while ((n = fread(v, 4, 4096, f)) > 0) x.insert(x.end(), v, v + n);
        }
        printf("INPUT %s: discriminator audio 48 kHz, %s\n", name.c_str(), endsWith(name, ".wav") ? "16 bit WAV" : "float32");
        DmrDecoder dec;
        attach(dec, rep);
        dec.reset();
        for (size_t i = 0; i < x.size(); i += 480) {
            size_t n = std::min<size_t>(480, x.size() - i);
            dec.feed(x.data() + i, n);
            rep.now += (long)n;
            for (auto& e : dec.poll()) rep.event(e);
            rep.capacityPlus(dec);
        }
        rep.summary(dec.syncs());
    }
    fclose(f);
    return 0;
}
