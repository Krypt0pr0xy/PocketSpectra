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
// [logFail] false: a plain failure is not logged (the caller logs it once itself).
template <typename F>
static int timed(std::atomic<bool>& lost, const char* what, F f, bool logFail = true) {
    int64_t t0 = nowMs();
    int r = f();
    int64_t dt = nowMs() - t0;
    if (r == -4 /* LIBUSB_ERROR_NO_DEVICE */ || dt > 700) {
        if (!lost.exchange(true)) LOGE("%s: stick does not respond (r=%d, %lld ms)", what, r, (long long)dt);
    } else if (r < 0 && logFail) {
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
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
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
        std::lock_guard<std::recursive_timed_mutex> l(mtx_);
        close();
    }
    int err = 0;
    TcpSdr* t = TcpSdr::connect(host, port, timeoutMs, &err);
    if (!t) return err;
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    close();  // in case another open ran meanwhile
    return attach(std::unique_ptr<SdrDevice>(t));
}

int Engine::openFile(const std::string& path, uint32_t rate, int64_t centerHz) {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    close();
    int err = 0;
    FileSdr* f = FileSdr::open(path, rate, centerHz, &err);
    if (!f) return err;
    attach(std::unique_ptr<SdrDevice>(f));
    center_ = centerHz;
    return 0;
}

float Engine::playbackProgress() {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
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
    // close() of a hung stick holds mtx_ for up to 5 s: the record button does not wait that long.
    std::unique_lock<std::recursive_timed_mutex> l(mtx_, std::defer_lock);
    const bool locked = l.try_lock_for(std::chrono::milliseconds(200));
    if (path.empty()) {
        iqRec.stop();
        rawRec_ = false;
        recSkip_ = 0;
        if (locked) updateTunerFilter();
        else tfPending_ = true;
        return true;
    }
    // the file keeps the whole band: the automatic width is set before the first sample, and what
    // was taken before the change (and while the tuner settles) does not go into the file
    rawRec_ = true;
    if (locked) {
        const uint32_t before = tfSent_;
        updateTunerFilter();
        if (tfSent_ != before && usable()) recSkip_.store((int64_t)settlingSkip() * 2);
    } else {
        // the width cannot be set now: the recording holds back every sample until the next
        // update (the app's poll tick, within 150 ms of the lock coming free) has set it
        recSkip_.store(INT64_MAX);
        tfPending_ = true;
    }
    if (!iqRec.start(path, 32u << 20)) {  // ~7 s at the highest rate
        rawRec_ = false;  // no recording: the filter is not held at the whole band for it
        recSkip_ = 0;
        if (locked) updateTunerFilter();
        return false;
    }
    return true;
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
    tfSent_ = 0;     // a new stick starts with the automatic width
    tfForce_ = false;
    tfFailed_ = false;
    updateTunerFilter();
    audio.setBufferMs(dev_->isNetwork() ? 500 : 150);
    LOGI("RTL-SDR opened (%s), tuner %d", dev_->isNetwork() ? "rtl_tcp" : "USB", tuner);
    return tuner > 0 ? tuner : 0;
}

// Stops everything and releases the stick; safe to call repeatedly.
void Engine::close() {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    stopStream();
    iqRec.stop();  // a raw recording belongs to one stick and one sample rate
    rawRec_ = false;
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
    tfState_ = -5;
    tfWidth_ = 0;
}

// Readable stick description for the UI, e.g. "RTLSDRBlog Blog V4, Tuner R828D" or
// "rtl_tcp 192.168.1.20:1234, Tuner R828D" (non-ASCII is replaced: JNI wants modified UTF-8).
std::string Engine::info() {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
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
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    if (!usable()) return {};
    return dev_->gains();
}

void Engine::setGain(int tenthDb) {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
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
    // everything already waiting in the ring and (network) in the socket buffer, plus tuner
    // settling (40 ms) or WLAN transit and the server's own queue (100 ms), at most 2 s
    size_t queued = (rHead_.load() - rTail_.load()) + dev_->inFlightBytes();
    size_t b = queued + 2 * (size_t)(dev_->isNetwork() ? rate_ / 10 : rate_ / 25);
    return std::min(b, (size_t)rate_ * 4);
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
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    if (usable()) timed(lost_, "ppm", [&] { return dev_->setPpm(ppm); });
}

void Engine::setBiasTee(bool on) {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    if (usable()) timed(lost_, "bias tee", [&] { return dev_->setBiasTee(on); });
}

