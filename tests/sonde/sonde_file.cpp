// sonde_file: replays an I/Q recording of a radiosonde through the app's receive path on the
// host (AnalogRx NFM with the RS41, DFM, M10 and M20 decoders, as the sonde function runs them)
// and prints what the decoders make of it.
//
// Input (by file name):
//   *.cu8   raw I/Q as the app records it (Extras > Aufnahmen > Rohsignal): unsigned 8 bit I/Q.
//           PS_<FUNCTION>_<centre Hz>_<sample rate>_<tuned Hz>_<date>.cu8 carries rate and channel
//           in its name; for other files give --rate and --offset
//   *.wav   stereo: I/Q (left I, right Q), 8 bit unsigned or 16 bit; rate from the header.
//           mono: the audio of an FM receiver (discriminator), 48 kHz (other rates from 24 kHz:
//           without the RS41 decoder). It goes straight into
//           the four decoders, without the receive path (no filter, no fine tuning);
//           --swap turns its polarity
//   other   I/Q as raw float32 pairs; needs --rate
// A .cu8 at 240 kS/s or 1.92 MS/s (what the app records) goes into the receiver as it is.
// Other files, and any file with --swap or --noise, are brought to 240 kS/s here: the
// channel is first moved to the centre, then each output sample is interpolated with a windowed
// sinc over +-16 input samples (cut-off at the lower of the two Nyquist frequencies). The
// result is scaled to a mean level of a quarter of full scale, put on a channel 40 kHz beside
// the centre and rounded to 8 bit, i.e. to what the stick delivers.
// Other input, without the receive path (the frame logic of the decoders on data of real sondes):
//   --symbols <file>  half-bit symbols of a DFM as bytes 0 / 1, 2500 per second (the "--bin"
//                     input of the reference decoder); sent as an ideal discriminator signal
//   --frames <file>   M10 / M20 frames as hex text, one per line (blanks allowed, everything
//                     from '#' on is a comment; "[OK]" / "[NO]" there is the checksum verdict
//                     of the decoder that wrote the file and is compared with ours). Each frame
//                     is coded and sent as an ideal discriminator signal.
// Options:
//   --rate <S/s>     sample rate of the file
//   --offset <Hz>    channel minus centre frequency of the file (default 0, or from the name)
//   --bw <Hz>        NFM channel filter (default 15000, the width of the search)
//   --swap           swap I and Q (mirrors the spectrum; some recordings are stored that way)
//   --noise <dB>     add white noise, its power in the 240 kHz of the receiver relative to the
//                    mean power of the recording (e.g. -3)
//   --afc            automatic fine tuning on, as the sonde function runs: the receiver follows
//                    a signal that sits beside the channel (up to half the filter width)
//   --app            as the app runs a channel: --afc, and the filter goes to 20 kHz when M10 or
//                    M20 frame starts arrive (asked every 0.5 s, like SondeFilter)
//   --skip <s>       start that many seconds into the file
//   --no-rs          RS41 without the Reed-Solomon correction (blocks are only CRC-checked)
//   --seconds <n>    only the first n seconds of the file
//   --scan           no decoding: where the power sits in the file (to find --offset)
//   --quiet          only the summary
//
// Output: one FRAME line per decoded frame (time in the file, type, serial, frame number,
// position, height, velocity east/north/up, satellites, battery; "-" = not sent) and a SUMMARY
// with frame starts, frames and frames with a position per decoder and the Reed-Solomon counters of the RS41.
//
// A frame of a --frames file that is not reported has a LOST line with the reason seen from
// outside (checksum verdict of the file).
//
// Build and run (from the repository root; on Linux leave out the -D):
//   D=$(mktemp -d); A=app/src/main/cpp; mkdir $D/android; cp tests/android/log.h $D/android/
//   cp $A/{dsp,analog_rx,noise_reduction,rs41,sonde_fsk,dfm,m10,m20,vdl2,dmr,dpmr,rds,fifo_writer}.cpp $A/*.h tests/dsp/audio_out.h tests/sonde/sonde_tx.h tests/sonde/sonde_file.cpp $D/
//   g++ -O2 -std=c++17 -DF_SETPIPE_SZ=1031 -I$D -o $D/sonde_file $D/sonde_file.cpp $D/{dsp,analog_rx,noise_reduction,rs41,sonde_fsk,dfm,m10,m20,vdl2,dmr,dpmr,rds,fifo_writer}.cpp -pthread
//   $D/sonde_file --rate 96000 recording.bin
#include "analog_rx.h"
#include "sonde_tx.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>

