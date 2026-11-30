// sonde_file: replays an I/Q recording of a radiosonde through the app's receive path on the
// host (AnalogRx NFM with the RS41, DFM, M10 and M20 decoders, as the sonde function runs them)
// and prints what the decoders make of it.
//
// Input (by file name):
//   *.cu8   raw I/Q as the app records it (Extras > Aufnahmen > Rohsignal): unsigned 8 bit I/Q.
//           PS_<FUNCTION>_<centre Hz>_<sample rate>_<tuned Hz>_<date>.cu8 carries rate and channel
//           in its name; for other files give --rate and --offset
//   *.wav   I/Q as a stereo WAV (left I, right Q), 8 bit unsigned or 16 bit; rate from the header
//   other   I/Q as raw float32 pairs; needs --rate
// The receiver takes 240 kS/s (and 1.92 MS/s). Other rates are brought to 240 kS/s here: the
// channel is first moved to the centre, then each output sample is interpolated with a windowed
// sinc over +-16 input samples (cut-off at the lower of the two Nyquist frequencies). The
// result is scaled to a mean level of a quarter of full scale, put on a channel 40 kHz beside
// the centre and rounded to 8 bit, i.e. to what the stick delivers.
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
// Build and run (from the repository root; on Linux leave out the -D):
//   D=$(mktemp -d); A=app/src/main/cpp; mkdir $D/android; cp tests/android/log.h $D/android/
//   cp $A/{dsp,analog_rx,noise_reduction,rs41,sonde_fsk,dfm,m10,m20,vdl2,dmr,dpmr,rds,fifo_writer}.cpp $A/*.h tests/dsp/audio_out.h tests/sonde/sonde_file.cpp $D/
//   g++ -O2 -std=c++17 -DF_SETPIPE_SZ=1031 -I$D -o $D/sonde_file $D/sonde_file.cpp $D/{dsp,analog_rx,noise_reduction,rs41,sonde_fsk,dfm,m10,m20,vdl2,dmr,dpmr,rds,fifo_writer}.cpp -pthread
//   $D/sonde_file --rate 96000 recording.bin
#include "analog_rx.h"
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
        else if (a == "--swap") swap = true;
        else if (a == "--scan") doScan = true;
        else if (a == "--quiet") quiet = true;
        else path = a;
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

    AudioOut ao;
    AnalogRx rx(ao);
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(kChannel);
    rx.setDemod(Demod::NFM, bw);
    rx.setSquelch(-200);
    rx.setSondeDecoder(true);
    rx.setAfc(afc);
    rx.sonde.setCorrection(correct);
    long seen[AnalogRx::kSondeTypes] = {0, 0, 0, 0};
    size_t nextAsk = (size_t)(kOut / 2);
    double firstStart = -1;
    long frames[AnalogRx::kSondeTypes] = {0, 0, 0, 0}, withPos[AnalogRx::kSondeTypes] = {0, 0, 0, 0};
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
        rx.onSamples(block.data(), block.size());
        block.clear();
        if (firstStart < 0 && rx.sondeSyncs() > 0) firstStart = o / kOut;
        if (app && o >= nextAsk) {
            nextAsk += (size_t)(kOut / 2);
            long now[AnalogRx::kSondeTypes];
            rx.sondeSyncs(now);
            const long narrow = now[0] - seen[0] + now[1] - seen[1], wide = now[2] - seen[2] + now[3] - seen[3];
            memcpy(seen, now, sizeof seen);
            const int want = wide > narrow ? 20000 : narrow > wide ? 15000 : bw;
            if (want != bw) {
                bw = want;
                rx.setDemod(Demod::NFM, bw);
                if (!quiet) printf("FILTER %7.2f s  %d Hz\n", o / kOut, bw);
            }
        }
        for (auto& f : rx.sondePoll()) {
            const int which = f.type == "RS41" ? 0 : f.type == "M20" ? 3 : !f.type.compare(0, 3, "M10") ? 2 : 1;
            frames[which]++;
            withPos[which] += f.hasPos;
            if (quiet) continue;
            char sats[16] = "-", batt[16] = "-";
            if (f.sats >= 0) snprintf(sats, sizeof sats, "%d", f.sats);
            if (f.batteryV > 0) snprintf(batt, sizeof batt, "%.1f V", f.batteryV);
            printf("FRAME %7.2f s  %-6s serial=%-12s frame=%-6d", o / kOut, f.type.c_str(), f.serial.empty() ? "-" : f.serial.c_str(), f.frame);
            if (f.hasPos) printf(" lat=%.5f lon=%.5f alt=%.1f m  vE=%+.2f vN=%+.2f vU=%+.2f m/s", f.lat, f.lon, f.alt, f.vE, f.vN, f.vU);
            else printf(" no position");
            printf("  sats=%s battery=%s\n", sats, batt);
        }
    }
    long syncs[AnalogRx::kSondeTypes];
    rx.sondeSyncs(syncs);
    const char* names[] = {"RS41", "DFM", "M10", "M20"};
    for (int i = 0; i < AnalogRx::kSondeTypes; i++) printf("SUMMARY %-4s frame starts %4ld, frames %4ld, with position %4ld\n", names[i], syncs[i], frames[i], withPos[i]);
    if (firstStart >= 0) printf("SUMMARY first frame start after %.2f s\n", firstStart);
    if (afc) printf("SUMMARY fine tuning at the end %+.0f Hz, filter %d Hz\n", rx.afcHz(), bw);
    printf("SUMMARY RS41 Reed-Solomon: %ld frames corrected (%ld bytes), %ld not correctable\n", rx.sonde.framesCorrected(), rx.sonde.bytesCorrected(), rx.sonde.framesUncorrectable());
    return 0;
}