void Engine::setDirectSampling(bool on) {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    directSampling_ = on;
    if (usable()) applyFrequency(center_);
    updateTunerFilter();
}

void Engine::setTunerFilter(bool on) {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    tfOn_ = on;
    updateTunerFilter();
}

void Engine::setTunerFilterWhole(bool whole) {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    // called on every poll tick: only a change sets the width, or a width recordIq() could not set
    if (whole == whole_ && !tfPending_) return;
    whole_ = whole;
    updateTunerFilter();
}

void Engine::refreshTunerFilter() {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    // the same channel width again (a demodulator set anew with the same values): nothing changes,
    // a width widened while following the station stays
    if (mode_.load() == Mode::Analog && analog.usedHalfWidth() == tfUsedHalf_) return;
    updateTunerFilter();
}

double Engine::usedHalfSpan() {
    const double whole = 0.5 * rate_.load();
    const double c = (double)center_.load();
    auto channels = [&](const std::vector<int64_t>& f, double half) {
        double h = 0;
        for (int64_t x : f) h = std::max(h, tunerfilter::halfSpan((double)x - c - half, (double)x - c + half));
        return f.empty() ? whole : h;
    };
    switch (mode_.load()) {
        case Mode::Analog: {
            const double off = (double)(analogTuned_ - center_.load());
            const double h = analog.usedHalfWidth();
            return analogTuned_ > 0 ? tunerfilter::halfSpan(off - h, off + h) : whole;
        }
        // DAB+ stays automatic: welle.io measures its noise 788-954 kHz from the centre, outside
        // any narrower filter, and its SNR would read too high
        case Mode::Ais: return channels({161975000, 162025000}, 15000);
        case Mode::Acars: return channels(acars.channels(), 15000);
        default: return whole;  // ADS-B pulses and 433 MHz sensors may be anywhere in the band
    }
}

void Engine::updateTunerFilter(bool follow) {
    const uint32_t sentBefore = tfSent_;
    const bool pending = tfPending_.exchange(false);
    int state;
    uint32_t req = 0;
    if (!usable()) state = -5;
    else if (dev_->fixedCenter()) state = -4;
    else if (dev_->isNetwork()) state = -2;
    else if (dsActive_ > 0) state = -3;
    else if (!tunerfilter::settable(dev_->tunerType())) state = -1;
    else {
        // the width follows the function only; the whole band while scanning, searching or
        // recording the raw signal, and when switched off
        if (tfOn_ && mode_.load() != Mode::Idle && !whole_ && !rawRec_) {
            const double half = usedHalfSpan();
            req = tunerfilter::request(dev_->tunerType(), half, rate_.load());
            // the station moved by the NCO alone (the stick was not retuned): the width set at the
            // last retune stays while it covers the station, and is never narrowed here (no write,
            // no retune of the tuner's PLL, no gap). When it no longer covers it, it is widened once
            // to cover the whole window the NCO may move in, so further steps write nothing either;
            // the next retune of the stick sets it afresh.
            if (!follow) tfUsedHalf_ = analog.usedHalfWidth();
            if (follow && !tfForce_ && !tfFailed_) {
                const bool covered = tfSent_ == 0 || (req != 0 && req <= tfSent_);
                if (covered) req = tfSent_;
                else req = tunerfilter::request(dev_->tunerType(), std::max(half, analogWindowHalf() + analog.usedHalfWidth()), rate_.load());
            }
        }
        const bool due = req != tfSent_ || tfForce_;
        // after a failed write the same request waits 5 s: no storm of register writes
        const bool backoff = tfFailed_ && req == tfFailReq_ && nowMs() - tfFailMs_ < 5000;
        if (due && !backoff) {
            const int r = timed(lost_, "tuner filter", [&] { return dev_->setTunerBandwidth(req); }, false);
            if (r >= 0) {
                LOGI("tuner filter %u Hz (%s)", (unsigned)(req ? tunerfilter::r82xxWidth((int)req) : 0), req ? "narrowed" : "automatic");
                tfSent_ = req;
                tfForce_ = false;
                tfFailed_ = false;
                flushSettling(center_.load());
            } else {
                // what the stick has now is unknown: written again (all of it) once the back-off is over
                if (!tfFailed_ || tfFailReq_ != req) LOGW("tuner filter %u Hz failed: %d", (unsigned)req, r);
                tfFailed_ = true;
                tfFailReq_ = req;
                tfFailMs_ = nowMs();
                tfForce_ = true;
            }
        }
        state = tfFailed_ ? -6 : tfSent_ ? 1 : 0;
    }
    // a raw recording started without the lock (recordIq): from now on, after the settling
    if (pending && rawRec_) recSkip_.store(tfSent_ != sentBefore && usable() ? (int64_t)settlingSkip() * 2 : 0);
    tfState_ = state;
    tfWidth_ = state == 1 ? tunerfilter::r82xxWidth((int)tfSent_) : state == 0 ? tunerfilter::r82xxWidth((int)rate_.load()) : 0;
    analog.setTunerPassband(state == 1 ? tfWidth_.load() / 2 : 0);
}

