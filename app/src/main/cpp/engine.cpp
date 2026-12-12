// SPDX-License-Identifier: GPL-2.0-or-later
// Stick handling and sample routing, see engine.h for the overview.
#include "engine.h"
#include "rtl-sdr.h"
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>
#include <cmath>

static int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Runs a register access; if the stick needs far longer than normal (timeouts) or is gone,
// it is marked lost so no further call blocks the UI thread.
template <typename F>
static int timed(std::atomic<bool>& lost, const char* what, F f) {
    int64_t t0 = nowMs();
    int r = f();
    int64_t dt = nowMs() - t0;
    if (r == -4 /* LIBUSB_ERROR_NO_DEVICE */ || dt > 700) {
        if (!lost.exchange(true)) LOGE("%s: stick does not respond (r=%d, %lld ms)", what, r, (long long)dt);
    } else if (r < 0) {
        LOGW("%s failed: %d", what, r);
    }
    return r;
}

Engine& Engine::get() {
    static Engine e;
    return e;
}

// Opens the stick from the USB file descriptor Android granted (no root needed: librtlsdr is
// patched with rtlsdr_open_fd). Starts with automatic gain off in the tuner and the RTL AGC off.
// librtlsdr gets the engine's own duplicate of the descriptor, closed only together with the device:
// Kotlin closes its connection before it opens the stick again, and the new connection usually gets
// the same descriptor number. A reader abandoned on a hung stick keeps its duplicate number, so when
// its blocked call returns it can never reach the new stick's transfers; the file behind the number
// is swapped for an idle pipe so the old stick is released when Kotlin closes its connection.
int Engine::open(int fd) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    close();
    int own = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (own < 0) {
        LOGE("open: cannot duplicate the USB descriptor: %d", errno);
        return -1;
    }
    rtlsdr_dev_t* d = nullptr;
    int r = rtlsdr_open_fd(&d, own);
    if (r < 0 || !d) {
        LOGE("rtlsdr_open_fd failed: %d", r);
        ::close(own);
        return r < 0 ? r : -1;
    }
    return attach(std::make_unique<UsbSdr>(d, own));
}

// Connects without holding mtx_ (takes up to timeoutMs), then installs the device like open().
int Engine::openTcp(const std::string& host, int port, int timeoutMs) {
    {
        std::lock_guard<std::recursive_mutex> l(mtx_);
        close();
    }
    int err = 0;
    TcpSdr* t = TcpSdr::connect(host, port, timeoutMs, &err);
    if (!t) return err;
    std::lock_guard<std::recursive_mutex> l(mtx_);
    close();  // in case another open ran meanwhile
    return attach(std::unique_ptr<SdrDevice>(t));
}

int Engine::openFile(const std::string& path, uint32_t rate, int64_t centerHz) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    close();
    int err = 0;
    FileSdr* f = FileSdr::open(path, rate, centerHz, &err);
    if (!f) return err;
    attach(std::unique_ptr<SdrDevice>(f));
    center_ = centerHz;
    return 0;
}

float Engine::playbackProgress() {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    auto* f = dynamic_cast<FileSdr*>(dev_.get());
    return f ? f->progress() : -1.f;
}

bool Engine::recordAudio(const std::string& path) {
    if (path.empty()) {
        audio.setRecorder(nullptr);
        audioRec.stop();
        return true;
    }
    if (!audioRec.start(path)) return false;
    audio.setRecorder(&audioRec);
    return true;
}

bool Engine::recordIq(const std::string& path) {
    if (path.empty()) {
        iqRec.stop();
        return true;
    }
    return iqRec.start(path, 32u << 20);  // ~7 s at the highest rate
}

int Engine::attach(std::unique_ptr<SdrDevice> d) {
    dev_ = std::move(d);
    lost_.store(false);
    overrun_.store(0);
    int tuner = dev_->tunerType();
    dev_->setGainMode(false);
    dev_->setAgc(false);
    dsActive_ = -1;
    retune_ = true;  // a new stick has not been tuned yet
    audio.setBufferMs(dev_->isNetwork() ? 500 : 150);
    LOGI("RTL-SDR opened (%s), tuner %d", dev_->isNetwork() ? "rtl_tcp" : "USB", tuner);
    return tuner > 0 ? tuner : 0;
}