typedef std::complex<float> cfl;
static const double kOut = AnalogRx::kNarrowRate, kChannel = 40000;

static bool ends(const std::string& s, const char* e) { size_t n = strlen(e); return s.size() >= n && !strcasecmp(s.c_str() + s.size() - n, e); }

// reads the whole file as complex samples; rate is set from a WAV header or the app's file name
static void print(const SondeFrame& f, double at) {
    char sats[16] = "-", batt[16] = "-";
    if (f.sats >= 0) snprintf(sats, sizeof sats, "%d", f.sats);
    if (f.batteryV > 0) snprintf(batt, sizeof batt, "%.1f V", f.batteryV);
    printf("FRAME %7.2f s  %-6s serial=%-12s frame=%-6d", at, f.type.c_str(), f.serial.empty() ? "-" : f.serial.c_str(), f.frame);
    if (f.hasPos) printf(" lat=%.5f lon=%.5f alt=%.1f m  vE=%+.2f vN=%+.2f vU=%+.2f m/s", f.lat, f.lon, f.alt, f.vE, f.vN, f.vU);
    else printf(" no position");
    printf("  sats=%s battery=%s\n", sats, batt);
}

// The decoders alone, fed with discriminator samples (the RS41 decoder only at 48 kS/s).
struct Decoders {
    int rate;
    Rs41Decoder rs41;
    DfmDecoder dfm;
    M10Decoder m10;
    M20Decoder m20;
    explicit Decoders(int r = 48000) : rate(r), dfm(r), m10(r), m20(r) {}
    long frames[4] = {0, 0, 0, 0}, withPos[4] = {0, 0, 0, 0};
    int feed(const float* x, size_t n, double at, bool quiet) {  // returns the frames reported
        if (rate == Rs41Decoder::kRate) rs41.feed(x, n);
        dfm.feed(x, n);
        m10.feed(x, n);
        m20.feed(x, n);
        int got = 0, k = 0;
        for (auto v : {rs41.poll(), dfm.poll(), m10.poll(), m20.poll()}) {
            for (auto& f : v) {
                frames[k]++;
                withPos[k] += f.hasPos;
                got++;
                if (!quiet) print(f, at);
            }
            k++;
        }
        return got;
    }
    void summary() {
        const char* names[] = {"RS41", "DFM", "M10", "M20"};
        const long syncs[] = {rs41.syncs(), dfm.syncs(), m10.syncs(), m20.syncs()};
        for (int i = 0; i < 4; i++) printf("SUMMARY %-4s frame starts %4ld, frames %4ld, with position %4ld\n", names[i], syncs[i], frames[i], withPos[i]);
        if (dfm.syncs()) printf("SUMMARY DFM polarity: header matched %s\n", dfm.inverted() ? "inverted (lower frequency = symbol 1)" : "as written (higher frequency = symbol 1)");
        printf("SUMMARY RS41 Reed-Solomon: %ld frames corrected (%ld bytes), %ld not correctable\n", rs41.framesCorrected(), rs41.bytesCorrected(), rs41.framesUncorrectable());
    }
};

