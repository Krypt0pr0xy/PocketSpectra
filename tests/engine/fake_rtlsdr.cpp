// Fake librtlsdr for the engine host test: delivers synthetic samples from its own thread and can
// simulate a stalled or lost stick, so the engine's watchdog and reconnect paths can be tested.
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>
#include "rtl-sdr.h"
#include <cmath>
#include <random>
struct rtlsdr_dev { std::atomic<bool> cancel{false}; bool lost = false; uint32_t rate = 2400000; uint8_t next = 0; std::atomic<int64_t> freq{100000000}; double ph = 0; };
namespace fake {
std::atomic<int> controlCalls{0};
std::atomic<bool> stall{false};
std::atomic<uint64_t> delivered{0};
std::atomic<bool> closedAsLost{false};
std::atomic<bool> slowControl{false};
std::atomic<int64_t> txFreq{0};
std::atomic<int64_t> lastFreq{-1};  // last frequency sent to the stick
std::atomic<bool> hang{false};
std::atomic<int64_t> lastBw{-1};
std::atomic<int> bwCalls{0};
}
using namespace std::chrono;
static int ctl() {
    fake::controlCalls++;
    if (fake::slowControl) { std::this_thread::sleep_for(milliseconds(900)); return -7; }
    return 0;
}
extern "C" {
int rtlsdr_open_fd(rtlsdr_dev_t** d, int) { *d = new rtlsdr_dev; return 0; }
int rtlsdr_close(rtlsdr_dev_t* d) {
    fake::closedAsLost = d->lost;
    if (!d->lost) std::this_thread::sleep_for(milliseconds(50));  // deinit register writes
    delete d; return 0;
}
int rtlsdr_mark_lost(rtlsdr_dev_t* d) { d->lost = true; return 0; }
int rtlsdr_get_tuner_type(rtlsdr_dev_t*) { return 5; }
int rtlsdr_get_usb_strings(rtlsdr_dev_t*, char* m, char* p, char*) { m[0] = 'F'; m[1] = 0; p[0] = 0; return ctl(); }
int rtlsdr_get_tuner_gains(rtlsdr_dev_t*, int* g) { if (g) g[0] = 0; return 1; }
int rtlsdr_set_tuner_gain_mode(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_set_tuner_gain(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_set_agc_mode(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_set_freq_correction(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_get_freq_correction(rtlsdr_dev_t*) { return 1; }
int rtlsdr_set_bias_tee(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_set_direct_sampling(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_set_center_freq(rtlsdr_dev_t* d, uint32_t f) { d->freq = f; fake::lastFreq = f; return ctl(); }
int rtlsdr_set_sample_rate(rtlsdr_dev_t* d, uint32_t r) { d->rate = r; return ctl(); }
int rtlsdr_set_tuner_bandwidth(rtlsdr_dev_t*, uint32_t bw) { fake::lastBw = bw; fake::bwCalls++; return ctl(); }
int rtlsdr_reset_buffer(rtlsdr_dev_t*) { return ctl(); }
int rtlsdr_cancel_async(rtlsdr_dev_t* d) { d->cancel = true; return 0; }
int rtlsdr_read_async(rtlsdr_dev_t* d, rtlsdr_read_async_cb_t cb, void* ctx, uint32_t, uint32_t len) {
    d->cancel = false;
    std::vector<uint8_t> buf(len);
    auto period = microseconds((int64_t)len * 1000000 / (2 * d->rate));
    auto t = steady_clock::now();
    while (!d->cancel || fake::hang) {
        if (fake::stall || fake::hang) {  // hung stick: no data, but cancel still works (≤1 s like libusb)
            std::this_thread::sleep_for(milliseconds(20));
            continue;
        }
        if (fake::txFreq > 0) {
            static std::mt19937 rng(1);
            std::normal_distribution<float> noise(0.f, 2.f);
            double w = 2 * M_PI * (double)(fake::txFreq - d->freq) / d->rate;
            for (size_t i = 0; i + 1 < buf.size(); i += 2) {
                d->ph += w;
                buf[i] = (uint8_t)std::lround(127.5 + 40 * std::cos(d->ph) + noise(rng));
                buf[i + 1] = (uint8_t)std::lround(127.5 + 40 * std::sin(d->ph) + noise(rng));
            }
        } else {
            for (auto& b : buf) b = d->next++;
        }
        cb(buf.data(), len, ctx);
        fake::delivered += len;
        t += period;
        std::this_thread::sleep_until(t);
    }
    return 0;
}
}