// Stops everything and releases the stick; safe to call repeatedly.
void Engine::close() {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    stopStream();
    iqRec.stop();  // a raw recording belongs to one stick and one sample rate
    dab.shutdown();
    raw.fifo.close();
    analog.setPcmTap("");
    audio.stop();
    if (dev_) {
        // skip the register writes of a clean shutdown on a dead stick, they would only time out
        if (lost_.load() || streamError.load()) dev_->markLost();
        if (reader_ && reader_->abandoned.load()) abandonedDevs_.push_back(std::move(dev_));  // its reader may still use it
        dev_.reset();
    }
    reader_.reset();
    mode_ = Mode::Idle;
}

SpurMark Engine::markSpur(double hz, double searchHz) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    if (mode_.load() != Mode::Analog || analogTuned_ <= 0) return spurs.mark(hz, searchHz);
    const float res = (float)rate_.load() / Spectrum::N;
    const ChannelBand b = analog.channelBand(res);
    // the receive channel, half a bin wider on each side; the tuned frequency is the engine's own,
    // the AFC may have moved the carrier a little beside it: both are guarded
    const double t = (double)analogTuned_;
    std::vector<std::pair<double, double>> guards;
    if (b.guard > 0) {
        guards.push_back({t, b.guard});
        guards.push_back({t + analog.afcHz(), b.guard});
    }
    if (std::fabs(hz - t) > 1000) LOGW("markSpur: %.0f Hz asked, receiver tuned to %.0f Hz: its channel is searched", hz, t);
    return spurs.mark(t + b.lo - 0.5 * res, t + b.hi + 0.5 * res, guards);
}

// Readable stick description for the UI, e.g. "RTLSDRBlog Blog V4, Tuner R828D" or
// "rtl_tcp 192.168.1.20:1234, Tuner R828D" (non-ASCII is replaced: JNI wants modified UTF-8).
std::string Engine::info() {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    if (!usable()) return "";
    static const char* names[] = {"Unbekannt", "E4000", "FC0012", "FC0013", "FC2580", "R820T", "R828D"};
    int t = dev_->tunerType();
    std::string s = dev_->describe();
    if (!dev_->fixedCenter()) {  // playback: no tuner
        s += ", Tuner ";
        s += (t >= 0 && t <= 6) ? names[t] : "?";
    }
    for (auto& c : s)
        if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) c = ' ';  // ASCII only for JNI
    return s;
}

// Gain steps supported by the tuner, in tenths of a dB.
std::vector<int> Engine::gains() {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    if (!usable()) return {};
    return dev_->gains();
}

void Engine::setGain(int tenthDb) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    spurs.relevel();  // the spur lines change their level with the gain
    if (!usable()) return;
    // only -1 means the tuner's AGC: E4000, FC0012 and FC0013 have real gain steps below 0 dB
    if (tenthDb == kGainAuto) {
        timed(lost_, "gain auto", [&] { return dev_->setGainMode(false); });
    } else {
        timed(lost_, "gain mode", [&] { return dev_->setGainMode(true); });
        if (usable()) timed(lost_, "gain", [&] { return dev_->setGain(tenthDb); });
    }
    if (usable()) restartLevel(bytesBeforeChange());  // the gain control measures the new gain only
}

size_t Engine::bytesBeforeChange() {
    size_t queued = (rHead_.load() - rTail_.load()) + dev_->inFlightBytes();
    size_t b = queued + 2 * (size_t)(dev_->isNetwork() ? rate_ / 10 : rate_ / 25);
    return std::min(b, (size_t)rate_ * 4);  // at most 2 s of samples
}

void Engine::restartLevel(size_t skipBytes) {
    lvlSkip_.store((int64_t)skipBytes);
    // rtl_tcp: the server's send buffer and its own queue can hold more than the 100 ms counted
    // above (several 100 ms on a busy WLAN), and nothing here can see them: wait as well
    lvlSkipUntil_.store(dev_ && dev_->isNetwork() ? nowMs() + kNetLevelSkipMs : 0);
    lvlClip_.store(0);
    lvlN_.store(0);
    lvlSq_.store(0);
}

void Engine::takeLevel(double out[3]) {
    uint64_t n = lvlN_.exchange(0);
    uint64_t clip = lvlClip_.exchange(0);
    double sq = lvlSq_.exchange(0);
    // n counts bytes (I and Q): one complex sample = two bytes, its power = I^2 + Q^2
    uint64_t samples = n / 2;
    out[0] = n ? (double)clip / (double)n : 0.0;
    out[1] = samples ? 10.0 * std::log10(sq / (double)samples + 1e-12) : -100.0;
    out[2] = (double)samples;
}

