// SPDX-License-Identifier: GPL-2.0-or-later
// Linux build of the engine: the few Android log calls go to stderr.
#pragma once
#include <cstdio>
#define ANDROID_LOG_DEBUG 3
#define ANDROID_LOG_INFO 4
#define ANDROID_LOG_WARN 5
#define ANDROID_LOG_ERROR 6
inline int __android_log_write(int prio, const char* tag, const char* msg) {
    return fprintf(stderr, "%c %s: %s\n", prio >= ANDROID_LOG_ERROR ? 'E' : prio == ANDROID_LOG_WARN ? 'W' : 'I', tag, msg);
}
