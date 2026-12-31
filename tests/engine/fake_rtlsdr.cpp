// Fake librtlsdr for the engine host test: delivers synthetic samples from its own thread and can
// simulate a stalled or lost stick, so the engine's watchdog and reconnect paths can be tested.
#include <algorithm>
#include <cstring>
#include <atomic>
#include <mutex>
#include <chrono>
#include <thread>
#include <vector>
#include "rtl-sdr.h"
#include <cmath>
#include <random>
#include <sys/stat.h>
#include <unistd.h>
struct rtlsdr_dev { int fd = -1; dev_t fdDev = 0; ino_t fdIno = 0; std::atomic<bool> cancel{false}; bool lost = false; uint32_t rate = 2400000; uint8_t next = 0; std::atomic<int64_t> freq{100000000}; double ph = 0, ph2 = 0, ph3 = 0; uint32_t bw = 0; };
namespace fake {
std::atomic<int> controlCalls{0};
std::atomic<int> tuner{5}, usbStrings{0};  // tuner type (5 R820T, 6 R828D); calls of rtlsdr_get_usb_strings
std::atomic<bool> v4Name{false};  // the stick names itself «RTLSDRBlog Blog V4» (a V4 Lite reports an R820T)
std::atomic<bool> stall{false};
std::atomic<uint64_t> delivered{0};
std::atomic<bool> closedAsLost{false};
std::atomic<bool> slowControl{false};
std::atomic<int64_t> txFreq{0};
std::atomic<int64_t> tx2Freq{0};  // a second, weaker tone (a whistle beside the carrier)
std::atomic<int> tx2Amp{12};
// the tuner's gain acts on the tone signal (txFreq): amplitude and noise scale with the last
// rtlsdr_set_tuner_gain, 30 dB = as without it. A stick samples into a transfer and hands it on
// when it is full: a gain set between two transfers lands in the middle of the one being filled,
// whose first half was sampled before (the half the engine allows for, on average)
std::atomic<bool> gainActs{false};
std::atomic<int> gainTenth{300};
std::mutex genMtx;      // held while a transfer is made and handed on; a gain lands between two
int gainNext = 300;     // under genMtx: from the middle of the next transfer
bool gainSplit = false;
std::atomic<int64_t> relHz{0};  // a weak line made "inside the stick": this far from the tuned frequency, whatever it is
std::atomic<int64_t> lastFreq{-1};  // last frequency sent to the stick
std::atomic<bool> hang{false};
// tuner filter: the last request, the width in force as librtlsdr would apply it (request, or the
// rate when 0; the sample rate re-applies the stored request), requests so far, failing writes
std::atomic<int64_t> lastBw{-1};
std::atomic<int64_t> appliedBw{-1};
std::atomic<int> bwCalls{0};
std::atomic<bool> bwFails{false};
std::atomic<uint64_t> deliveredAtBw{0};  // bytes delivered when the width was last written
// samples tagged by the filter: before a width change fillBefore, then settleBytes of 0x77 (the tuner
// settling), then 0xAA; -1: the counting pattern
std::atomic<int> fillBefore{-1};
std::atomic<int> settleLeft{0};
std::atomic<bool> filterChanged{false};
// One stick that hangs while the others keep streaming; its reader ignores cancel until released.
std::atomic<rtlsdr_dev*> lastOpened{nullptr};
std::atomic<rtlsdr_dev*> hangDev{nullptr};
std::atomic<int> readersInside{0};
// When read_async returns, librtlsdr cancels and reaps its transfers on the descriptor it was given.
// The fake checks that this descriptor does not name the file of a stick opened after it.
std::atomic<int> foreignFdUse{0};
std::mutex filesMtx;
std::vector<std::pair<dev_t, ino_t>> files;  // every stick file opened so far
std::atomic<int> lastClosedFd{-1};
}
using namespace std::chrono;
static int ctl() {
    fake::controlCalls++;
    if (fake::slowControl) { std::this_thread::sleep_for(milliseconds(900)); return -7; }
    return 0;
}
extern "C" {
int rtlsdr_open_fd(rtlsdr_dev_t** d, int fd) {
    *d = new rtlsdr_dev;
    struct stat st{};
    if (fstat(fd, &st) == 0) {
        (*d)->fd = fd; (*d)->fdDev = st.st_dev; (*d)->fdIno = st.st_ino;
        std::lock_guard<std::mutex> l(fake::filesMtx);
        fake::files.push_back({st.st_dev, st.st_ino});
    }
    fake::lastOpened = *d;
    return 0;
}
int rtlsdr_close(rtlsdr_dev_t* d) {
    fake::closedAsLost = d->lost;
    fake::lastClosedFd = d->fd;
    if (!d->lost) std::this_thread::sleep_for(milliseconds(50));  // deinit register writes
    delete d; return 0;
}
int rtlsdr_mark_lost(rtlsdr_dev_t* d) { d->lost = true; return 0; }
int rtlsdr_get_tuner_type(rtlsdr_dev_t*) { return fake::tuner; }
int rtlsdr_get_usb_strings(rtlsdr_dev_t*, char* m, char* p, char*) {
    fake::usbStrings++;
    if (fake::v4Name) { std::strcpy(m, "RTLSDRBlog"); std::strcpy(p, "Blog V4"); } else { m[0] = 'F'; m[1] = 0; p[0] = 0; }
    return ctl();
}
int rtlsdr_get_tuner_gains(rtlsdr_dev_t*, int* g) { if (g) g[0] = 0; return 1; }
int rtlsdr_set_tuner_gain_mode(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_set_tuner_gain(rtlsdr_dev_t*, int g) {
    if (fake::gainActs) {
        std::lock_guard<std::mutex> l(fake::genMtx);
        fake::gainNext = g;
        fake::gainSplit = true;
    } else {
        fake::gainTenth = g;
    }
    return ctl();
}
int rtlsdr_set_agc_mode(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_set_freq_correction(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_get_freq_correction(rtlsdr_dev_t*) { return 1; }
int rtlsdr_set_bias_tee(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_set_direct_sampling(rtlsdr_dev_t*, int) { return ctl(); }
int rtlsdr_set_center_freq(rtlsdr_dev_t* d, uint32_t f) { d->freq = f; fake::lastFreq = f; return ctl(); }
int rtlsdr_set_sample_rate(rtlsdr_dev_t* d, uint32_t r) {
    d->rate = r;
    fake::appliedBw = d->bw > 0 ? d->bw : r;  // librtlsdr: set_bw(dev->bw > 0 ? dev->bw : rate)
    return ctl();
}
int rtlsdr_set_tuner_bandwidth(rtlsdr_dev_t* d, uint32_t bw) {
    fake::bwCalls++;
    if (fake::bwFails) { ctl(); return -1; }
    fake::lastBw = bw;
    fake::deliveredAtBw = fake::delivered.load();
    if (fake::fillBefore >= 0) { fake::settleLeft = 100000; fake::filterChanged = true; }
    d->bw = bw;
    fake::appliedBw = bw > 0 ? bw : d->rate;
    return ctl();
}
int rtlsdr_reset_buffer(rtlsdr_dev_t*) { return ctl(); }
int rtlsdr_cancel_async(rtlsdr_dev_t* d) { d->cancel = true; return 0; }
int rtlsdr_read_async(rtlsdr_dev_t* d, rtlsdr_read_async_cb_t cb, void* ctx, uint32_t, uint32_t len) {
    d->cancel = false;
    fake::readersInside++;
    std::vector<uint8_t> buf(len);
    auto period = microseconds((int64_t)len * 1000000 / (2 * d->rate));
    auto t = steady_clock::now();
    while (!d->cancel || fake::hang || fake::hangDev == d) {
        if (fake::stall || fake::hang || fake::hangDev == d) {  // hung stick: no data, but cancel still works (≤1 s like libusb)
            std::this_thread::sleep_for(milliseconds(20));
            continue;
        }
        std::unique_lock<std::mutex> gl(fake::genMtx, std::defer_lock);
        if (fake::gainActs) gl.lock();
        if (fake::txFreq > 0) {
            static std::mt19937 rng(1);
            std::normal_distribution<float> noise(0.f, 2.f);
            double w = 2 * M_PI * (double)(fake::txFreq - d->freq) / d->rate;
            const double gfFirst = fake::gainActs ? std::pow(10.0, (fake::gainTenth - 300) / 200.0) : 1.0;
            const double gfNext = fake::gainSplit ? std::pow(10.0, (fake::gainNext - 300) / 200.0) : gfFirst;
            // the stick's anti-alias filter: a tone outside the sampled band does not fold back in;
            // with the gain acting a weaker tone, so that 40 dB stays clear of the ADC's ends
            const double a1 = std::llabs(fake::txFreq - d->freq) < (int64_t)d->rate / 2 ? (fake::gainActs ? 10 : 40) : 0;
            double w2 = 2 * M_PI * (double)(fake::tx2Freq - d->freq) / d->rate, a2 = fake::tx2Freq ? fake::tx2Amp.load() : 0;
            double w3 = 2 * M_PI * (double)fake::relHz.load() / d->rate, a3 = fake::relHz ? 6 : 0;
            for (size_t i = 0; i + 1 < buf.size(); i += 2) {
                const double gf = i < buf.size() / 2 ? gfFirst : gfNext;
                d->ph += w;
                d->ph2 += w2;
                d->ph3 += w3;
                buf[i] = (uint8_t)std::clamp(std::lround(127.5 + gf * (a1 * std::cos(d->ph) + a2 * std::cos(d->ph2) + a3 * std::cos(d->ph3) + noise(rng))), 0L, 255L);
                buf[i + 1] = (uint8_t)std::clamp(std::lround(127.5 + gf * (a1 * std::sin(d->ph) + a2 * std::sin(d->ph2) + a3 * std::sin(d->ph3) + noise(rng))), 0L, 255L);
            }
            if (fake::gainSplit) { fake::gainTenth = fake::gainNext; fake::gainSplit = false; }
        } else {
            if (fake::fillBefore >= 0) {
                for (auto& b : buf) {
                    if (!fake::filterChanged) b = (uint8_t)fake::fillBefore.load();
                    else if (fake::settleLeft > 0) { b = 0x77; fake::settleLeft--; }
                    else b = 0xAA;
                }
            } else {
                for (auto& b : buf) b = d->next++;
            }
        }
        cb(buf.data(), len, ctx);
        fake::delivered += len;
        if (gl.owns_lock()) gl.unlock();
        t += period;
        std::this_thread::sleep_until(t);
    }
    struct stat st{};  // the transfers are reaped on d->fd: it must not name another stick's file
    if (d->fd >= 0 && fstat(d->fd, &st) == 0 && (st.st_dev != d->fdDev || st.st_ino != d->fdIno)) {
        std::lock_guard<std::mutex> l(fake::filesMtx);
        for (auto& f : fake::files)
            if (f.first == st.st_dev && f.second == st.st_ino) fake::foreignFdUse++;
    }
    fake::readersInside--;
    return 0;
}
}
