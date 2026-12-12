// Host test of the tuner filter width (app/src/main/cpp/tuner_filter.h):
//  - r82xxWidth() against the bundled driver itself: r82xx_set_bandwidth() from
//    third_party/rtl-sdr/src/tuner_r82xx.c runs on a fake I2C bus, and the width is read back from
//    the filter registers it wrote (0x0a, 0x0b);
//  - request(): what each function asks for, and automatic where narrowing would not help.
#include "tuner_filter.h"
#include <cstdio>
#include <cstring>
extern "C" {
#include "tuner_r82xx.h"
// the driver's bus and board functions, as far as r82xx_set_bandwidth() needs them
int rtlsdr_i2c_write_fn(void*, uint8_t, uint8_t*, int len) { return len; }
int rtlsdr_i2c_read_fn(void*, uint8_t, uint8_t* buf, int len) { memset(buf, 0, len); return len; }
int rtlsdr_check_dongle_model(void*, char*, char*) { return 0; }
int rtlsdr_set_bias_tee_gpio(void*, int, int) { return 0; }
uint32_t rtlsdr_get_tuner_clock(void*) { return 28800000; }
}

static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

// Width the real driver sets for a request, decoded from its shadow registers.
static int driverWidth(int req) {
    static const int lp[] = {1700000, 1600000, 1550000, 1450000, 1200000, 900000, 700000, 550000, 450000, 350000};
    r82xx_config cfg{};
    cfg.i2c_addr = 0x34;
    cfg.max_i2c_msg_len = 8;
    r82xx_priv p{};
    p.cfg = &cfg;
    r82xx_set_bandwidth(&p, req, 2048000);
    uint8_t r0a = p.regs[0x0a - REG_SHADOW_START], r0b = p.regs[0x0b - REG_SHADOW_START];
    if (r0a & 0x10) return r0b == 0x0b ? 8000000 : r0b == 0x2a ? 7000000 : r0b == 0x6b ? 6000000 : -1;
    int w = lp[15 - (r0b & 0x0f)];
    if (!(r0b & 0x40)) w += 350000;
    if (!(r0b & 0x20)) w += 380000;
    return w;
}

int main() {
    using namespace tunerfilter;
    printf("tuner filter width\n");
    // the mirror against the driver, 10 kHz steps from 100 kHz to 9 MHz
    int bad = 0, first = 0, notCeil = 0, notStable = 0;
    for (int req = 100000; req <= 9000000; req += 10000) {
        int w = r82xxWidth(req);
        if (w != driverWidth(req)) { if (!bad++) first = req; }
        if (req <= 8000000 && w < req) notCeil++;
        if (r82xxWidth(w) != w) notStable++;
    }
    CHECK(bad == 0, "r82xxWidth() equals the bundled r82xx_set_bandwidth() for 891 requests (%d differ, first at %d Hz)", bad, first);
    CHECK(notCeil == 0 && notStable == 0, "the driver takes the narrowest step at least as wide as asked (%d not), a step asked again stays (%d not)", notCeil, notStable);
    struct W { int req, want; } ws[] = {{200000, 350000}, {350000, 350000}, {351000, 450000}, {698000, 700000}, {1000000, 1200000},
                                        {1920000, 1950000}, {2048000, 2050000}, {2400000, 2430000}, {2500000, 6000000}, {8000000, 8000000}};
    bool all = true;
    for (auto w : ws) all &= r82xxWidth(w.req) == w.want;
    CHECK(all, "steps: 350 kHz smallest, 1.95 MHz at 1.92 MS/s, 2.05 MHz at 2.048 MS/s, 2.43 MHz at 2.4 MS/s, then 6/7/8 MHz");

    // what the functions ask for (half span around the stick centre -> request)
    CHECK(request(kR820T, 324000, 1920000) == 700000, "NFM channel 300 kHz beside the centre (+-24 kHz used): %u", request(kR820T, 324000, 1920000));
    CHECK(request(kR828D, 400000, 1920000) == 900000, "WFM 300 kHz beside the centre (+-100 kHz): %u", request(kR828D, 400000, 1920000));
    CHECK(request(kR820T, 768000, 2048000) == 1700000, "DAB+ ensemble 1.536 MHz: %u", request(kR820T, 768000, 2048000));
    CHECK(request(kR820T, 190000, 960000) == 450000, "ACARS Europe, 131.525-131.850 MHz around 131.675 MHz: %u (automatic would be 1.2 MHz)", request(kR820T, 190000, 960000));
    CHECK(request(kR820T, 74000, 240000) == 0, "narrow input 240 kS/s: automatic is already the narrowest step");
    CHECK(request(kR820T, 960000, 1920000) == 0 && request(kR820T, 1200000, 2400000) == 0, "whole band needed: automatic");
    CHECK(request(kR820T, 950000, 2048000) == 0, "a request no narrower than the automatic width (2.05 MHz at 2.048 MS/s): automatic");
    bool none = true;
    for (int t : {0, 1, 2, 3, 4}) none &= request(t, 50000, 1920000) == 0;
    CHECK(none, "E4000, FC0012, FC0013, FC2580, unknown tuner: never set");
    CHECK(halfSpan(-324000, -276000) == 324000 && halfSpan(-50000, 300000) == 300000, "half span seen from the centre");
    printf(fails ? "FAILED: %d\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
