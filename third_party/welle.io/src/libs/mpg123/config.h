/*
	config.h for the libmpg123 sources in this directory, as welle.io and the apps that bundle it
	build them: decoder only, fed from memory (mpg123_open_feed), generic C code (OPT_GENERIC is
	set by the build), no file, network or module support.

	Written by hand after ports/cmake/src/config.cmake.h.in of mpg123 1.34.1 instead of generated
	by configure, so that one file serves every target (Android arm64-v8a, armeabi-v7a and
	x86_64, Linux, macOS). The only value that differs between them is the size of off_t; it is
	derived below, and lfs_wrap.c refuses to compile if it is wrong (its MPG123_STATIC_ASSERT).
*/
#ifndef MPG123_BUNDLED_CONFIG_H
#define MPG123_BUNDLED_CONFIG_H

/* Size of off_t: 8 on every 64 bit target, on macOS and with _FILE_OFFSET_BITS=64, else 4
   (32 bit Android and Linux). No explicit *64 functions (LFS_LARGEFILE_64 stays undefined). */
#if defined(__LP64__) || defined(__APPLE__) || (defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64)
#define SIZEOF_OFF_T 8
#else
#define SIZEOF_OFF_T 4
#endif

/* Define if __attribute__((aligned(16))) shall be used */
#define CCALIGN 1

/* Define if frame index should be used. */
#define FRAME_INDEX 1
#define INDEX_SIZE 1000

#define GAPLESS 1

/* Define to indicate that float storage follows IEEE754. */
#define IEEE_FLOAT 1

/* Floating point decoder with float samples (what configure sets for a generic build). */
#define REAL_IS_FLOAT 1

/* Define for new Huffman decoding scheme. */
#define USE_NEW_HUFFTABLE 1

#define HAVE_ATOLL 1
#define HAVE_DIRENT_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_LIMITS_H 1
#define HAVE_LOCALE_H 1
#define HAVE_SIGNAL_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRERROR 1
#define HAVE_STRINGS_H 1
#define HAVE_STRING_H 1
#define HAVE_STRTOK_R 1
#define HAVE_SYS_SELECT_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H 1

#define PACKAGE_NAME "mpg123"
#define PACKAGE_VERSION "1.34.1"

#endif