void Engine::setPpm(int ppm) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    spurs.setPpm(ppm);  // the clock-harmonic rule compares in the stick's own frequency frame
    if (usable()) timed(lost_, "ppm", [&] { return dev_->setPpm(ppm); });
}

void Engine::setBiasTee(bool on) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    if (usable()) timed(lost_, "bias tee", [&] { return dev_->setBiasTee(on); });
}

void Engine::setDirectSampling(bool on) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    directSampling_ = on;
    if (usable()) applyFrequency(center_);
}

// Sets the stick centre frequency (switching direct sampling on/off as needed). Caller holds mtx_.
void Engine::applyFrequency(int64_t hz) {
    if (dev_ && dev_->fixedCenter()) hz = dev_->fixedCenterHz();
    center_ = hz;
    if (!usable()) return;
    // RTL-SDR Blog V3 style direct sampling (Q branch) for HF below 24 MHz
    int ds = (directSampling_ && hz < 24000000) ? 2 : 0;
    if (ds != dsActive_) {
        timed(lost_, "direct sampling", [&] { return dev_->setDirectSampling(ds); });
        dsActive_ = ds;
    }
    if (usable()) timed(lost_, "set frequency", [&] { return dev_->setFrequency((uint32_t)hz); });
    // skip the samples of the old frequency: everything already waiting in the ring and (network)
    // in the socket buffer, plus tuner settling (40 ms) or WLAN transit and the server's own
    // queue (100 ms). The tag lets the UI draw each spectrum at the frequency it was taken at.
    size_t before = bytesBeforeChange();
    spectrum.flush((int)std::min<size_t>(before / 2, (size_t)rate_ * 2), hz);
    restartLevel(before);  // and the gain control measures the new frequency only
}

void Engine::setHwFrequency(int64_t hz) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    applyFrequency(hz);
}

// The analog receiver does not tune the stick to the station itself: the station sits at an
// offset inside the 1.92 MHz wide band, so small steps only move the NCO (no retune, no gap)
// and the DC spike of the stick stays outside the channel.
int64_t Engine::analogTune(int64_t hz) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    if (hz != analogTuned_) {  // new station: forget the old RDS data and a dPMR call
        analog.rdsReset();
        analog.voiceRetuned();
    }
    analogTuned_ = hz;
    if (dev_ && dev_->fixedCenter()) {  // playback: the recorded band stays, only the NCO moves
        center_ = dev_->fixedCenterHz();
        analog.setOffset((double)(hz - center_));
        return center_;
    }
    int64_t off = hz - center_;
    const int64_t edge = (int64_t)(rate_ * 0.40);
    // keep the wanted signal away from the DC spike in the centre and from the band edges
    // (narrow input: 240 kHz wide, the station sits 50 kHz beside the centre)
    const bool narrow = rate_ < 1000000;
    const int64_t dcGuard = narrow ? 25000 : 150000, margin = narrow ? 15000 : 100000, shift = narrow ? 50000 : 300000;
    bool ok = !retune_ && std::llabs(off) > dcGuard && std::llabs(off) < edge - margin;
    if (!ok) {
        applyFrequency(hz + shift);
        off = hz - center_;
        retune_ = false;
    }
    analog.setOffset((double)off);
    return center_;
}

void Engine::setAnalogNarrow(bool on, bool restart) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    if (on == analogNarrow_) return;
    analogNarrow_ = on;
    if (restart && mode_ == Mode::Analog) setMode(Mode::Analog);
}

