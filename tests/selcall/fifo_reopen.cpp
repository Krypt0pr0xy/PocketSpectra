// A tone decoder restarted on its FIFO (ToneSignalRunner restarts a multimon-ng that ended by
// itself on the same path, without touching the engine's taps): the engine's FifoWriter must
// notice that the reader went away (EPIPE) and connect to the new reader on its own.
// Usage: fifo_reopen workdir
#include "fifo_writer.h"
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

// opens the FIFO like multimon-ng (blocking until a writer comes), reads until [want] bytes or
// [ms] passed, then closes it; returns the bytes read
static size_t readFor(const std::string& path, size_t want, int ms) {
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return 0;
    fcntl(fd, F_SETFL, O_NONBLOCK);
    size_t got = 0;
    char buf[4096];
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (got < want && std::chrono::steady_clock::now() < end) {
        ssize_t n = ::read(fd, buf, sizeof buf);
        if (n > 0) got += (size_t)n;
        else std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    ::close(fd);
    return got;
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: fifo_reopen workdir\n"); return 2; }
    signal(SIGPIPE, SIG_IGN);  // as in the app: a write to a FIFO without reader gives EPIPE, no signal
    std::string path = std::string(argv[1]) + "/reopen.fifo";
    ::unlink(path.c_str());
    if (mkfifo(path.c_str(), 0600) != 0) { printf("   FAIL mkfifo\n"); return 1; }
    FifoWriter w;
    w.setPath(path);
    std::atomic<bool> run{true};
    std::thread writer([&] {  // the engine: 22050 Hz s16 in 10 ms blocks
        char block[441] = {};
        while (run) {
            w.write(block, sizeof block);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });
    size_t first = readFor(path, 20000, 3000);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // the decoder is gone, the engine writes on
    size_t second = readFor(path, 20000, 3000);  // started again on the same FIFO
    run = false;
    writer.join();
    w.close();
    ::unlink(path.c_str());
    bool ok = first >= 20000 && second >= 20000;
    printf("   %s FIFO reader restarted: %zu bytes before, %zu after, the writer connected again by itself\n", ok ? "OK  " : "FAIL", first, second);
    return ok ? 0 : 1;
}