// mono WAV: discriminator audio at 48 kHz
static int audio(const std::string& path, bool invert, bool quiet, bool correct) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return 2;
    std::vector<uint8_t> raw;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) raw.insert(raw.end(), buf, buf + n);
    fclose(f);
    int channels = 0, bits = 0, rate = 0;
    size_t pos = 12, data = 0, len = 0;
    while (pos + 8 <= raw.size()) {
        uint32_t sz = raw[pos + 4] | raw[pos + 5] << 8 | raw[pos + 6] << 16 | (uint32_t)raw[pos + 7] << 24;
        if (!memcmp(&raw[pos], "fmt ", 4) && pos + 24 <= raw.size()) {
            channels = raw[pos + 10];
            rate = raw[pos + 12] | raw[pos + 13] << 8 | raw[pos + 14] << 16;
            bits = raw[pos + 22];
        } else if (!memcmp(&raw[pos], "data", 4)) {
            data = pos + 8;
            len = std::min<size_t>(sz, raw.size() - data);
            break;
        }
        pos += 8 + sz + (sz & 1);
    }
    if (channels != 1 || rate < 24000 || (bits != 8 && bits != 16) || !data) { fprintf(stderr, "audio: need a mono WAV of at least 24 kHz, 8 or 16 bit\n"); return 2; }
    std::vector<float> x;
    if (bits == 8) for (size_t i = 0; i < len; i++) x.push_back((raw[data + i] - 128) / 128.f);
    else for (size_t i = 0; i + 1 < len; i += 2) x.push_back((int16_t)(raw[data + i] | raw[data + i + 1] << 8) / 32768.f);
    if (invert) for (float& v : x) v = -v;
    printf("FILE %.1f s of discriminator audio at %d Hz%s\n", x.size() / (double)rate, rate, invert ? ", inverted" : "");
    Decoders d(rate);
    d.rs41.setCorrection(correct);
    if (rate != Rs41Decoder::kRate) printf("FILE not at 48 kHz: without the RS41 decoder\n");
    for (size_t i = 0; i < x.size(); i += 4800) d.feed(&x[i], std::min<size_t>(4800, x.size() - i), i / (double)rate, quiet);
    d.summary();
    return 0;
}

// DFM half-bit symbols as bytes 0 / 1
static int symbols(const std::string& path, bool invert, bool quiet) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return 2;
    Symbols sym;
    int c;
    while ((c = fgetc(f)) != EOF) if (c == 0 || c == 1) sym.push_back((uint8_t)(invert ? !c : c));
    fclose(f);
    printf("FILE %zu symbols = %.1f s at 2500 symbols/s%s\n", sym.size(), sym.size() / 2500.0, invert ? ", inverted" : "");
    const auto x = ideal(sym, 2500, 48000);
    Decoders d;
    for (size_t i = 0; i < x.size(); i += 4800) d.feed(&x[i], std::min<size_t>(4800, x.size() - i), i / 48000.0, quiet);
    d.summary();
    return 0;
}

// M10 / M20 frames as hex text
static int frames(const std::string& path, bool quiet) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return 2;
    Decoders d;
    char line[2048];
    long total = 0, reported = 0, okReported = 0, okLost = 0, noReported = 0, noLost = 0, unmarked = 0;
    while (fgets(line, sizeof line, f)) {
        const bool ok = strstr(line, "[OK]"), no = strstr(line, "[NO]");
        if (char* h = strchr(line, '#')) *h = 0;
        std::vector<uint8_t> b;
        for (char* tok = strtok(line, " \t\r\n|"); tok; tok = strtok(nullptr, " \t\r\n|")) {
            const size_t n = strlen(tok);
            if (n % 2 || strspn(tok, "0123456789abcdefABCDEF") != n) continue;
            unsigned v;
            for (size_t i = 0; i < n; i += 2) { sscanf(tok + i, "%2x", &v); b.push_back((uint8_t)v); }
        }
        if (b.size() < 30 || b.size() < (size_t)b[0] + 1) continue;
        b.resize((size_t)b[0] + 1);
        const bool m20 = b[1] == 0x20;
        total++;
        Symbols sym;
        idle(sym, 100);
        b.push_back(0);  // the coding runs on for a moment: the last bit is read against what follows it
        meteomodemFrame(sym, b);
        idle(sym, 100);
        const auto x = ideal(sym, m20 ? 9600 : 9615, 48000);
        const int got = d.feed(x.data(), x.size(), (double)total, quiet);
        reported += got > 0;
        if (ok) (got ? okReported : okLost)++;
        else if (no) (got ? noReported : noLost)++;
        else unmarked++;
        if (got && no) printf("NOTE  frame %ld of the file is reported, the file says checksum wrong: %02X %02X ... %02X %02X\n", total, b[0], b[1], b[b.size() - 3], b[b.size() - 2]);
        if (!got && !quiet) printf("LOST  frame %ld of the file, length 0x%02X type 0x%02X%s\n", total, b[0], b[1], ok ? ", file says checksum OK" : no ? ", file says checksum wrong" : "");
    }
    fclose(f);
    printf("FILE %ld frames as hex text\n", total);
    d.summary();
    printf("SUMMARY checksum against the file: marked OK %ld reported, %ld not; marked wrong %ld reported, %ld not; unmarked %ld\n", okReported, okLost, noReported, noLost, unmarked);
    return 0;
}

