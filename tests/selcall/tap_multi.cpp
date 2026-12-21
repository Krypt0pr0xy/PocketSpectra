// Feeds a cu8 file (240 kS/s, AnalogRx's narrow input) through AnalogRx NFM with the PCM tap into
// several FIFOs at once (setPcmTaps, as the tone signalling runs one multimon-ng per tone system),
// and through a second AnalogRx without taps: the audio of both must be the same sample for sample.
// With --closed the first one has the selcall/DTMF squelch closed (setCallSquelch): its speaker must
// stay silent while the taps still carry the signal (the decoders decide when it opens).
// Usage: tap_multi in.cu8 offset_hz [--closed] fifo...
#include "analog_rx.h"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <thread>
int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: tap_multi in.cu8 offset_hz [--closed] fifo...\n"); return 2; }
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    const bool closed = std::string(argv[3]) == "--closed";
    std::vector<std::string> fifos(argv + (closed ? 4 : 3), argv + argc);
    AudioOut ao, ref;
    AnalogRx rx(ao), plain(ref);
    for (AnalogRx* r : {&rx, &plain}) {
        r->setInputRate(AnalogRx::kNarrowRate);
        r->setOffset(atof(argv[2]));
        r->setDemod(Demod::NFM, 12500);
    }
    rx.setPcmTaps(fifos);
    rx.setCallSquelch(closed);
    for (size_t p = 0; p < d.size(); p += 16384) {
        size_t n = std::min<size_t>(16384, d.size() - p);
        rx.onSamples(d.data() + p, n);
        plain.onSamples(d.data() + p, n);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    rx.setPcmTaps({});  // EOF: every multimon-ng ends
    if (closed) {
        double loud = 0;
        for (float v : ref.L) loud = std::max(loud, (double)std::fabs(v));
        for (size_t i = 0; i < ao.L.size(); i++)
            if (ao.L[i] != 0.f || ao.R[i] != 0.f) { printf("speaker not silent with the call squelch closed (sample %zu)\n", i); return 1; }
        if (loud < 0.01) { printf("reference audio silent: nothing was tested\n"); return 1; }
        printf("%zu audio samples silent with the call squelch closed (open: peak %.2f), %zu taps\n", ao.L.size(), loud, fifos.size());
        return 0;
    }
    if (ao.L != ref.L || ao.R != ref.R) { printf("audio differs with the taps on\n"); return 1; }
    printf("%zu audio samples, the same with and without %zu taps\n", ao.L.size(), fifos.size());
    return 0;
}
