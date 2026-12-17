// Host test of the tuner filter width (app/src/main/cpp/tuner_filter.h):
//  - r82xxWidth() against the bundled driver itself: r82xx_set_bandwidth() from
//    third_party/rtl-sdr/src/tuner_r82xx.c runs on a fake I2C bus, and the width is read back from
//    the filter registers it wrote (0x0a, 0x0b);
//    The IF it returns is checked too: by the driver's own model of the filter (upper edge fixed by
//    the high-pass corners in use) the passband is centred on the tuned frequency for every step;
//  - r82xxIf() against the IF it returns, and the lowest stick centre that follows from its PLL;
//  - request(): what each function asks for, and automatic where narrowing would not help;
//  - WfmMonitor (the SNR/CNR noise floor of the analog receiver) only inside the filter.
#include "tuner_filter.h"
#include "wfm_monitor.h"
#include <cstdio>
#include <cstring>
#include <random>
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

// Width the real driver sets for a request, decoded from its shadow registers; *ifOut: the IF it
// returns, *upperOut: the upper passband edge by its model (2.3 MHz plus the high-pass corners in use).
static int driverWidth(int req, int* ifOut = nullptr, int* upperOut = nullptr) {
    static const int lp[] = {1700000, 1600000, 1550000, 1450000, 1200000, 900000, 700000, 550000, 450000, 350000};
    r82xx_config cfg{};
    cfg.i2c_addr = 0x34;
    cfg.max_i2c_msg_len = 8;
    r82xx_priv p{};
    p.cfg = &cfg;
    const int iff = r82xx_set_bandwidth(&p, req, 2048000);
    if (ifOut) *ifOut = iff;
    uint8_t r0a = p.regs[0x0a - REG_SHADOW_START], r0b = p.regs[0x0b - REG_SHADOW_START];
    if (upperOut) *upperOut = 0;
    if (r0a & 0x10) return r0b == 0x0b ? 8000000 : r0b == 0x2a ? 7000000 : r0b == 0x6b ? 6000000 : -1;
    int w = lp[15 - (r0b & 0x0f)], upper = 2300000;
    if (!(r0b & 0x40)) { w += 350000; upper += 350000; }
    if (!(r0b & 0x20)) { w += 380000; upper += 380000; }
    if (upperOut) *upperOut = upper;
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
    // centring: for every low-IF step the IF the driver sets (and the RTL2832 is told) is the middle
    // of its passband model, so the passband lies symmetric around the tuned frequency, and the whole
    // passband stays above 0 Hz IF; the 6/7/8 MHz modes keep their IF at least half the width
    int offCentre = 0, below0 = 0, steps = 0;
    for (int req = 100000; req <= 9000000; req += 10000) {
        int iff = 0, upper = 0;
        const int w = driverWidth(req, &iff, &upper);
        if (upper) {
            steps++;
            if (iff != upper - w / 2) offCentre++;
            if (iff - w / 2 <= 0) below0++;
        } else if (iff < w / 2) below0++;
    }
    CHECK(steps > 0 && offCentre == 0 && below0 == 0, "IF in the middle of the passband for every step (%d requests off centre, %d reaching below 0 Hz IF)", offCentre, below0);

    // the IF mirror against the driver, and the lowest stick centre it gives (PLL limit, LO >= 27.656 MHz)
    int ifBad = 0, ifFirst = 0;
    for (int req = 100000; req <= 9000000; req += 10000) {
        int iff = 0;
        driverWidth(req, &iff);
        if (r82xxIf(req) != iff) { if (!ifBad++) ifFirst = req; }
    }
    CHECK(ifBad == 0, "r82xxIf() equals the IF of the bundled r82xx_set_bandwidth() for 891 requests (%d differ, first at %d Hz)", ifBad, ifFirst);
    // a CB survey on an R820T over rtl_tcp (the server's width follows the rate) found the edges:
    // 2.048 MS/s works at a centre of 26.04 MHz and is dead at 26.02; 256 kS/s works at 25.60 and is
    // dead at 25.50; the app's narrow input (240 kS/s) works at 25.95 and is dead at 25.454
    const int64_t l2048 = r82xxLowestCentre(2048000), l256 = r82xxLowestCentre(256000), l240 = r82xxLowestCentre(240000), l1920 = r82xxLowestCentre(1920000);
    CHECK(l2048 > 26020000 && l2048 <= 26040000 && l256 > 25500000 && l256 <= 25600000 && l240 > 25454000 && l240 <= 25950000,
          "lowest centre: %.4f MHz at 2.048 MS/s, %.4f at 256 kS/s, %.4f at 240 kS/s, %.4f at 1.92 MS/s: inside the measured edges",
          l2048 / 1e6, l256 / 1e6, l240 / 1e6, l1920 / 1e6);
    // with the app's own filter any narrower step may be set: the highest limit of them
    bool covers = true;
    for (int req = 350000; req < 1920000; req += 10000) covers &= r82xxLowestCentre(req) <= r82xxLowestCentreAnyWidth(1920000);
    CHECK(covers && r82xxLowestCentreAnyWidth(1920000) == kR82xxLowestLoHz - 1450000 && r82xxLowestCentreAnyWidth(240000) == l240,
          "with the tuner filter: lowest centre %.4f MHz at 1.92 MS/s (1.7 MHz step, IF 1.45 MHz), %.4f at 240 kS/s",
          r82xxLowestCentreAnyWidth(1920000) / 1e6, r82xxLowestCentreAnyWidth(240000) / 1e6);

    // what the functions ask for (half span around the stick centre -> request): the nominal edge
    // at least 50 kHz (or 10 %) beyond the outermost used frequency
    CHECK(guardHz(312500) == 50000 && guardHz(800000) == 80000, "margin 50 kHz, 10 %% beyond 500 kHz from the centre");
    CHECK(request(kR820T, 312500, 1920000) == 900000, "NFM 12.5 kHz with its AFC range, 300 kHz beside the centre: %u", request(kR820T, 312500, 1920000));
    CHECK(request(kR828D, 400000, 1920000) == 900000, "WFM 300 kHz beside the centre (+-100 kHz): %u", request(kR828D, 400000, 1920000));
    CHECK(request(kR820T, 172500, 1920000) == 450000, "NFM 12.5 kHz 160 kHz beside the centre: %u", request(kR820T, 172500, 1920000));
    CHECK(request(kR820T, 190000, 960000) == 550000, "ACARS Europe, 131.525-131.850 MHz around 131.675 MHz: %u (automatic would be 1.2 MHz)", request(kR820T, 190000, 960000));
    CHECK(request(kR820T, 74000, 240000) == 0, "narrow input 240 kS/s: automatic is already the narrowest step");
    CHECK(request(kR820T, 960000, 1920000) == 0 && request(kR820T, 1200000, 2400000) == 0, "whole band needed: automatic");
    CHECK(request(kR820T, 950000, 2048000) == 0, "a request no narrower than the automatic width (2.05 MHz at 2.048 MS/s): automatic");
    bool none = true;
    for (int t : {0, 1, 2, 3, 4}) none &= request(t, 50000, 1920000) == 0;
    CHECK(none, "E4000, FC0012, FC0013, FC2580, unknown tuner: never set");
    CHECK(halfSpan(-324000, -276000) == 324000 && halfSpan(-50000, 300000) == 300000, "half span seen from the centre");

    // WfmMonitor: a station 300 kHz beside the stick centre (at 0 Hz of its input), noise flat inside
    // a 900 kHz tuner filter and 40 dB lower outside it. Told the filter, the CNR is the true one
    // (station 20 dB over the noise); not told, the noise floor is taken from outside the filter.
    auto cnr = [](double passHalf) {
        WfmMonitor m;
        m.setPassband(passHalf);
        std::mt19937 rng(3);
        std::normal_distribution<float> ph(0.f, 1.f);
        const int n = WfmMonitor::kN;
        const double df = 1920000.0 / n;
        std::vector<cf> skip(1920000 / 20, cf{0, 0}), frame(n);
        for (int f = 0; f < 8; f++) {
            m.feed(skip.data(), skip.size(), 300000);
            for (int i = 0; i < n; i++) frame[i] = 0;
            for (int k = -n / 2; k < n / 2; k++) {
                const double hz = k * df, fromCentre = hz - 300000;
                double a = std::fabs(fromCentre) < 450000 ? 1.0 : 0.01;  // the filter: -40 dB outside
                if (std::fabs(hz) <= 50000) a *= 10;                       // the station: +20 dB
                const float p = 6.2831853f * ph(rng);
                for (int i = 0; i < n; i++) frame[i] += (float)a * cf(std::cos(p + 6.2831853 * k * i / n), std::sin(p + 6.2831853 * k * i / n));
            }
            m.feed(frame.data(), n, 300000);
        }
        return m.cnrDb();
    };
    const float told = cnr(450000), notTold = cnr(0);
    CHECK(std::fabs(told - 20.f) < 3.f && notTold > told + 20.f, "WfmMonitor noise floor inside the filter: CNR %.1f dB (true 20 dB); without the filter's width %.1f dB", told, notTold);
    printf(fails ? "FAILED: %d\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
