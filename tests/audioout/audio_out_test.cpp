// Audio output host test: the real audio_out.cpp against a scripted AAudio (the declarations are
// those of the Linux edition's shim). The test plays the system's part: it asks the data callback
// for blocks, reports stream errors, and refuses to open or to start a stream on demand.
#include "audio_out.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>
using namespace std::chrono;
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); printf("   %s ", ok_ ? "OK  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)

struct AAudioStreamBuilderStruct {
    int32_t rate = 0;
    AAudioStream_dataCallback data = nullptr;
    AAudioStream_errorCallback error = nullptr;
    void* dataUser = nullptr;
    void* errorUser = nullptr;
};
struct AAudioStreamStruct {
    AAudioStreamBuilderStruct cfg;
    bool started = false;
};

namespace sys {
std::mutex m;
int refuseOpens = 0, refuseStarts = 0;  // the next so many requests fail
int openTries = 0, closes = 0;
AAudioStream* live = nullptr;  // the open stream, if any (closed ones are kept: their address stays unique)

int tries() { std::lock_guard<std::mutex> l(m); return openTries; }
int closed() { std::lock_guard<std::mutex> l(m); return closes; }
AAudioStream* stream() { std::lock_guard<std::mutex> l(m); return live; }
bool running() { std::lock_guard<std::mutex> l(m); return live && live->started; }
void refuse(int opens, int starts) { std::lock_guard<std::mutex> l(m); refuseOpens = opens; refuseStarts = starts; }
// the stream breaks, as when headphones are pulled; back when the output has taken it away (the
// reopen runs on a thread of its own)
void fail(AAudioStream* s) {
    s->cfg.error(s, s->cfg.errorUser, AAUDIO_ERROR_INTERNAL);
    for (int i = 0; i < 200 && stream() == s; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
}
// the sound card asks for audio
std::vector<float> pull(int frames) {
    AAudioStream* s = stream();
    std::vector<float> out((size_t)frames * 2, 0.f);
    for (int i = 0; i < frames; i += 480) s->cfg.data(s, s->cfg.dataUser, out.data() + (size_t)i * 2, std::min(480, frames - i));
    return out;
}
bool waitFor(bool (*cond)(), int ms) {
    for (int i = 0; i < ms / 10; i++) {
        if (cond()) return true;
        std::this_thread::sleep_for(milliseconds(10));
    }
    return cond();
}
}  // namespace sys

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder** b) { *b = new AAudioStreamBuilderStruct(); return AAUDIO_OK; }
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder* b, int32_t r) { b->rate = r; }
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setContentType(AAudioStreamBuilder*, int32_t) {}
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder* b, AAudioStream_dataCallback cb, void* u) { b->data = cb; b->dataUser = u; }
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder* b, AAudioStream_errorCallback cb, void* u) { b->error = cb; b->errorUser = u; }
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder* b) { delete b; return AAUDIO_OK; }
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder* b, AAudioStream** out) {
    std::lock_guard<std::mutex> l(sys::m);
    sys::openTries++;
    if (sys::refuseOpens > 0) { sys::refuseOpens--; return AAUDIO_ERROR_INTERNAL; }
    auto* s = new AAudioStreamStruct();
    s->cfg = *b;
    sys::live = *out = s;
    return AAUDIO_OK;
}
int32_t AAudioStream_getSampleRate(AAudioStream* s) { return s->cfg.rate; }
aaudio_result_t AAudioStream_requestStart(AAudioStream* s) {
    std::lock_guard<std::mutex> l(sys::m);
    if (sys::refuseStarts > 0) { sys::refuseStarts--; return AAUDIO_ERROR_INTERNAL; }
    s->started = true;
    return AAUDIO_OK;
}
aaudio_result_t AAudioStream_requestStop(AAudioStream* s) { std::lock_guard<std::mutex> l(sys::m); s->started = false; return AAUDIO_OK; }
aaudio_result_t AAudioStream_close(AAudioStream* s) {
    std::lock_guard<std::mutex> l(sys::m);
    sys::closes++;
    s->started = false;
    if (sys::live == s) sys::live = nullptr;
    return AAUDIO_OK;
}
const char* AAudio_convertResultToText(aaudio_result_t r) { return r == AAUDIO_OK ? "OK" : "refused"; }

// ms of a constant level on both channels
static void feed(AudioOut& a, float level, int ms) {
    std::vector<float> block(480 * 2, level);
    for (int i = 0; i < ms / 10; i++) a.write(block.data(), 480);
}
// samples of this level / of any other level but silence
static void count(const std::vector<float>& v, float level, size_t& same, size_t& other) {
    same = other = 0;
    for (float x : v) {
        if (std::fabs(x - level) < 1e-6f) same++;
        else if (x != 0.f) other++;
    }
}

