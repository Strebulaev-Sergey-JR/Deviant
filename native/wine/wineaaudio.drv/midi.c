/*
 * The way from a program's MIDI messages to the phone's speaker. The program's threads put messages
 * into a ring, and Android's thread, which must never wait, takes them from it and has the
 * synthesiser calculate what is to be heard. The synthesiser belongs to Android's thread alone.
 */
#ifndef MIDI_TEST
#if 0
#pragma makedep unix
#endif
#include "config.h"
#endif

#include <aaudio/AAudio.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "midi.h"
#include "synth.h"

/* A power of two. What does not fit while the phone takes nothing is lost. */
#define RING 4096
#define RATE 48000

struct midi
{
    struct synth *synth;
    AAudioStream *stream;
    pthread_mutex_t lock; /* only between the program's threads */
    _Atomic unsigned int head, tail;
    _Atomic int lost;
    _Atomic uint32_t volume;
    unsigned char status; /* the last one, which a message may leave out */
    uint32_t ring[RING];
};

static aaudio_data_callback_result_t play(AAudioStream *stream, void *user, void *data, int32_t frames)
{
    struct midi *midi = user;
    unsigned int tail = atomic_load_explicit(&midi->tail, memory_order_relaxed);
    const unsigned int head = atomic_load_explicit(&midi->head, memory_order_acquire);
    const uint32_t volume = atomic_load_explicit(&midi->volume, memory_order_relaxed);
    const float left = (volume & 0xffff) / 65535.0f, right = (volume >> 16) / 65535.0f;
    float *out = data;
    int32_t i;

    (void)stream;
    for (; tail != head; tail++) synth_message(midi->synth, midi->ring[tail % RING]);
    atomic_store_explicit(&midi->tail, tail, memory_order_release);
    synth_render(midi->synth, out, frames);
    for (i = 0; i < frames; i++)
    {
        out[2 * i] *= left;
        out[2 * i + 1] *= right;
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void lose(AAudioStream *stream, void *user, aaudio_result_t error)
{
    struct midi *midi = user;

    (void)stream;
    (void)error;
    atomic_store(&midi->lost, 1);
}

static int open_stream(struct midi *midi)
{
    AAudioStreamBuilder *builder;
    int rate;

    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return 0;
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setSampleRate(builder, RATE);
    AAudioStreamBuilder_setDataCallback(builder, play, midi);
    AAudioStreamBuilder_setErrorCallback(builder, lose, midi);
    if (AAudioStreamBuilder_openStream(builder, &midi->stream) != AAUDIO_OK) midi->stream = NULL;
    AAudioStreamBuilder_delete(builder);
    if (!midi->stream) return 0;

    rate = AAudioStream_getSampleRate(midi->stream);
    /* The synthesiser is made for the rate of the stream, which is asked for but not promised. */
    if (!midi->synth) midi->synth = synth_new(rate);
    if (midi->synth && AAudioStream_getFormat(midi->stream) == AAUDIO_FORMAT_PCM_FLOAT &&
        AAudioStream_getChannelCount(midi->stream) == 2 && AAudioStream_requestStart(midi->stream) == AAUDIO_OK)
        return 1;
    AAudioStream_close(midi->stream);
    midi->stream = NULL;
    return 0;
}

struct midi *midi_open(void)
{
    struct midi *midi = calloc(1, sizeof(*midi));

    if (!midi) return NULL;
    pthread_mutex_init(&midi->lock, NULL);
    atomic_init(&midi->volume, 0xffffffffu);
    if (open_stream(midi)) return midi;
    midi_close(midi);
    return NULL;
}

void midi_close(struct midi *midi)
{
    /* Closing waits for Android's thread to have left. */
    if (midi->stream) AAudioStream_close(midi->stream);
    synth_free(midi->synth);
    pthread_mutex_destroy(&midi->lock);
    free(midi);
}

/* With the lock held. */
static void put(struct midi *midi, uint32_t message)
{
    const unsigned int head = atomic_load_explicit(&midi->head, memory_order_relaxed);

    /* Headphones that were pulled out take the stream with them. */
    if (atomic_exchange(&midi->lost, 0))
    {
        if (midi->stream) AAudioStream_close(midi->stream);
        midi->stream = NULL;
    }
    if (!midi->stream && !open_stream(midi)) return;
    if (head - atomic_load_explicit(&midi->tail, memory_order_acquire) >= RING) return;
    midi->ring[head % RING] = message;
    atomic_store_explicit(&midi->head, head + 1, memory_order_release);
}

void midi_send(struct midi *midi, uint32_t message)
{
    pthread_mutex_lock(&midi->lock);
    if (!(message & 0x80))
    {
        /* The status is the one before, and the bytes are the data. */
        if (!midi->status)
        {
            pthread_mutex_unlock(&midi->lock);
            return;
        }
        message = (message << 8) | midi->status;
    }
    else if ((message & 0xff) < 0xf0) midi->status = message & 0xff;
    /* Of what belongs to the system only the reset means anything here. */
    if ((message & 0xff) < 0xf0 || (message & 0xff) == 0xff) put(midi, message);
    pthread_mutex_unlock(&midi->lock);
}

void midi_long(struct midi *midi, const unsigned char *data, unsigned int length)
{
    /* "General MIDI on", and what Roland and Yamaha instruments are told to begin anew with. */
    static const unsigned char gm[] = { 0xf0, 0x7e, 0x7f, 0x09 };
    static const unsigned char gs[] = { 0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f };
    static const unsigned char xg[] = { 0xf0, 0x43, 0x10, 0x4c, 0x00, 0x00, 0x7e };

    if ((length >= sizeof(gm) && !memcmp(data, gm, sizeof(gm))) ||
        (length >= sizeof(gs) && !memcmp(data, gs, sizeof(gs))) ||
        (length >= sizeof(xg) && !memcmp(data, xg, sizeof(xg))))
        midi_reset(midi);
}

void midi_set_volume(struct midi *midi, uint32_t volume)
{
    atomic_store(&midi->volume, volume);
}

void midi_reset(struct midi *midi)
{
    pthread_mutex_lock(&midi->lock);
    midi->status = 0;
    put(midi, 0xff);
    pthread_mutex_unlock(&midi->lock);
}