static bool load(const std::string& path, std::vector<cfl>& iq, double& rate, double& offset, bool offsetGiven) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> raw;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) raw.insert(raw.end(), buf, buf + n);
    fclose(f);
    if (ends(path, ".wav")) {
        // RIFF: find "fmt " and "data"
        int channels = 0, bits = 0;
        size_t pos = 12, data = 0, len = 0;
        while (pos + 8 <= raw.size()) {
            uint32_t sz = raw[pos + 4] | raw[pos + 5] << 8 | raw[pos + 6] << 16 | (uint32_t)raw[pos + 7] << 24;
            if (!memcmp(&raw[pos], "fmt ", 4) && pos + 24 <= raw.size()) {
                channels = raw[pos + 10];
                rate = raw[pos + 12] | raw[pos + 13] << 8 | raw[pos + 14] << 16 | (uint32_t)raw[pos + 15] << 24;
                bits = raw[pos + 22];
            } else if (!memcmp(&raw[pos], "data", 4)) {
                data = pos + 8;
                len = std::min<size_t>(sz, raw.size() - data);
                break;
            }
            pos += 8 + sz + (sz & 1);
        }
        if (channels != 2 || (bits != 8 && bits != 16) || !data) { fprintf(stderr, "WAV: need stereo (I/Q) with 8 or 16 bit\n"); return false; }
        if (bits == 8) for (size_t i = 0; i + 1 < len; i += 2) iq.emplace_back((raw[data + i] - 128) / 128.f, (raw[data + i + 1] - 128) / 128.f);
        else for (size_t i = 0; i + 3 < len; i += 4)
            iq.emplace_back((int16_t)(raw[data + i] | raw[data + i + 1] << 8) / 32768.f, (int16_t)(raw[data + i + 2] | raw[data + i + 3] << 8) / 32768.f);
    } else if (ends(path, ".cu8")) {
        long long centre, tuned;
        int r;
        size_t slash = path.find_last_of('/');
        std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
        size_t us = name.find('_', 3);  // after PS_<FUNCTION>
        if (!name.compare(0, 3, "PS_") && us != std::string::npos && sscanf(name.c_str() + us, "_%lld_%d_%lld_", &centre, &r, &tuned) == 3) {
            if (rate <= 0) rate = r;
            if (!offsetGiven) offset = (double)(tuned - centre);
        }
        for (size_t i = 0; i + 1 < raw.size(); i += 2) iq.emplace_back((raw[i] - 127.4f) / 128.f, (raw[i + 1] - 127.4f) / 128.f);
    } else {
        for (size_t i = 0; i + 7 < raw.size(); i += 8) {
            float v[2];
            memcpy(v, &raw[i], 8);
            iq.emplace_back(v[0], v[1]);
        }
    }
    return true;
}

static void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const std::complex<double> w = std::polar(1.0, -2 * M_PI / len);
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> x = 1;
            for (size_t k = 0; k < len / 2; k++, x *= w) {
                auto u = a[i + k], v = a[i + k + len / 2] * x;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
}

