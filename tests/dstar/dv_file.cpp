// dv_file: replays a recording through the D-STAR and System Fusion signalling decoders on the
// host and prints what they make of it. No recordings are included.
//
// Input (by file name):
//   *.cu8   raw I/Q as the app records it (Extras > Aufnahmen > Rohsignal),
//           PS_<FUNCTION>_<centre Hz>_<sample rate>_<tuned Hz>_<date>.cu8, or with --rate and
//           --offset; goes through AnalogRx NFM (--bw, default 8000 for D-STAR and 12500 for
//           System Fusion, one pass each) with the decoder behind the signalling sink. The rate
//           must be 240000 (fixed channel) or 1920000 (channel scan), as in the app.
//   *.wav   discriminator audio, 16 bit PCM (first channel; other rates than 48 kHz are
//           resampled linearly), straight into the decoders
//   other   discriminator audio, 48 kHz mono, raw float32
// Options: --offset <Hz> (channel minus centre), --rate <S/s>, --bw <Hz>, --invert (audio with
// reversed polarity: System Fusion needs the right one, D-STAR reads both)
//
// Build (from the repository root; on Linux leave out the three -D):
//   D=$(mktemp -d); A=app/src/main/cpp; mkdir $D/android; cp tests/android/log.h $D/android/
//   cp $A/{dsp,analog_rx,noise_reduction,rs41,vdl2,dmr,dpmr,rds,fifo_writer,dstar,ysf}.cpp \
//      $A/{dsp,analog_rx,wfm_monitor,signal_detector,voice_out,tone_squelch,noise_reduction,rs41,vdl2,dmr,dpmr,rds,common,fifo_writer,dstar,ysf}.h \
//      tests/dsp/audio_out.h tests/dstar/dv_signal.h tests/dstar/dv_file.cpp $D/
//   g++ -O2 -std=c++17 -DF_SETPIPE_SZ=1031 -DSOCK_CLOEXEC=0 -DMSG_NOSIGNAL=0 -I$D -o $D/dv_file $D/*.cpp -pthread
#include "dv_signal.h"
#include "dstar.h"
#include "ysf.h"
#include <cstdlib>

static double now = 0;  // seconds into the file

static void show(const DstarDecoder::Event& e) {
    static const char* kind[] = {"Start", "Update", "End"};
    printf("%8.2f  D-STAR %-6s", now, kind[e.kind]);
    if (e.header) printf(" MY=\"%s/%s\" UR=\"%s\" RPT1=\"%s\" RPT2=\"%s\" flags=%02X %02X %02X", e.my.c_str(), e.suffix.c_str(), e.ur.c_str(), e.rpt1.c_str(), e.rpt2.c_str(), e.flag[0], e.flag[1], e.flag[2]);
    if (!e.text.empty()) printf(" text=\"%s\"", e.text.c_str());
    if (e.position) printf(" position=%.5f,%.5f", e.latitude, e.longitude);
    printf("\n");
}
static void show(const YsfDecoder::Event& e) {
    static const char* kind[] = {"Start", "Update", "End"};
    static const char* dt[] = {"V/D 1", "Data FR", "V/D 2", "Voice FR"};
    printf("%8.2f  YSF    %-6s %s cm=%d dgid=%d%s", now, kind[e.kind], e.dataType >= 0 ? dt[e.dataType] : "?", e.callMode, e.squelch, e.narrow ? " narrow" : "");
    if (!e.dst.empty()) printf(" dst=\"%s\"", e.dst.c_str());
    if (!e.src.empty()) printf(" src=\"%s\"", e.src.c_str());
    if (!e.down.empty()) printf(" down=\"%s\"", e.down.c_str());
    if (!e.up.empty()) printf(" up=\"%s\"", e.up.c_str());
    if (!e.rem12.empty()) printf(" rem12=\"%s\"", e.rem12.c_str());
    if (!e.rem34.empty()) printf(" rem34=\"%s\"", e.rem34.c_str());
    printf("\n");
}

int main(int argc, char** argv) {
    std::string path;
    double offset = 0, rate = 0;
    int bw = 0;
    bool invert = false, haveOffset = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--offset" && i + 1 < argc) { offset = atof(argv[++i]); haveOffset = true; }
        else if (a == "--rate" && i + 1 < argc) rate = atof(argv[++i]);
        else if (a == "--bw" && i + 1 < argc) bw = atoi(argv[++i]);
        else if (a == "--invert") invert = true;
        else path = a;
    }
    if (path.empty()) { fprintf(stderr, "usage: dv_file [--offset Hz] [--rate S/s] [--bw Hz] [--invert] recording\n"); return 2; }
    DstarDecoder dstar;
    YsfDecoder ysf;
    size_t events = 0;
    auto poll = [&] {
        for (auto& e : dstar.poll()) { show(e); events++; }
        for (auto& e : ysf.poll()) { show(e); events++; }
    };
    if (path.size() > 4 && path.compare(path.size() - 4, 4, ".cu8") == 0) {
        // PS_<FUNCTION>_<centre>_<rate>_<tuned>_<date>.cu8
        std::string name = path.substr(path.find_last_of('/') + 1);
        std::vector<std::string> f(1);
        for (char c : name) { if (c == '_') f.emplace_back(); else f.back() += c; }
        if (f.size() >= 5 && f[0] == "PS") {
            if (rate == 0) rate = atof(f[3].c_str());
            if (!haveOffset) offset = atof(f[4].c_str()) - atof(f[2].c_str());
        }
        if (rate != AnalogRx::kNarrowRate && rate != AnalogRx::kInputRate) { fprintf(stderr, "sample rate must be 240000 or 1920000 (--rate)\n"); return 2; }
        FILE* fp = fopen(path.c_str(), "rb");
        if (!fp) { perror(path.c_str()); return 2; }
        std::vector<uint8_t> cu8;
        uint8_t buf[65536];
        for (size_t n; (n = fread(buf, 1, sizeof buf, fp)) > 0;) cu8.insert(cu8.end(), buf, buf + n);
        fclose(fp);
        for (int pass = 0; pass < 2; pass++) {
            AudioOut ao;
            AnalogRx rx(ao);
            rx.setInputRate((int)rate);
            rx.setOffset(offset);
            rx.setDemod(Demod::NFM, bw ? bw : pass ? 12500 : 8000);
            rx.setSquelch(-200.f);
            rx.setSignallingSink([&](const float* x, size_t n) { if (pass) ysf.feed(x, n); else dstar.feed(x, n); });
            for (size_t i = 0; i < cu8.size(); i += 16384) {
                now = (double)i / 2 / rate;
                rx.onSamples(cu8.data() + i, std::min<size_t>(16384, cu8.size() - i));
                poll();
            }
        }
        printf("%.1f s of I/Q at %.0f S/s, channel %+.0f Hz\n", (double)cu8.size() / 2 / rate, rate, offset);
    } else {
        std::vector<float> x = readAudio(path);
        if (x.empty()) { fprintf(stderr, "%s: no samples\n", path.c_str()); return 2; }
        if (invert) for (auto& v : x) v = -v;
        for (size_t i = 0; i < x.size(); i += 480) {
            size_t n = std::min<size_t>(480, x.size() - i);
            now = (double)i / 48000;
            dstar.feed(&x[i], n);
            ysf.feed(&x[i], n);
            poll();
        }
        printf("%.1f s of discriminator audio\n", (double)x.size() / 48000);
    }
    printf("SUMMARY events %zu, D-STAR syncs %ld, System Fusion frames %ld\n", events, dstar.syncs(), ysf.syncs());
    return 0;
}
