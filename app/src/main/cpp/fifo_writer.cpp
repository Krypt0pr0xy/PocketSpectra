// SPDX-License-Identifier: GPL-2.0-or-later
// Non-blocking writer into a named pipe for the external decoders, see fifo_writer.h.
#include "fifo_writer.h"
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

void FifoWriter::setPath(const std::string& path) {
    std::lock_guard<std::mutex> l(mtx_);
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    path_ = path;
}

void FifoWriter::close() {
    std::lock_guard<std::mutex> l(mtx_);
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    path_.clear();
}

bool FifoWriter::active() {
    std::lock_guard<std::mutex> l(mtx_);
    return !path_.empty();
}

// Never blocks the processing thread: the pipe is non-blocking with a 1 MiB buffer, and
// whatever does not fit is counted as dropped.
void FifoWriter::write(const void* data, size_t nBytes) {
    std::lock_guard<std::mutex> l(mtx_);
    if (path_.empty()) return;
    if (fd_ < 0) {
        // fails with ENXIO until the decoder has opened the pipe for reading
        fd_ = ::open(path_.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) return;
        fcntl(fd_, F_SETPIPE_SZ, 1 << 20);
        LOGI("fifo connected: %s", path_.c_str());
    }
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t off = 0;
    while (off < nBytes) {
        ssize_t w = ::write(fd_, p + off, nBytes - off);
        if (w > 0) {
            off += (size_t)w;
            continue;
        }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && errno == EAGAIN) {
            dropped_ += nBytes - off;  // decoder too slow, drop the rest
            break;
        }
        LOGW("fifo closed by reader (%d)", errno);  // EPIPE: decoder went away
        ::close(fd_);
        fd_ = -1;
        break;
    }
}
