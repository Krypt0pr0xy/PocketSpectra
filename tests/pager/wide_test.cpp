// Pager wideband: two POCSAG channels in one stick window through MultiNfm, each into its own
// FIFO -> multimon-ng. The second pass moves the stick's centre while the decoders keep running
// (the app retunes without restarting them): the channels are found by their absolute frequency.
// Usage: wide a.cu8 offA b.cu8 offB fifoA fifoB fifoEmpty
#include "pager_multi.h"
#include <chrono>
#include <fstream>
#include <iterator>
#include <thread>

static std::vector<cf> load(const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    std::vector<cf> x(d.size() / 2);
    for (size_t i = 0; i < x.size(); i++) x[i] = cf((d[2 * i] - 127.4f) / 128.f, (d[2 * i + 1] - 127.4f) / 128.f);
    return x;
}

int main(int argc, char** argv) {
    if (argc < 8) return 2;
    const int rate = 1920000;
    const int64_t center = 147350000;
    std::vector<cf> a = load(argv[1]), b = load(argv[3]);
    const double offA = atof(argv[2]), offB = atof(argv[4]);
    std::vector<cf> x(std::max(a.size(), b.size()));
    for (size_t i = 0; i < x.size(); i++) x[i] = 0.5f * ((i < a.size() ? a[i] : cf()) + (i < b.size() ? b[i] : cf()));
    MultiNfm m;
    // the third channel is in the window and carries nothing: its decoder must stay silent
    m.set({center + (int64_t)offA, center + (int64_t)offB, center + 400000}, {argv[5], argv[6], argv[7]});
    const size_t block = 32768;
    auto feed = [&](const std::vector<cf>& s, int64_t c) {
        for (size_t p = 0; p < s.size(); p += block) {
            m.process(s.data() + p, std::min(block, s.size() - p), c, rate);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    // the level of each channel while both carriers are on (the first quarter second of the files)
    feed(std::vector<cf>(x.begin(), x.begin() + std::min(x.size(), (size_t)rate / 2)), center);
    int rc = 0;
    const std::vector<float> lv = m.levels();
    if (lv.size() != 3 || lv[0] < lv[2] + 10 || lv[1] < lv[2] + 10) { fprintf(stderr, "levels %g %g %g\n", lv.size() > 0 ? lv[0] : 0, lv.size() > 1 ? lv[1] : 0, lv.size() > 2 ? lv[2] : 0); rc = 1; }
    feed(std::vector<cf>(x.begin() + std::min(x.size(), (size_t)rate / 2), x.end()), center);
    // the stick moves 37.5 kHz up: the same signals now sit 37.5 kHz lower in its window
    const double shift = 37500;
    std::vector<cf> y(x.size());
    for (size_t i = 0; i < y.size(); i++) {
        const double ph = -2 * dsp::kPi * shift * (double)i / rate;
        y[i] = x[i] * cf((float)std::cos(ph), (float)std::sin(ph));
    }
    feed(y, center + (int64_t)shift);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    for (uint64_t d : m.dropped()) if (d) { fprintf(stderr, "dropped %llu\n", (unsigned long long)d); rc = 1; }
    m.set({}, {});
    return rc;
}