void Engine::setMode(Mode m) {
    std::lock_guard<std::recursive_mutex> l(mtx_);
    stopStream();
    mode_ = m;
    SampleSink* sink = nullptr;
    if (m != Mode::Dab) dab.shutdown();
    if (m != Mode::Ism && m != Mode::Adsb) raw.fifo.close();
    if (m != Mode::Analog) analog.setPcmTap("");
    switch (m) {
        case Mode::Analog:
            rate_ = analogNarrow_ ? AnalogRx::kNarrowRate : AnalogRx::kInputRate;
            bufLen_ = analogNarrow_ ? 4 * 4096 : 16 * 4096;  // ~17 ms either way
            analog.setInputRate((int)rate_);
            sink = &analog;
            audio.start(AnalogRx::kAudioRate);
            break;
        case Mode::Dab:
            rate_ = DabRx::kInputRate;
            bufLen_ = 16 * 4096;
            sink = &dab;
            audio.stop();  // restarted with the right rate on the first audio frame
            break;
        case Mode::Ism:
            rate_ = 250000;
            bufLen_ = 4 * 4096;
            sink = &raw;
            audio.stop();
            break;
        case Mode::Adsb:
            rate_ = 2400000;  // dump1090-fa's native rate
            bufLen_ = 16 * 4096;
            sink = &raw;
            audio.stop();
            break;
        case Mode::Ais:
            rate_ = AisRx::kInputRate;
            bufLen_ = 4 * 4096;
            sink = &ais;
            ais.reset();
            audio.stop();
            break;
        case Mode::Acars:
            rate_ = AcarsRx::kInputRate;
            bufLen_ = 8 * 4096;
            sink = &acars;
            audio.stop();
            break;
        case Mode::Idle:
            audio.stop();
            // rtl_tcp keeps streaming while idle: the lowest rate saves network and battery
            if (usable() && dev_->isNetwork()) timed(lost_, "idle rate", [&] { return dev_->setSampleRate(250000); });
            break;
    }
    sink_.store(sink);
    spectrum.setSampleRate(rate_);
    if (usable() && m != Mode::Idle) {
        timed(lost_, "set sample rate", [&] { return dev_->setSampleRate(rate_); });
        if (m == Mode::Analog && analogTuned_ > 0) {
            retune_ = true;  // other rate, possibly other input: tune the stick again with the offset
            analogTune(analogTuned_);
        }
        startStream();
    }
}

// Two threads: the reader (librtlsdr async read or rtl_tcp hand-over, high priority) and the
// processing thread.
void Engine::startStream() {
    if (!usable() || thread_.joinable()) return;
    timed(lost_, "reset buffer", [&] { return dev_->resetBuffer(); });
    if (!usable()) return;
    streamError.store(false);
    lastDataMs_.store(nowMs());
    streaming_.store(true);

    // ~2 s of samples at the highest rate; the USB thread only copies into it
    size_t want = 8u << 20;
    if (ring_.size() != want) ring_.assign(want, 0);
    rHead_.store(0);
    rTail_.store(0);
    procRun_.store(true);
    procThread_ = std::thread([this]() {
        setpriority(PRIO_PROCESS, 0, -10);
        processLoop();
    });

    SdrDevice* d = dev_.get();
    uint32_t len = bufLen_;
    readerDone_.store(false);
    auto rc = std::make_shared<ReaderCtx>();
    rc->engine = this;
    reader_ = rc;
    thread_ = std::thread([this, d, len, rc]() {
        // the USB thread must never be late, otherwise the stick's small FIFO overflows
        setpriority(PRIO_PROCESS, 0, -16);
        int r = d->readAsync(&Engine::rtlCallback, rc.get(), len);
        if (rc->abandoned.load()) return;  // stopStream() gave up on this reader long ago
        if (r < 0) {
            LOGE("sample stream ended with %d", r);
            lost_.store(true);
            streamError.store(true);
        }
        streaming_.store(false);
        readerDone_.store(true);
    });
}

// Ends both threads; returns once no callback runs any more.
void Engine::stopStream() {
    streaming_.store(false);
    if (thread_.joinable()) {
        // normal cancel even on a hung stick: it waits until the kernel has handed back every
        // transfer, so no buffer is freed while still in use. A cancel that comes before the
        // thread has entered readAsync() would be lost, so it is repeated until the thread ends.
        // The wait is bounded: this runs under mtx_, which every getter of the poll loop takes.
        dev_->cancel();
        bool left = true, marked = false;
        const int64_t t0 = nowMs();
        for (int i = 1; !readerDone_.load(); i++) {
            usleep(1000);
            if (i % 10 == 0) dev_->cancel();
            const int64_t waited = nowMs() - t0;
            if (waited >= 3000 && !marked) {  // 3 s without the reader leaving: the stick hangs
                LOGW("stopStream: reader still busy after 3 s, stick marked lost");
                lost_.store(true);
                dev_->markLost();
                marked = true;
            }
            if (waited >= 5000) {  // librtlsdr leaves within about a second of markLost(); this one does not
                left = false;
                break;
            }
        }
        if (left) {
            thread_.join();
        } else {
            // leave the reader behind: it keeps its context and (through close()) its device, and
            // from now on writes nothing into the Engine
            LOGE("stopStream: reader did not leave the hung stick, abandoned");
            reader_->abandoned.store(true);
            dev_->abandon();  // lets go of the USB file, keeps the descriptor number (UsbSdr::abandon)
            thread_.detach();
            streaming_.store(false);
            readerDone_.store(true);
        }
    }
    if (procThread_.joinable()) {
        procRun_.store(false);
        procThread_.join();
    }
}

