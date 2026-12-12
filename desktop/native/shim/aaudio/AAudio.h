// SPDX-License-Identifier: GPL-2.0-or-later
// Linux build of the engine: the part of Android's AAudio API that audio_out.cpp uses, played
// through PulseAudio (PipeWire answers it too). A thread asks the data callback for blocks and
// writes them to a pa_simple stream, so audio_out.cpp stays the same on both systems.
#pragma once
#include <cstdint>

typedef int32_t aaudio_result_t;
typedef int32_t aaudio_data_callback_result_t;
enum {
    AAUDIO_OK = 0,
    AAUDIO_ERROR_INTERNAL = -896,
    AAUDIO_CALLBACK_RESULT_CONTINUE = 0,
    AAUDIO_CALLBACK_RESULT_STOP = 1,
    AAUDIO_DIRECTION_OUTPUT = 0,
    AAUDIO_FORMAT_PCM_FLOAT = 2,
    AAUDIO_PERFORMANCE_MODE_POWER_SAVING = 11,
    AAUDIO_SHARING_MODE_SHARED = 1,
    AAUDIO_USAGE_MEDIA = 1,
    AAUDIO_CONTENT_TYPE_MUSIC = 2,
};

struct AAudioStreamStruct;
struct AAudioStreamBuilderStruct;
typedef struct AAudioStreamStruct AAudioStream;
typedef struct AAudioStreamBuilderStruct AAudioStreamBuilder;
typedef aaudio_data_callback_result_t (*AAudioStream_dataCallback)(AAudioStream*, void*, void*, int32_t);
typedef void (*AAudioStream_errorCallback)(AAudioStream*, void*, aaudio_result_t);

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder** b);
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder*, int32_t);
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder*, int32_t);
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder*, int32_t);
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder*, int32_t);
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder*, int32_t);
void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder*, int32_t);
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder*, int32_t);
void AAudioStreamBuilder_setContentType(AAudioStreamBuilder*, int32_t);
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder*, AAudioStream_dataCallback, void*);
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder*, AAudioStream_errorCallback, void*);
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder*, AAudioStream**);
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder*);
int32_t AAudioStream_getSampleRate(AAudioStream*);
aaudio_result_t AAudioStream_requestStart(AAudioStream*);
aaudio_result_t AAudioStream_requestStop(AAudioStream*);
aaudio_result_t AAudioStream_close(AAudioStream*);
const char* AAudio_convertResultToText(aaudio_result_t);
