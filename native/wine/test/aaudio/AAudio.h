/* The part of Android's AAudio that sound.c uses, for the phone that sound.c in this folder plays. */
#ifndef TEST_AAUDIO_H
#define TEST_AAUDIO_H

#include <stdint.h>

typedef struct AAudioStream AAudioStream;
typedef struct AAudioStreamBuilder AAudioStreamBuilder;
typedef int32_t aaudio_result_t, aaudio_direction_t, aaudio_format_t, aaudio_stream_state_t, aaudio_data_callback_result_t;

enum
{
    AAUDIO_OK = 0,
    AAUDIO_DIRECTION_OUTPUT = 0,
    AAUDIO_DIRECTION_INPUT = 1,
    AAUDIO_SHARING_MODE_SHARED = 1,
    AAUDIO_USAGE_GAME = 14,
    AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION = 7,
    AAUDIO_PERFORMANCE_MODE_LOW_LATENCY = 12,
    AAUDIO_FORMAT_PCM_I16 = 1,
    AAUDIO_FORMAT_PCM_FLOAT = 2,
    AAUDIO_CALLBACK_RESULT_CONTINUE = 0,
    AAUDIO_STREAM_STATE_PAUSING = 5,
    AAUDIO_STREAM_STATE_PAUSED = 6,
};

typedef aaudio_data_callback_result_t (*AAudioStream_dataCallback)(AAudioStream *, void *, void *, int32_t);
typedef void (*AAudioStream_errorCallback)(AAudioStream *, void *, aaudio_result_t);

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder **builder);
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder *builder, int32_t direction);
void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder *builder, int32_t mode);
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder *builder, int32_t usage);
void AAudioStreamBuilder_setInputPreset(AAudioStreamBuilder *builder, int32_t preset);
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder *builder, int32_t mode);
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder *builder, int32_t rate);
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder *builder, int32_t channels);
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder *builder, aaudio_format_t format);
void AAudioStreamBuilder_setBufferCapacityInFrames(AAudioStreamBuilder *builder, int32_t frames);
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder *builder, AAudioStream_dataCallback callback, void *user);
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder *builder, AAudioStream_errorCallback callback, void *user);
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder *builder, AAudioStream **stream);
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder *builder);

int32_t AAudioStream_getSampleRate(AAudioStream *stream);
int32_t AAudioStream_getChannelCount(AAudioStream *stream);
aaudio_format_t AAudioStream_getFormat(AAudioStream *stream);
int32_t AAudioStream_getFramesPerBurst(AAudioStream *stream);
int32_t AAudioStream_getBufferCapacityInFrames(AAudioStream *stream);
aaudio_result_t AAudioStream_setBufferSizeInFrames(AAudioStream *stream, int32_t frames);
int32_t AAudioStream_getXRunCount(AAudioStream *stream);
int64_t AAudioStream_getFramesWritten(AAudioStream *stream);
int64_t AAudioStream_getFramesRead(AAudioStream *stream);
aaudio_stream_state_t AAudioStream_getState(AAudioStream *stream);
aaudio_result_t AAudioStream_waitForStateChange(AAudioStream *stream, aaudio_stream_state_t from,
                                                aaudio_stream_state_t *to, int64_t timeout);
aaudio_result_t AAudioStream_requestStart(AAudioStream *stream);
aaudio_result_t AAudioStream_requestPause(AAudioStream *stream);
aaudio_result_t AAudioStream_requestFlush(AAudioStream *stream);
aaudio_result_t AAudioStream_requestStop(AAudioStream *stream);
aaudio_result_t AAudioStream_close(AAudioStream *stream);

#endif