// mean spectrum of the file in 1024 bins; prints the strongest 3 kHz wide places
static void scan(const std::vector<cfl>& iq, double rate) {
    const size_t n = 1024;
    std::vector<double> p(n, 0);
    std::vector<std::complex<double>> a(n);
    size_t blocks = 0;
    for (size_t at = 0; at + n <= iq.size(); at += n * 4, blocks++) {
        for (size_t i = 0; i < n; i++) a[i] = std::complex<double>(iq[at + i]) * (0.5 - 0.5 * std::cos(2 * M_PI * i / n));
        fft(a);
        for (size_t i = 0; i < n; i++) p[(i + n / 2) % n] += std::norm(a[i]);
    }
    std::vector<double> s(p);
    std::sort(s.begin(), s.end());
    const double floor = s[n / 4], hz = rate / n;
    const int w = std::max(1, (int)(3000 / hz));
    printf("SCAN %zu blocks, %.0f Hz per bin, noise floor = lower quartile\n", blocks, hz);
    std::vector<bool> used(n, false);
    for (int k = 0; k < 5; k++) {
        double best = 0;
        int bi = -1;
        for (int i = 0; i + w <= (int)n; i++) {
            if (used[i]) continue;
            double v = 0;
            for (int j = 0; j < w; j++) v += p[i + j];
            if (v > best) { best = v; bi = i; }
        }
        if (bi < 0) break;
        // extent of the signal around the peak: bins more than 6 dB over the floor
        int lo = bi, hi = bi + w - 1;
        while (lo > 0 && p[lo - 1] > 4 * floor) lo--;
        while (hi < (int)n - 1 && p[hi + 1] > 4 * floor) hi++;
        double sum = 0, mom = 0;
        for (int i = lo; i <= hi; i++) { sum += p[i]; mom += p[i] * i; }
        printf("SCAN signal at %+8.0f Hz, about %.0f Hz wide, %.1f dB over the floor\n", (mom / sum - n / 2.0) * hz, (hi - lo + 1) * hz, 10 * std::log10(best / w / floor));
        for (int i = std::max(0, lo - w); i <= std::min((int)n - 1, hi + w); i++) used[i] = true;
    }
}

// The app's receive path with the four decoders, fed with the stick's bytes.
struct Chain {
    AudioOut ao;
    AnalogRx rx;
    int bw;
    bool afc, app, quiet;
    double rate;
    long frames[AnalogRx::kSondeTypes] = {0, 0, 0, 0}, withPos[AnalogRx::kSondeTypes] = {0, 0, 0, 0}, seen[AnalogRx::kSondeTypes] = {0, 0, 0, 0};
    double nextAsk = 0.5, firstStart = -1;

    Chain(double inRate, double channel, int width, bool fine, bool asApp, bool correct, bool q) : rx(ao), bw(width), afc(fine), app(asApp), quiet(q), rate(inRate) {
        rx.setInputRate((int)inRate);
        rx.setOffset(channel);
        rx.setDemod(Demod::NFM, bw);
        rx.setSquelch(-200);
        rx.setSondeDecoder(true);
        rx.setAfc(afc);
        rx.sonde.setCorrection(correct);
    }
    // at: time in the recording at the end of the block, in seconds
    void feed(const uint8_t* iq, size_t bytes, double at) {
        rx.onSamples(iq, bytes);
        if (firstStart < 0 && rx.sondeSyncs() > 0) firstStart = at;
        if (app && at >= nextAsk) {
            nextAsk += 0.5;
            long now[AnalogRx::kSondeTypes];
            rx.sondeSyncs(now);
            const long narrow = now[0] - seen[0] + now[1] - seen[1], wide = now[2] - seen[2] + now[3] - seen[3];
            memcpy(seen, now, sizeof seen);
            const int want = wide > narrow ? 20000 : narrow > wide ? 15000 : bw;
            if (want != bw) {
                bw = want;
                rx.setDemod(Demod::NFM, bw);
                if (!quiet) printf("FILTER %7.2f s  %d Hz\n", at, bw);
            }
        }
        for (auto& f : rx.sondePoll()) {
            const int which = f.type == "RS41" ? 0 : f.type == "M20" ? 3 : !f.type.compare(0, 3, "M10") ? 2 : 1;
            frames[which]++;
            withPos[which] += f.hasPos;
            if (!quiet) print(f, at);
        }
    }
    void summary() {
        long syncs[AnalogRx::kSondeTypes];
        rx.sondeSyncs(syncs);
        const char* names[] = {"RS41", "DFM", "M10", "M20"};
        for (int i = 0; i < AnalogRx::kSondeTypes; i++) printf("SUMMARY %-4s frame starts %4ld, frames %4ld, with position %4ld\n", names[i], syncs[i], frames[i], withPos[i]);
        if (syncs[1]) printf("SUMMARY DFM polarity: header matched %s\n", rx.dfm.inverted() ? "inverted (lower frequency = symbol 1)" : "as written (higher frequency = symbol 1)");
        if (firstStart >= 0) printf("SUMMARY first frame start after %.2f s\n", firstStart);
        if (afc) printf("SUMMARY fine tuning at the end %+.0f Hz, filter %d Hz\n", rx.afcHz(), bw);
        printf("SUMMARY RS41 Reed-Solomon: %ld frames corrected (%ld bytes), %ld not correctable\n", rx.sonde.framesCorrected(), rx.sonde.bytesCorrected(), rx.sonde.framesUncorrectable());
    }
};

