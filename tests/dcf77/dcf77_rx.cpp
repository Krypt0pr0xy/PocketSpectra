// SPDX-License-Identifier: GPL-2.0-or-later
// Own DCF77 transmitter received with the app's AnalogRx as the app runs it (CW, 240 kS/s input,
// raw audio tap): writes the tap (48 kHz float32) to stdout and the minutes sent to <expected>.
// The time code is built here from UTC with its own calendar code, independent of the decoder.
// Usage: dcf77_rx <expected.txt> [key=value ...]
//   start=2026-03-29T00:57:45   UTC of the first second sent      seconds=150  length
//   snr=30     carrier over noise in the 500 Hz CW channel (dB)   df=0  carrier offset (Hz)
//   leap=2016-12-31T23:59       UTC minute that gets a leap second at its end
//   call=1     call bit set     pm=0  no phase modulation        seed=1
//   fade=20:40 slow fading, depth dB : period s                  impulses=5  per second
//   gap=60:40  no signal from second 60 for 40 s                 carrier=plain|none  no keying / noise only
//   ppm=100    the transmitter's seconds run that much faster than the stick's sample clock
// Expected lines: "<tap sample where the minute begins> <minute as Dcf77Code.Minute.toString()>".
#include "analog_rx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

static long daysFromCivil(long y, int m, int d) {  // days since 1970-01-01 (proleptic Gregorian)
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil(long days, int& y, int& m, int& d) {
    days += 719468;
    long era = (days >= 0 ? days : days - 146096) / 146097;
    long doe = days - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    d = (int)(doy - (153 * mp + 2) / 5 + 1);
    m = (int)(mp < 10 ? mp + 3 : mp - 9);
    y = (int)(yoe + era * 400 + (m <= 2));
}

static long parseUtc(const std::string& s) {  // YYYY-MM-DDTHH:MM[:SS] -> seconds since 1970
    int y, mo, d, h, mi, se = 0;
    if (sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) < 5) { fprintf(stderr, "bad time %s\n", s.c_str()); exit(2); }
    return daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
}

// EU summer time: from the last Sunday of March 01:00 UTC to the last Sunday of October 01:00 UTC
static long lastSunday(int y, int m) {
    long d = daysFromCivil(y, m, 31);
    long wd = (d + 3) % 7;  // 0 = Monday (1970-01-01 was a Thursday)
    return (d - (wd + 1) % 7) * 86400 + 3600;
}
static bool cestAt(long utc) {
    int y, m, d;
    civil(utc / 86400, y, m, d);
    return utc >= lastSunday(y, 3) && utc < lastSunday(y, 10);
}

// Second marks 0..58 for the minute that starts at UTC [u] (it describes minute u + 60).
static std::vector<int> minuteBits(long u, long leapEnd, bool call, std::mt19937& rng) {
    std::vector<int> b(59, 0);
    long t = u + 60;
    bool cest = cestAt(t);
    long lt = t + (cest ? 7200 : 3600);
    int y, mo, d;
    civil(lt / 86400, y, mo, d);
    int hh = (int)(lt % 86400 / 3600), mm = (int)(lt % 3600 / 60);
    int wd = (int)((lt / 86400 + 3) % 7) + 1;
    for (int i = 1; i <= 14; i++) b[i] = rng() & 1;  // third-party data
    b[15] = call;
    bool change = cestAt(u + 3600) != cestAt(u);     // a change within the next hour
    b[16] = change;
    b[17] = cest;
    b[18] = !cest;
    b[19] = leapEnd > 0 && u >= leapEnd - 3600 && u < leapEnd;
    b[20] = 1;
    auto put = [&](int from, int digit, int n) {  // one BCD digit, least significant bit first
        for (int i = 0; i < n; i++) b[from + i] = (digit >> i) & 1;
    };
    put(21, mm % 10, 4); put(25, mm / 10, 3);
    put(29, hh % 10, 4); put(33, hh / 10, 2);
    put(36, d % 10, 4); put(40, d / 10, 2);
    put(42, wd, 3);
    put(45, mo % 10, 4); put(49, mo / 10, 1);
    put(50, y % 10, 4); put(54, y / 10 % 10, 4);
    auto par = [&](int from, int to) { int s = 0; for (int i = from; i < to; i++) s += b[i]; b[to] = s & 1; };
    par(21, 28); par(29, 35); par(36, 58);
    return b;
}