int main() {
    const int kRate = 48000;
    size_t same, other;
    {
        AudioOut a;
        a.start(kRate);
        feed(a, 0.25f, 300);
        count(sys::pull(4800), 0.25f, same, other);
        CHECK(sys::running() && same == 9600 && other == 0, "start: the stream runs and plays what was written (%zu of 9600 samples)", same);

        // 1) the route changes: the first three opens after the error are refused
        feed(a, 0.25f, 200);  // in the buffer when the error comes
        int before = sys::tries();
        sys::refuse(3, 0);
        sys::fail(sys::stream());
        bool back = sys::waitFor(sys::running, 3000);
        CHECK(back && sys::tries() - before == 4, "three refused opens after an error: the fourth try brings the output back (%d tries, stream %s)",
              sys::tries() - before, back ? "runs" : "missing");
        if (back) {
            // 2) what was buffered before the error is not played after it
            sys::pull(480);
            feed(a, -0.5f, 300);
            count(sys::pull(4800), -0.5f, same, other);
            CHECK(same == 9600 && other == 0, "after the reopen only new audio is played (%zu new, %zu old samples of 9600)", same, other);
        }

        // 3) a stream that opens but does not start counts as not opened: closed, tried again
        before = sys::tries();
        int closedBefore = sys::closed();
        sys::refuse(0, 1);
        if (sys::stream()) sys::fail(sys::stream());
        std::this_thread::sleep_for(milliseconds(100));
        const bool silentFirst = !sys::running();
        back = sys::waitFor(sys::running, 3000);
        CHECK(silentFirst && back && sys::tries() - before == 2 && sys::closed() - closedBefore == 2,
              "a refused start: that stream is closed and the next try runs (%d tries, %d streams closed, %s)",
              sys::tries() - before, sys::closed() - closedBefore, back ? "runs" : "not running");

        // 4) an error of a stream that is long gone leaves the current one alone
        before = sys::tries();
        AAudioStream* cur = sys::stream();
        AAudioStream old;
        old.cfg = cur ? cur->cfg : AAudioStreamBuilderStruct();
        if (cur) old.cfg.error(&old, old.cfg.errorUser, AAUDIO_ERROR_INTERNAL);
        std::this_thread::sleep_for(milliseconds(200));
        CHECK(cur && sys::stream() == cur && sys::running() && sys::tries() == before, "a late error of an old stream: the running one stays (%d new opens)", sys::tries() - before);

        // 5) nothing helps: it ends after a few tries, and the next start() opens again
        before = sys::tries();
        sys::refuse(1000, 0);
        if (sys::stream()) sys::fail(sys::stream());
        std::this_thread::sleep_for(milliseconds(2500));
        const int n = sys::tries() - before;
        std::this_thread::sleep_for(milliseconds(500));
        const int later = sys::tries() - before;
        sys::refuse(0, 0);
        const bool again = a.start(kRate);
        CHECK(n > 1 && n <= 10 && later == n && again && sys::running(), "every open refused: given up after %d tries (%d later), start() opens again: %s", n, later, again ? "yes" : "no");

        // 6) stop() during the pause between two tries: no further try, and stop() does not wait
        sys::refuse(1000, 0);
        sys::fail(sys::stream());
        std::this_thread::sleep_for(milliseconds(100));
        const auto t0 = steady_clock::now();
        a.stop();
        const long stopMs = (long)duration_cast<milliseconds>(steady_clock::now() - t0).count();
        before = sys::tries();
        std::this_thread::sleep_for(milliseconds(800));
        CHECK(stopMs < 200 && sys::tries() == before && !sys::stream(), "stop() while the reopen waits: back after %ld ms, %d tries after it", stopMs, sys::tries() - before);

        // 7) the object goes while a reopen waits: the destructor ends the wait
        sys::refuse(0, 0);
        a.start(kRate);
        sys::refuse(1000, 0);
        sys::fail(sys::stream());
        std::this_thread::sleep_for(milliseconds(100));
    }
    const int atEnd = sys::tries();
    std::this_thread::sleep_for(milliseconds(800));
    CHECK(sys::tries() == atEnd && !sys::stream(), "destroyed while the reopen waits: no try after it (%d)", sys::tries() - atEnd);

    printf(fails ? "AUDIO OUT TEST FAILED (%d)\n" : "audio out: all checks passed\n", fails);
    return fails ? 1 : 0;
}