// Polled by Kotlin every second; more than 2.5 s without data marks the stick as lost
// so the app can reconnect.
int Engine::msSinceData() const {
    if (!streaming_.load()) return -1;
    int ms = (int)(nowMs() - lastDataMs_.load());
    if (ms > 2500 && !lost_.load()) {
        LOGW("no samples for %d ms, stick hangs", ms);
        lost_.store(true);
    }
    return ms;
}

void Engine::rtlCallback(unsigned char* buf, uint32_t len, void* ctx) {
    auto* rc = static_cast<ReaderCtx*>(ctx);
    if (rc->abandoned.load(std::memory_order_relaxed)) return;
    Engine* self = rc->engine;
    self->lastDataMs_.store(nowMs(), std::memory_order_relaxed);
    // copy into the ring and return at once so the transfer is resubmitted immediately
    const size_t size = self->ring_.size();
    size_t h = self->rHead_.load(std::memory_order_relaxed);
    size_t t = self->rTail_.load(std::memory_order_acquire);
    size_t used = h - t;
    if (used + len > size) {
        uint64_t before = self->overrun_.fetch_add(len);
        if ((before >> 24) != ((before + len) >> 24)) LOGW("processing too slow, %llu MB dropped", (unsigned long long)((before + len) >> 20));
        return;
    }
    size_t pos = h % size;
    size_t first = std::min<size_t>(len, size - pos);
    memcpy(&self->ring_[pos], buf, first);
    if (first < len) memcpy(&self->ring_[0], buf + first, len - first);
    self->rHead_.store(h + len, std::memory_order_release);
}

std::vector<std::pair<double, double>> Engine::occupied(Mode m, int64_t center) {
    const double whole = 0.5 * rate_.load() + 1;
    switch (m) {
        case Mode::Dab: return {{-780e3, 780e3}};  // the ensemble: 1.536 MHz
        case Mode::Ais: {
            std::vector<std::pair<double, double>> o;
            for (double f : {161.975e6, 162.025e6}) o.push_back({f - (double)center - 15e3, f - (double)center + 15e3});
            return o;
        }
        case Mode::Acars: {
            std::vector<std::pair<double, double>> o;
            for (int64_t f : acars.channels()) o.push_back({(double)(f - center) - 15e3, (double)(f - center) + 15e3});
            return o;
        }
        default: return {{-whole, whole}};  // ADS-B pulses and 433 MHz sensors may be anywhere in the band
    }
}

