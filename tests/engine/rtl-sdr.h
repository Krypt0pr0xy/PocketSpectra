#pragma once
// Fake RTL-SDR driver for the engine host test (same API subset as librtlsdr)
#include <cstdint>
extern "C" {
typedef struct rtlsdr_dev rtlsdr_dev_t;
typedef void (*rtlsdr_read_async_cb_t)(unsigned char* buf, uint32_t len, void* ctx);
int rtlsdr_open_fd(rtlsdr_dev_t** dev, int fd);
int rtlsdr_close(rtlsdr_dev_t* dev);
int rtlsdr_mark_lost(rtlsdr_dev_t* dev);
int rtlsdr_get_tuner_type(rtlsdr_dev_t* dev);
int rtlsdr_get_usb_strings(rtlsdr_dev_t* dev, char* m, char* p, char* s);
int rtlsdr_get_tuner_gains(rtlsdr_dev_t* dev, int* gains);
int rtlsdr_set_tuner_gain_mode(rtlsdr_dev_t* dev, int manual);
int rtlsdr_set_tuner_gain(rtlsdr_dev_t* dev, int gain);
int rtlsdr_set_agc_mode(rtlsdr_dev_t* dev, int on);
int rtlsdr_set_freq_correction(rtlsdr_dev_t* dev, int ppm);
int rtlsdr_get_freq_correction(rtlsdr_dev_t* dev);
int rtlsdr_set_bias_tee(rtlsdr_dev_t* dev, int on);
int rtlsdr_set_direct_sampling(rtlsdr_dev_t* dev, int on);
int rtlsdr_set_center_freq(rtlsdr_dev_t* dev, uint32_t freq);
int rtlsdr_set_sample_rate(rtlsdr_dev_t* dev, uint32_t rate);
int rtlsdr_set_tuner_bandwidth(rtlsdr_dev_t* dev, uint32_t bw);
int rtlsdr_reset_buffer(rtlsdr_dev_t* dev);
int rtlsdr_read_async(rtlsdr_dev_t* dev, rtlsdr_read_async_cb_t cb, void* ctx, uint32_t buf_num, uint32_t buf_len);
int rtlsdr_cancel_async(rtlsdr_dev_t* dev);
}
// test controls
namespace fake {
extern std::atomic<int64_t> lastBw;     // last tuner bandwidth request (-1 = none)
extern std::atomic<int64_t> appliedBw;  // width in force as librtlsdr applies it (request or rate)
extern std::atomic<int> bwCalls;        // tuner bandwidth requests
extern std::atomic<bool> bwFails;       // tuner bandwidth writes fail
extern std::atomic<uint64_t> deliveredAtBw;  // bytes delivered when the width was last written
extern std::atomic<int> fillBefore;     // >= 0: samples of this value until the width changes, then 100 kB of 0x77, then 0xAA
extern std::atomic<int> settleLeft;
extern std::atomic<bool> filterChanged;
extern std::atomic<int> controlCalls;   // register writes (would block on a hung stick)
extern std::atomic<bool> stall;         // stop delivering samples, like a hung stick
extern std::atomic<uint64_t> delivered; // bytes handed to the callback
extern std::atomic<int64_t> lastFreq;   // last frequency set on the stick
extern std::atomic<int> tuner, usbStrings;  // tuner type the stick reports; calls of rtlsdr_get_usb_strings
extern std::atomic<bool> v4Name;  // the stick names itself «RTLSDRBlog Blog V4»
extern std::atomic<bool> hang;          // the reader ignores cancel and markLost (a stick that never lets go)
extern std::atomic<bool> closedAsLost;
extern std::atomic<bool> slowControl;
extern std::atomic<rtlsdr_dev*> lastOpened;  // device of the last open
extern std::atomic<rtlsdr_dev*> hangDev;     // this one stick hangs and its reader ignores cancel
extern std::atomic<int> readersInside;       // read_async calls not yet returned
extern std::atomic<int> foreignFdUse;        // a returning reader found its descriptor naming another file
extern std::atomic<int> lastClosedFd;        // descriptor of the device closed last
extern std::atomic<int64_t> tx2Freq;       // a second, weaker tone (0 = none)
extern std::atomic<int64_t> relHz;         // a weak line this far from the tuned frequency (0 = none)
extern std::atomic<bool> gainActs;   // the tuner gain scales the transmitter and the noise (30 dB = 1)
extern std::atomic<int> gainTenth;   // last tuner gain set
extern std::atomic<int64_t> txFreq;   // >0: simulate a transmitter on this frequency instead of the test pattern  // register accesses run into USB timeouts
}
