// Feeds a cu8 file through AnalogRx (NFM) with the PCM tap enabled -> FIFO -> multimon-ng.
#include "analog_rx.h"
#include <fstream>
#include <thread>
int main(int argc, char** argv) {
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    AudioOut ao; AnalogRx rx(ao);
    rx.setOffset(atof(argv[3])); rx.setDemod(Demod::NFM, 12500); rx.setPcmTap(argv[2]);
    for (size_t p = 0; p < d.size(); p += 65536) {
        rx.onSamples(d.data() + p, std::min<size_t>(65536, d.size() - p));
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    rx.setPcmTap("");
}