size_t Engine::settlingSkip() {
    // everything already waiting in the ring and (network) in the socket buffer, plus tuner
    // settling (40 ms) or WLAN transit and the server's own queue (100 ms); in samples
    size_t queued = (rHead_.load() - rTail_.load()) + dev_->inFlightBytes();
    return std::min<size_t>(queued / 2 + (dev_->isNetwork() ? rate_ / 10 : rate_ / 25), (size_t)rate_ * 2);
}

void Engine::flushSettling(int64_t hz) {
    if (!usable()) return;
    // the spectrum skips the samples taken before the change (the tag lets the UI draw each
    // spectrum at the frequency it was taken at), and so does the gain control's level
    const size_t before = bytesBeforeChange();
    spectrum.flush((int)(before / 2), hz);
    restartLevel(before);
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
        // leaving direct sampling sets the tuner up anew (librtlsdr: tuner init, fixed IF), which
        // forgets its filter; entering it takes the tuner out of the path
        if (dsActive_ > 0 && ds == 0) tfForce_ = true;
        dsActive_ = ds;
    }
    if (usable()) timed(lost_, "set frequency", [&] { return dev_->setFrequency((uint32_t)hz); });
    flushSettling(hz);
}

void Engine::setHwFrequency(int64_t hz) {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    applyFrequency(hz);
    updateTunerFilter();
}

// The analog receiver does not tune the stick to the station itself: the station sits at an
// offset inside the 1.92 MHz wide band, so small steps only move the NCO (no retune, no gap)
// and the DC spike of the stick stays outside the channel.
int64_t Engine::analogTune(int64_t hz) {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    if (hz != analogTuned_) {  // new station: forget the old RDS data and a dPMR call
        analog.rdsReset();
        analog.voiceRetuned();
    }
    analogTuned_ = hz;
    if (dev_ && dev_->fixedCenter()) {  // playback: the recorded band stays, only the NCO moves
        center_ = dev_->fixedCenterHz();
        analog.setOffset((double)(hz - center_));
        updateTunerFilter();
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
    // retuned: the width is chosen for the station's place; moved by the NCO only: kept, widened
    // once if needed (updateTunerFilter)
    updateTunerFilter(ok);
    return center_;
}

double Engine::analogWindowHalf() const {
    // the part of the band analogTune() lets the NCO use (same limits as there)
    const bool narrow = rate_ < 1000000;
    return rate_ * 0.40 - (narrow ? 15000 : 100000);
}

void Engine::setAnalogNarrow(bool on, bool restart) {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
    if (on == analogNarrow_) return;
    analogNarrow_ = on;
    if (restart && mode_ == Mode::Analog) setMode(Mode::Analog);
}

void Engine::setMode(Mode m) {
    std::lock_guard<std::recursive_timed_mutex> l(mtx_);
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
        // the new rate brought back the request of the last mode (librtlsdr keeps it): set this one's
        updateTunerFilter();
        startStream();
    } else {
        updateTunerFilter();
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

// Takes fixed 16 KiB chunks so every sink sees the same block size, sleeps briefly when empty.
void Engine::processLoop() {
    const size_t size = ring_.size();
    const size_t chunk = 16384;  // multiple of 2 (I/Q pairs) and of the FFT input
    std::vector<uint8_t> tmp(chunk);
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
        // a raw recording starts after the tuner filter has settled (see recordIq)
        if (recSkip_.load(std::memory_order_relaxed) > 0) recSkip_.fetch_sub((int64_t)chunk);
        else iqRec.write(tmp.data(), chunk);
        if (lvlSkip_.load(std::memory_order_relaxed) > 0 || nowMs() < lvlSkipUntil_.load(std::memory_order_relaxed)) {
            // still from before a change of gain, frequency or filter width: not measured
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
        SampleSink* s = sink_.load();
        if (s) s->onSamples(tmp.data(), chunk);
    }
}