// Takes fixed 16 KiB chunks so every sink sees the same block size, sleeps briefly when empty.
void Engine::processLoop() {
    const size_t size = ring_.size();
    const size_t chunk = 16384;  // multiple of 2 (I/Q pairs) and of the FFT input
    std::vector<uint8_t> tmp(chunk);
    spectrum.setSpurDetector(&spurs);
    uint32_t spurVer = ~0u;
    int64_t spurCenter = 0;
    Mode spurMode = Mode::Idle;
    size_t nMarked = 0;                       // marked lines handed to the analog receiver
    uint32_t carFrames = 0;                   // spectrum frames when the carrier was last looked at
    double carTuned = 0;                      // tuned frequency (absolute) then
    float carLo = 0, carHi = 0, carGuard = 0;  // and the channel
    while (procRun_.load(std::memory_order_relaxed)) {
        size_t h = rHead_.load(std::memory_order_acquire);
        size_t t = rTail_.load(std::memory_order_relaxed);
        if (h - t < chunk) {
            usleep(2000);
            continue;
        }
        size_t pos = t % size;
        size_t first = std::min(chunk, size - pos);
        memcpy(tmp.data(), &ring_[pos], first);
        if (first < chunk) memcpy(tmp.data() + first, &ring_[0], chunk - first);
        rTail_.store(t + chunk, std::memory_order_release);
        iqRec.write(tmp.data(), chunk);
        if (lvlSkip_.load(std::memory_order_relaxed) > 0 || nowMs() < lvlSkipUntil_.load(std::memory_order_relaxed)) {
            // still from before a gain or frequency change: not measured
            lvlSkip_.fetch_sub((int64_t)chunk, std::memory_order_relaxed);
        } else {
            // input level for the gain control: clipped samples and mean power
            uint64_t clip = 0;
            double sq = 0;
            for (size_t i = 0; i < chunk; i++) {
                uint8_t v = tmp[i];
                if (v == 0 || v == 255) clip++;
                double x = (v - 127.5) / 127.5;
                sq += x * x;
            }
            lvlClip_.fetch_add(clip, std::memory_order_relaxed);
            lvlN_.fetch_add(chunk, std::memory_order_relaxed);
            double old = lvlSq_.load(std::memory_order_relaxed);
            while (!lvlSq_.compare_exchange_weak(old, old + sq, std::memory_order_relaxed)) {}
        }
        spectrum.feed(tmp.data(), chunk);
        // spur filter: hand the confirmed lines to the receiver, relative to the current centre
        int64_t c = spectrum.currentCenter();
        const Mode md = mode_.load();
        if (spurs.version() != spurVer || c != spurCenter || md != spurMode) {
            spurVer = spurs.version();
            spurCenter = c;
            spurMode = md;
            std::vector<SpurLine> rel, marked;
            if (c != 0)
                for (auto l : spurs.lines()) {
                    l.hz -= (double)c;
                    rel.push_back(l);
                    if (l.manual) marked.push_back(l);
                }
            wideSpur_.setSpurs(rel);
            wideSpur_.setOccupied(occupied(md, c));
            analog.setSpurs(marked, (float)rate_.load() / Spectrum::N);  // the analog channel: only what the user marked
            nMarked = marked.size();
        } else if (md == Mode::Acars) {
            wideSpur_.setOccupied(occupied(md, c));  // the channel list may change at any time
        }
        // the modes without an analog channel: marked lines, and automatic lines outside the
        // decoder's signal, are removed from the band before the samples go to DAB, dump1090,
        // rtl_433, AIS or ACARS (spectrum and detector above still see them). The analog receiver
        // removes the marked lines in its channel itself, automatic lines never.
        if (md != Mode::Analog && md != Mode::Idle && spurs.count() > 0) {
            wideSpur_.processCu8(tmp.data(), chunk, (float)rate_.load());
            wideActive_.store(wideSpur_.active());
            std::vector<double> f;
            for (double r : wideSpur_.working()) f.push_back(r + (double)c);
            spurs.setFiltered(f);
        } else {
            wideActive_.store(0);
            if (md != Mode::Analog) spurs.setFiltered({});  // nothing removed: nothing hidden
        }
        // the station's carrier in the analog channel, where the notches must leave it alone wherever
        // it lies (SpurDetector::carrier): looked at again every quarter second, and at once after a
        // retune or a change of the channel, while lines are marked
        if (md == Mode::Analog && c != 0 && nMarked > 0) {
            const float res = (float)rate_.load() / Spectrum::N;
            const ChannelBand band = analog.channelBand(res);
            const double t = analog.tunedHz() + (double)c;
            const uint32_t fr = spurs.frames();
            if (band.guard > 0 && (fr - carFrames >= 6 || std::fabs(t - carTuned) > 100 || band.lo != carLo || band.hi != carHi || band.guard != carGuard)) {
                carFrames = fr;
                carTuned = t;
                carLo = band.lo; carHi = band.hi; carGuard = band.guard;
                const std::vector<std::pair<double, double>> guards = {{t, band.guard}, {t - analog.afcHz(), band.guard}};
                const SpurDetector::CarrierAt ca = spurs.carrier(t + band.lo - 0.5 * res, t + band.hi + 0.5 * res, guards);
                analog.setCarrier(ca.known, ca.hz - (double)c);
            }
        }
        SampleSink* s = sink_.load();
        if (s) s->onSamples(tmp.data(), chunk);
        if (md == Mode::Analog) {
            std::vector<double> f;
            for (double r : analog.spursRemoved()) f.push_back(r + (double)c);
            // a marked line on the tuned station's carrier stays in the signal and in every spectrum
            const ChannelBand band = analog.channelBand((float)rate_.load() / Spectrum::N);
            std::vector<std::pair<double, double>> keep;
            if (band.guard > 0 && c != 0) {
                keep.push_back({analog.tunedHz() + (double)c, band.guard});
                if (std::isfinite(band.carrier)) keep.push_back({analog.tunedHz() + band.carrier + (double)c, band.guard});
            }
            spurs.setFiltered(f, std::move(keep));
        }
    }
}
