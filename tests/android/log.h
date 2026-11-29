#pragma once
#include <cstdio>
#define ANDROID_LOG_INFO 0
#define ANDROID_LOG_WARN 1
#define ANDROID_LOG_ERROR 2
#define __android_log_print(l, t, ...) (fprintf(stderr, __VA_ARGS__), fprintf(stderr, "\n"))
#define __android_log_write(l, t, m) (fprintf(stderr, "%s: %s\n", t, m))
