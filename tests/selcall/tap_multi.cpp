// Feeds a cu8 file (240 kS/s, AnalogRx's narrow input) through AnalogRx NFM with the PCM tap into
// several FIFOs at once (setPcmTaps, as the tone signalling runs one multimon-ng per tone system),
// and through a second AnalogRx without taps: the audio of both must be the same sample for sample.
// Usage: tap_multi in.cu8 offset_hz fifo...
#include "analog_rx.h"
#include <cstdio>
#include <fstream>
#include <thread>
int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: tap_multi in.cu8 offset_hz fifo...\n"); return 2; }
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    std::vector<std::string> fifos(argv + 3, argv + argc);
    AudioOut ao, ref;
    AnalogRx rx(ao), plain(ref);
    for (AnalogRx* r : {&rx, &plain}) {
        r->setInputRate(AnalogRx::kNarrowRate);
        r->setOffset(atof(argv[2]));
        r->setDemod(Demod::NFM, 12500);
    }
    rx.setPcmTaps(fifos);
    for (size_t p = 0; p < d.size(); p += 16384) {
        size_t n = std::min<size_t>(16384, d.size() - p);
        rx.onSamples(d.data() + p, n);
        plain.onSamples(d.data() + p, n);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    rx.setPcmTaps({});  // EOF: every multimon-ng ends
    if (ao.L != ref.L || ao.R != ref.R) { printf("audio differs with the taps on\n"); return 1; }
    printf("%zu audio samples, the same with and without %zu taps\n", ao.L.size(), fifos.size());
    return 0;
}