static std::string label(long u, long leapEnd, bool call) {
    long t = u + 60;
    bool cest = cestAt(t);
    long lt = t + (cest ? 7200 : 3600);
    int y, mo, d;
    civil(lt / 86400, y, mo, d);
    char s[96];
    snprintf(s, sizeof s, "%04d-%02d-%02d %02d:%02d %s wd%d%s%s%s%s", y, mo, d, (int)(lt % 86400 / 3600), (int)(lt % 3600 / 60),
             cest ? "CEST" : "CET", (int)((lt / 86400 + 3) % 7) + 1, cestAt(u + 3600) != cestAt(u) ? " A1" : "",
             leapEnd > 0 && u >= leapEnd - 3600 && u < leapEnd ? " A2" : "", call ? " R" : "", leapEnd > 0 && u + 60 == leapEnd ? " leap" : "");
    return s;
}

int main(int argc, char** argv) {
    std::map<std::string, std::string> o;
    for (int i = 2; i < argc; i++) {
        const char* eq = strchr(argv[i], '=');
        if (eq) o[std::string(argv[i], (size_t)(eq - argv[i]))] = eq + 1;
    }
    auto num = [&](const char* k, double def) { return o.count(k) ? atof(o[k].c_str()) : def; };
    const long start = parseUtc(o.count("start") ? o["start"] : "2026-01-15T11:58:45");
    const double seconds = num("seconds", 150), snr = num("snr", 30), df = num("df", 0);
    const long leapEnd = o.count("leap") ? parseUtc(o["leap"]) + 60 : 0;
    const bool call = num("call", 0) != 0, pm = num("pm", 1) != 0;
    const std::string mode = o.count("carrier") ? o["carrier"] : "keyed";
    double fadeDb = 0, fadeT = 1, gapFrom = -1, gapLen = 0;
    if (o.count("fade")) sscanf(o["fade"].c_str(), "%lf:%lf", &fadeDb, &fadeT);
    if (o.count("gap")) sscanf(o["gap"].c_str(), "%lf:%lf", &gapFrom, &gapLen);
    const double impulses = num("impulses", 0);
    const double clk = 1 + num("ppm", 0) * 1e-6;  // transmitter seconds per stick second
    std::mt19937 rng((unsigned)num("seed", 1));

    // The seconds to send: (minute start UTC, second index); a leap minute has 61 seconds.
    struct Sec { long minute; int idx; };
    std::vector<Sec> secs;
    long u = start - start % 60;
    int idx = (int)(start % 60);
    while (secs.size() < (size_t)seconds) {
        int len = leapEnd > 0 && u + 60 == leapEnd ? 61 : 60;
        for (; idx < len && secs.size() < (size_t)seconds; idx++) secs.push_back({u, idx});
        u += 60;
        idx = 0;
    }
    // Pulse per second: 0 none, 1 = 100 ms, 2 = 200 ms; minutes the receiver can decode
    std::vector<int> pulse;
    FILE* ex = fopen(argv[1], "w");
    std::map<long, std::vector<int>> bits;
    for (size_t i = 0; i < secs.size(); i++) {
        long mu = secs[i].minute;
        if (!bits.count(mu)) bits[mu] = minuteBits(mu, leapEnd, call, rng);
        int k = secs[i].idx;
        bool leapMin = leapEnd > 0 && mu + 60 == leapEnd;
        int p;
        if (k == 59 && !leapMin) p = 0;          // minute marker
        else if (k == 60) p = 0;                 // inserted leap second: no reduction
        else if (k == 59) p = 1;                 // leap minute: mark 59 sent as 0
        else p = bits[mu][k] ? 2 : 1;
        pulse.push_back(p);
        bool last = (k == 59 && !leapMin) || k == 60;
        if (last && i + 1 < secs.size() && mode == "keyed")
            fprintf(ex, "%ld %s\n", std::lround((i + 1) * 48000 / clk), label(mu, leapEnd, call).c_str());
    }
    fclose(ex);

    const double fs = AnalogRx::kNarrowRate, off = -50000;  // as Engine::analogTune with the narrow input
    double sigma = 0.15, amp = std::sqrt(std::pow(10, snr / 10) * 2 * sigma * sigma * 500 / fs);
    if (amp > 0.4) { sigma *= 0.4 / amp; amp = 0.4; }
    std::normal_distribution<double> nd(0, sigma);
    std::uniform_real_distribution<double> ud(0, 1);
    AudioOut ao;
    AnalogRx rx(ao);
    rx.setInputRate(AnalogRx::kNarrowRate);
    rx.setOffset(off);
    rx.setDemod(Demod::CW, 500);
    rx.setAudioTap(true);
    rx.setAudioTapRaw(true);
    std::vector<uint8_t> buf;
    std::vector<float> tap(48000);
    rx.readAudioTap(tap.data(), tap.size());  // the first read empties the ring: do it before any audio
    std::complex<double> ph(1, 0), step = std::polar(1.0, 2 * M_PI * (off + df) / fs);
    double level = 1, chipPhase = 0;  // level: first-order transmitter response, 3 ms
    const double kLevel = 1 - std::exp(-1 / (0.003 * fs));
    const size_t chip = (size_t)std::lround(120 / 77500.0 * fs);
    double impulseLeft = 0;
    const size_t total = (size_t)(secs.size() * fs / clk);
    for (size_t s = 0; s < total; s++) {
        double tt = s * clk / fs;  // transmitter time
        size_t si = std::min((size_t)tt, pulse.size() - 1);
        double t = tt - (double)si;  // within the second
        double target = 1;
        if (mode == "keyed" && ((pulse[si] == 1 && t < 0.1) || (pulse[si] == 2 && t < 0.2))) target = 0.15;
        level += kLevel * (target - level);
        if (pm && t >= 0.2 && t < 0.993 && (s % chip) == 0) chipPhase = (rng() & 1) ? 15.6 : -15.6;
        if (t < 0.2) chipPhase = 0;
        double a = mode == "none" ? 0 : amp * level;
        double ts = (double)s / fs;
        if (fadeDb > 0) a *= std::pow(10, -fadeDb / 20 * (0.5 - 0.5 * std::cos(2 * M_PI * ts / fadeT)));
        if (ts >= gapFrom && ts < gapFrom + gapLen) a = 0;
        if ((s & 4095) == 0) ph /= std::abs(ph);
        ph *= step;
        std::complex<double> iq = a * ph * std::polar(1.0, chipPhase * M_PI / 180) + std::complex<double>(nd(rng), nd(rng));
        if (impulses > 0) {
            if (impulseLeft <= 0 && ud(rng) < impulses / fs) impulseLeft = 0.0005 * fs;  // 0.5 ms bursts
            if (impulseLeft > 0) { iq += std::complex<double>(nd(rng), nd(rng)) * 4.0; impulseLeft--; }
        }
        buf.push_back((uint8_t)std::clamp(std::lround(127.5 + 127 * iq.real()), 0L, 255L));
        buf.push_back((uint8_t)std::clamp(std::lround(127.5 + 127 * iq.imag()), 0L, 255L));
        if (buf.size() == 16384 || s + 1 == total) {
            rx.onSamples(buf.data(), buf.size());
            buf.clear();
            size_t n;
            while ((n = rx.readAudioTap(tap.data(), tap.size())) > 0) fwrite(tap.data(), 4, n, stdout);
        }
    }
}