// A .cu8 at one of the receiver's own rates goes in as it is, block by block as the engine
// delivers it: exactly what the app did with these samples.
static int native(const std::string& path, double rate, double offset, int bw, bool afc, bool app, bool correct, bool quiet, double skip, double seconds) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return 2;
    printf("FILE at %.0f S/s as recorded, channel %+.0f Hz, filter %d Hz\n", rate, offset, bw);
    if (skip > 0) fseek(f, (long)(skip * rate) * 2, SEEK_SET);
    Chain c(rate, offset, bw, afc, app, correct, quiet);
    std::vector<uint8_t> block(65536);
    size_t n, total = 0;
    while ((n = fread(block.data(), 1, block.size(), f)) > 1) {
        c.feed(block.data(), n & ~(size_t)1, (total += n / 2) / rate);
        if (seconds > 0 && total >= seconds * rate) break;
    }
    fclose(f);
    c.summary();
    return 0;
}

int main(int argc, char** argv) {
    std::string path;
    double rate = 0, offset = 0, noiseDb = 0, seconds = 0, skip = 0;
    int bw = 15000;
    bool correct = true, afc = false, app = false, swap = false, doScan = false, quiet = false, offsetGiven = false, noise = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--rate" && i + 1 < argc) rate = atof(argv[++i]);
        else if (a == "--offset" && i + 1 < argc) { offset = atof(argv[++i]); offsetGiven = true; }
        else if (a == "--bw" && i + 1 < argc) bw = atoi(argv[++i]);
        else if (a == "--noise" && i + 1 < argc) { noiseDb = atof(argv[++i]); noise = true; }
        else if (a == "--seconds" && i + 1 < argc) seconds = atof(argv[++i]);
        else if (a == "--no-rs") correct = false;
        else if (a == "--afc") afc = true;
        else if (a == "--app") afc = app = true;
        else if (a == "--skip" && i + 1 < argc) skip = atof(argv[++i]);
        else if (a == "--symbols" && i + 1 < argc) return symbols(argv[++i], swap, quiet);
        else if (a == "--frames" && i + 1 < argc) return frames(argv[++i], quiet);
        else if (a == "--swap") swap = true;
        else if (a == "--scan") doScan = true;
        else if (a == "--quiet") quiet = true;
        else path = a;
    }
    // a mono WAV is audio, not I/Q
    if (ends(path, ".wav")) {
        if (FILE* f = fopen(path.c_str(), "rb")) {
            uint8_t h[44] = {0};
            const size_t got = fread(h, 1, sizeof h, f);
            fclose(f);
            if (got == sizeof h && !memcmp(h + 12, "fmt ", 4) && h[22] == 1) return audio(path, swap, quiet, correct);
        }
    }
    if (ends(path, ".cu8") && !swap && !noise && !doScan) {
        // rate and channel from the app's file name
        double r = rate, off = offset;
        long long centre, tuned;
        int nameRate;
        const size_t slash = path.find_last_of('/');
        const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
        const size_t us = name.find('_', 3);
        if (!name.compare(0, 3, "PS_") && us != std::string::npos && sscanf(name.c_str() + us, "_%lld_%d_%lld_", &centre, &nameRate, &tuned) == 3) {
            if (r <= 0) r = nameRate;
            if (!offsetGiven) off = (double)(tuned - centre);
        }
        if (r == AnalogRx::kNarrowRate || r == 1920000) return native(path, r, off, bw, afc, app, correct, quiet, skip, seconds);
    }
    std::vector<cfl> iq;
    if (path.empty() || !load(path, iq, rate, offset, offsetGiven) || iq.empty() || rate <= 0) {
        fprintf(stderr, "usage: sonde_file [--rate S/s] [--offset Hz] [--bw Hz] [--swap] [--afc] [--app] [--skip s] [--no-rs] [--noise dB] [--seconds n] [--scan] [--quiet] file\n");
        return 2;
    }
    if (skip > 0) iq.erase(iq.begin(), iq.begin() + std::min(iq.size(), (size_t)(skip * rate)));
    if (seconds > 0 && iq.size() > (size_t)(seconds * rate)) iq.resize((size_t)(seconds * rate));
    if (swap) for (auto& v : iq) v = cfl(v.imag(), v.real());
    // remove the mean (8 bit recordings sit beside zero)
    std::complex<double> mean = 0;
    for (auto& v : iq) mean += std::complex<double>(v);
    mean /= (double)iq.size();
    for (auto& v : iq) v -= cfl(mean);
    printf("FILE %.1f s at %.0f S/s, channel %+.0f Hz%s, filter %d Hz\n", iq.size() / rate, rate, offset, swap ? ", I/Q swapped" : "", bw);
    if (doScan) { scan(iq, rate); return 0; }

    // channel to the centre
    double ph = 0, power = 0;
    for (auto& v : iq) {
        v *= cfl((float)std::cos(ph), (float)std::sin(ph));
        ph -= 2 * M_PI * offset / rate;
        if (ph < -M_PI) ph += 2 * M_PI;
        if (ph > M_PI) ph -= 2 * M_PI;
        power += std::norm(v);
    }
    power /= iq.size();
    // to 240 kS/s: windowed sinc, +-16 input samples
    const int half = 16;
    const double step = rate / kOut, cut = std::min(1.0, kOut / rate);
    const size_t nout = (size_t)((iq.size() - 1) / step);
    const float scale = (float)(0.25 / std::sqrt(power));
    std::mt19937 rng(1);
    std::normal_distribution<float> nd(0, noise ? (float)(0.25 * std::sqrt(std::pow(10.0, noiseDb / 10) / 2)) : 0.f);

    Chain c(kOut, kChannel, bw, afc, app, correct, quiet);
    std::vector<uint8_t> block;
    double mix = 0;
    for (size_t o = 0; o < nout; o++) {
        const double t = o * step;
        const long k0 = (long)t;
        cfl acc = 0;
        for (long k = k0 - half + 1; k <= k0 + half; k++) {
            if (k < 0 || k >= (long)iq.size()) continue;
            const double x = (t - k) * cut;
            const double sinc = std::fabs(x) < 1e-9 ? 1 : std::sin(M_PI * x) / (M_PI * x);
            acc += iq[k] * (float)(cut * sinc * (0.5 + 0.5 * std::cos(M_PI * (t - k) / half)));
        }
        acc = acc * scale * cfl((float)std::cos(mix), (float)std::sin(mix));
        mix += 2 * M_PI * kChannel / kOut;
        if (mix > M_PI) mix -= 2 * M_PI;
        if (noise) acc += cfl(nd(rng), nd(rng));
        block.push_back((uint8_t)std::clamp((int)lrintf(127.4f + 127 * acc.real()), 0, 255));
        block.push_back((uint8_t)std::clamp((int)lrintf(127.4f + 127 * acc.imag()), 0, 255));
        if (block.size() < 32768 && o + 1 < nout) continue;
        c.feed(block.data(), block.size(), o / kOut);
        block.clear();
    }
    c.summary();
    return 0;
}
