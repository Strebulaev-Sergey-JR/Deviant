/*
 * Plays what a Windows program writes, through Android's AAudio.
 *
 * The program fills a ring, and Android's own thread, which goes before nearly everything else on
 * the phone, takes from it whenever the phone wants more. That thread must never wait for a slow
 * one, so there is no lock between the two: the program only moves the end of the ring and Android
 * only its beginning.
 *
 * Two things can come too late, and each has its own cure. When Android's thread is late, the
 * phone's buffer runs dry: it gets one more step of reserve. When the program is late, the ring
 * runs dry: then nothing is played until there is more in it than one step, and that much is kept
 * from then on. Both go back again after a while without a gap, the first only when it could be
 * seen that the last step was never touched. So a quiet phone answers quickly and a busy one does
 * not crackle. A gap that still happens fades out and in, because it is the jump that crackles.
 *
 * Recording is the same ring the other way round: Android's thread moves its end and the program its
 * beginning. The microphone is only open between start and stop, and what finds no room is dropped.
 */
#ifndef SOUND_TEST
#if 0
#pragma makedep unix
#endif
#include "config.h"
#endif

#include <aaudio/AAudio.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#include "sound.h"

/* A jump over so many frames, 1.3 ms at 48 kHz, is not heard as a click. */
#define FADE 64

#ifndef SECOND
#define SECOND 1000000000ll
#endif

/* The least the phone's buffer is ever set to, and what it begins with, in the phone's own steps. */
#define LEAST_STEPS 2
#define FIRST_STEPS 3

struct sound
{
    struct sound_config config;
    unsigned int in_frame;
    aaudio_format_t format;

    /* The phone's side, only for the program's threads. */
    pthread_mutex_t device;
    AAudioStream *stream;
    int32_t step;       /* what the phone takes at once, in frames */
    int32_t most;       /* what its buffer can hold */
    int32_t steps;      /* what it is set to hold */
    int32_t dry_before; /* how often it had run dry when that was last looked at */
    int64_t grow_at;
    int64_t shrunk_at;
    int64_t quiet_since;
    int64_t patience;
    int64_t reopen_at;
    unsigned int gaps_before;
    int64_t reserve_since;

    /* Both sides see these. */
    atomic_ullong written, played;
    atomic_int playing;
    atomic_int inside;    /* Android's thread is in give() */
    atomic_int forget;    /* it shall begin as if nothing had been played */
    atomic_int lost;      /* the phone took the stream away, for example with the headphones */
    atomic_int overran;   /* what the microphone heard did not fit into the ring */
    atomic_uint gaps;     /* that were short, so the program was late and did not just pause */
    atomic_uint reserve;  /* what the ring has to hold before it plays on after a gap */
    atomic_int lowest;    /* the least the phone's buffer held since it was last looked at */
    _Atomic float volume[SOUND_CHANNELS];
    int wake;

    /* Only for Android's thread. */
    float gain[SOUND_CHANNELS];
    float last[SOUND_CHANNELS];
    int begun;            /* something was played already */
    int dry;
    unsigned int tail;    /* what is left of fading out */
    unsigned int rise;    /* what is left of fading in */
    uint64_t silent;      /* how long the gap is by now */
    unsigned int waited;  /* how long there was something to play and it waited for more */
    unsigned int since_wake;
};

static int64_t now(void)
{
    struct timespec time;

    clock_gettime(CLOCK_MONOTONIC, &time);
    return time.tv_sec * 1000000000ll + time.tv_nsec;
}

static void ring_bell(struct sound *sound)
{
    uint64_t one = 1;
    ssize_t ignored = write(sound->wake, &one, sizeof(one));

    (void)ignored;
}

/* One sample of the program's, between -1 and 1. */
static inline float sample(const unsigned char *from, enum sound_format format, unsigned int i)
{
    switch (format)
    {
    case SOUND_S16: return ((const int16_t *)from)[i] * (1.0f / 32768.0f);
    case SOUND_F32: return ((const float *)from)[i];
    case SOUND_U8: return (from[i] - 128) * (1.0f / 128.0f);
    case SOUND_S24:
        from += i * 3;
        return (int32_t)((uint32_t)from[0] << 8 | (uint32_t)from[1] << 16 | (uint32_t)from[2] << 24) * (1.0f / 2147483648.0f);
    case SOUND_S32: return ((const int32_t *)from)[i] * (1.0f / 2147483648.0f);
    }
    return 0.0f;
}

/* Beyond 1 it would wrap around where whole numbers are played. */
static inline int16_t whole(float value)
{
    value *= 32768.0f;
    if (value > 32767.0f) return 32767;
    if (value < -32768.0f) return -32768;
    return (int16_t)value;
}

static inline void put(struct sound *sound, void *out, unsigned int i, float value)
{
    if (sound->format == AAUDIO_FORMAT_PCM_FLOAT) ((float *)out)[i] = value;
    else ((int16_t *)out)[i] = whole(value);
}

/* Copies what needs nothing done to it, which is nearly always all of it, and works out the rest. */
static void convert(struct sound *sound, unsigned char *out, const unsigned char *from, unsigned int frames,
                    const float *target)
{
    const unsigned int channels = sound->config.channels;
    const enum sound_format format = sound->config.format;
    unsigned int i, c, plain = !sound->rise;

    for (c = 0; c < channels; c++)
        if (sound->gain[c] != 1.0f || target[c] != 1.0f) plain = 0;

    if (plain && (format == SOUND_S16 || format == SOUND_F32))
    {
        memcpy(out, from, (size_t)frames * sound->in_frame);
        return;
    }
    if (plain && sound->format == AAUDIO_FORMAT_PCM_FLOAT)
    {
        for (i = 0; i < frames * channels; i++) ((float *)out)[i] = sample(from, format, i);
        return;
    }
    for (i = 0; i < frames; i++)
    {
        float fade = 1.0f;

        if (sound->rise) fade = 1.0f - (float)sound->rise-- / (FADE + 1);
        for (c = 0; c < channels; c++)
        {
            /* A volume that jumps clicks as well. */
            sound->gain[c] += (target[c] - sound->gain[c]) * (1.0f / FADE);
            if (sound->gain[c] - target[c] < 0.0005f && target[c] - sound->gain[c] < 0.0005f)
                sound->gain[c] = target[c];
            put(sound, out, i * channels + c, sample(from, format, i * channels + c) * sound->gain[c] * fade);
        }
    }
}

/*
 * How loud the player wants the game, beside the phone's own volume: a line "volume=NN", in percent, of the
 * file that the app writes into while a game runs. Looked at about once a second, on a program's thread.
 */
static _Atomic float game_volume = 1.0f;

/* The microphone, by the same file: "mic=NNN", how loud the game hears it in percent, 0 for not at all, and
 * "clean=1" to have Android take out noise and echo, which holds from the next time the microphone is opened. */
static _Atomic float microphone_gain = 1.0f;
static _Atomic int microphone_clean;

static void follow_volume(void)
{
    static _Atomic int64_t again;
    const char *path = getenv("GAMEDECK_LIVE_FILE");
    const int64_t time = now();
    int64_t due = atomic_load_explicit(&again, memory_order_relaxed);
    char text[256], *line;
    size_t length;
    FILE *file;

    if (!path || time < due || !atomic_compare_exchange_strong(&again, &due, time + SECOND)) return;
    if (!(file = fopen(path, "re"))) return;
    length = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    text[length] = 0;
    for (line = text; line; line = strchr(line, '\n'), line = line ? line + 1 : NULL)
    {
        if (!strncmp(line, "volume=", 7))
        {
            const long percent = strtol(line + 7, NULL, 10);

            if (percent >= 0 && percent <= 100) atomic_store(&game_volume, percent / 100.0f);
        }
        else if (!strncmp(line, "mic=", 4))
        {
            const long percent = strtol(line + 4, NULL, 10);

            if (percent >= 0 && percent <= 300) atomic_store(&microphone_gain, percent / 100.0f);
        }
        else if (!strncmp(line, "clean=", 6)) atomic_store(&microphone_clean, line[6] == '1');
    }
}

/* Android wants frames. This is its thread: no waiting, no memory, nothing of Wine's. */
static aaudio_data_callback_result_t give(AAudioStream *stream, void *user, void *data, int32_t wanted)
{
    struct sound *sound = user;
    const unsigned int channels = sound->config.channels;
    const unsigned int out_frame = channels * (sound->format == AAUDIO_FORMAT_PCM_FLOAT ? sizeof(float) : sizeof(int16_t));
    unsigned int frames = wanted > 0 ? wanted : 0, given = 0, held = 0, i, c;
    unsigned char *out = data;
    int playing, wake = 0;

    atomic_store(&sound->inside, 1);
    if (atomic_exchange_explicit(&sound->forget, 0, memory_order_relaxed))
    {
        sound->begun = sound->dry = 0;
        sound->silent = sound->waited = sound->since_wake = sound->tail = sound->rise = 0;
        memset(sound->last, 0, sizeof(sound->last));
    }
    playing = atomic_load(&sound->playing);
    if (playing)
    {
        uint64_t played = atomic_load_explicit(&sound->played, memory_order_relaxed);
        int level = (int)(AAudioStream_getFramesWritten(stream) - AAudioStream_getFramesRead(stream));
        float target[SOUND_CHANNELS];

        /* Before anything was played the phone's buffer is empty and that says nothing. */
        if (sound->begun && level >= 0 && level < atomic_load_explicit(&sound->lowest, memory_order_relaxed))
            atomic_store_explicit(&sound->lowest, level, memory_order_relaxed);

        held = (unsigned int)(atomic_load_explicit(&sound->written, memory_order_acquire) - played);
        if (sound->dry && held)
        {
            unsigned int reserve = atomic_load_explicit(&sound->reserve, memory_order_relaxed);

            /* The end of a sound never becomes more than it is, so the wait for more has an end too. */
            if (held < reserve && sound->waited < reserve)
            {
                sound->waited += frames;
                held = 0;
            }
            else
            {
                if (sound->silent < sound->config.rate) atomic_fetch_add_explicit(&sound->gaps, 1, memory_order_relaxed);
                sound->dry = 0;
                sound->waited = 0;
                sound->silent = 0;
                sound->rise = FADE;
            }
        }

        given = frames < held ? frames : held;
        if (given)
        {
            const unsigned int begin = (unsigned int)(played % sound->config.capacity);
            const unsigned int before_end = sound->config.capacity - begin;
            const unsigned int first = given < before_end ? given : before_end;
            const unsigned char *ring = sound->config.ring;

            for (c = 0; c < channels; c++) target[c] = atomic_load_explicit(&sound->volume[c], memory_order_relaxed) *
                            atomic_load_explicit(&game_volume, memory_order_relaxed);
            if (!sound->begun) memcpy(sound->gain, target, sizeof(target[0]) * channels);
            sound->begun = 1;
            convert(sound, out, ring + (size_t)begin * sound->in_frame, first, target);
            if (given > first) convert(sound, out + (size_t)first * out_frame, ring, given - first, target);

            for (c = 0; c < channels; c++)
            {
                const unsigned int at = (given - 1) * channels + c;

                sound->last[c] = sound->format == AAUDIO_FORMAT_PCM_FLOAT ? ((float *)data)[at]
                                                                          : ((int16_t *)data)[at] * (1.0f / 32768.0f);
            }
            sound->tail = FADE;
            atomic_store_explicit(&sound->played, played + given, memory_order_release);
        }
        if (given < frames && sound->begun)
        {
            /* Whoever is late should not wait for its turn as well. */
            wake = !sound->dry;
            sound->dry = 1;
            sound->silent += frames - given;
        }
    }
    else if (sound->begun && !sound->dry)
    {
        /* A pause, not a gap. */
        sound->dry = 1;
        sound->silent = sound->config.rate;
    }

    for (i = given; i < frames && sound->tail; i++)
    {
        const float fade = (float)--sound->tail / FADE;

        for (c = 0; c < channels; c++) put(sound, out, i * channels + c, sound->last[c] * fade);
    }
    if (i < frames) memset(out + (size_t)i * out_frame, 0, (size_t)(frames - i) * out_frame);

    sound->since_wake += given;
    if (sound->since_wake >= sound->config.period || wake)
    {
        sound->since_wake %= sound->config.period;
        ring_bell(sound);
    }
    atomic_store(&sound->inside, 0);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

/* One sample for the program, from between -1 and 1. */
static inline void keep(void *to, enum sound_format format, unsigned int i, float value)
{
    unsigned char *at;
    int32_t wide;

    if (format == SOUND_F32)
    {
        ((float *)to)[i] = value;
        return;
    }
    if (format == SOUND_S16)
    {
        ((int16_t *)to)[i] = whole(value);
        return;
    }
    wide = value >= 1.0f ? INT32_MAX : value <= -1.0f ? INT32_MIN : (int32_t)(value * 2147483648.0f);
    if (format == SOUND_S32) ((int32_t *)to)[i] = wide;
    else if (format == SOUND_U8) ((unsigned char *)to)[i] = (unsigned char)((wide >> 24) + 128);
    else
    {
        at = (unsigned char *)to + i * 3;
        at[0] = (uint32_t)wide >> 8;
        at[1] = (uint32_t)wide >> 16;
        at[2] = (uint32_t)wide >> 24;
    }
}

/* Android has frames from the microphone, one channel of them. Its thread again. */
static aaudio_data_callback_result_t take(AAudioStream *stream, void *user, void *data, int32_t given)
{
    struct sound *sound = user;
    const unsigned int channels = sound->config.channels, capacity = sound->config.capacity;
    const uint64_t written = atomic_load_explicit(&sound->written, memory_order_relaxed);
    const unsigned int room = capacity - (unsigned int)(written - atomic_load_explicit(&sound->played, memory_order_acquire));
    const unsigned int heard = given > 0 ? given : 0, frames = heard < room ? heard : room;
    const float *from = data;
    const float gain = atomic_load_explicit(&microphone_gain, memory_order_relaxed);
    float volume[SOUND_CHANNELS];
    unsigned int i, c;

    (void)stream;
    for (c = 0; c < channels; c++) volume[c] = gain * atomic_load_explicit(&sound->volume[c], memory_order_relaxed);
    for (i = 0; i < frames; i++)
    {
        const unsigned int at = (unsigned int)((written + i) % capacity) * channels;

        for (c = 0; c < channels; c++)
        {
            float value = from[i] * volume[c];

            /* Made louder, it must not leave the range that a program is ready for. */
            if (gain > 1.0f) value = value > 1.0f ? 1.0f : value < -1.0f ? -1.0f : value;
            keep((void *)sound->config.ring, sound->config.format, at + c, value);
        }
    }
    atomic_store_explicit(&sound->written, written + frames, memory_order_release);
    if (frames < heard) atomic_store(&sound->overran, 1);

    sound->since_wake += frames;
    if (sound->since_wake >= sound->config.period)
    {
        sound->since_wake %= sound->config.period;
        ring_bell(sound);
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void lost(AAudioStream *stream, void *user, aaudio_result_t error)
{
    struct sound *sound = user;

    (void)stream;
    (void)error;
    /* The stream must not be closed from here. */
    atomic_store(&sound->lost, 1);
    ring_bell(sound);
}

static AAudioStreamBuilder *builder(aaudio_direction_t direction)
{
    AAudioStreamBuilder *builder = NULL;

    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return NULL;
    AAudioStreamBuilder_setDirection(builder, direction);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
    return builder;
}

/* What a stream that way runs at by itself, or 0 where none can be opened. */
static unsigned int ask(aaudio_direction_t direction)
{
    AAudioStreamBuilder *asking = builder(direction);
    AAudioStream *stream = NULL;
    unsigned int found = 0;

    if (!asking) return 0;
    if (AAudioStreamBuilder_openStream(asking, &stream) == AAUDIO_OK)
    {
        const int32_t rate = AAudioStream_getSampleRate(stream);

        found = rate >= 8000 && rate <= 192000 ? (unsigned int)rate : 48000;
        AAudioStream_close(stream);
    }
    AAudioStreamBuilder_delete(asking);
    return found;
}

static unsigned int phone_rate = 48000, microphone_rate;

static void ask_rate(void)
{
    const unsigned int rate = ask(AAUDIO_DIRECTION_OUTPUT);

    if (rate) phone_rate = rate;
}

static void ask_microphone(void)
{
    microphone_rate = ask(AAUDIO_DIRECTION_INPUT);
}

unsigned int sound_rate(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;

    pthread_once(&once, ask_rate);
    return phone_rate;
}

unsigned int sound_microphone(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;

    pthread_once(&once, ask_microphone);
    return microphone_rate;
}

/* With the lock of the device. */
static void set_steps(struct sound *sound, int32_t steps)
{
    if (steps * sound->step > sound->most) steps = sound->most / sound->step;
    if (steps < LEAST_STEPS) steps = LEAST_STEPS;
    if (AAudioStream_setBufferSizeInFrames(sound->stream, steps * sound->step) > 0) sound->steps = steps;
}

/* With the lock of the device. Android resamples where the program wants another rate. */
static int open_microphone(struct sound *sound)
{
    AAudioStreamBuilder *opening = builder(AAUDIO_DIRECTION_INPUT);
    AAudioStream *stream = NULL;
    aaudio_result_t result;

    if (!opening) return 0;
    follow_volume();
    if (atomic_load(&microphone_clean)) AAudioStreamBuilder_setInputPreset(opening, AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION);
    AAudioStreamBuilder_setPerformanceMode(opening, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSampleRate(opening, sound->config.rate);
    AAudioStreamBuilder_setChannelCount(opening, 1);
    AAudioStreamBuilder_setFormat(opening, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setDataCallback(opening, take, sound);
    AAudioStreamBuilder_setErrorCallback(opening, lost, sound);
    result = AAudioStreamBuilder_openStream(opening, &stream);
    AAudioStreamBuilder_delete(opening);
    if (result != AAUDIO_OK) return 0;
    if (AAudioStream_getFormat(stream) != AAUDIO_FORMAT_PCM_FLOAT || AAudioStream_getChannelCount(stream) != 1 ||
        AAudioStream_getSampleRate(stream) != (int32_t)sound->config.rate)
    {
        AAudioStream_close(stream);
        return 0;
    }
    sound->stream = stream;
    return 1;
}

/* With the lock of the device. */
static int open_stream(struct sound *sound)
{
    AAudioStreamBuilder *opening;
    AAudioStream *stream = NULL;
    aaudio_result_t result;

    if (sound->config.record) return open_microphone(sound);
    if (!(opening = builder(AAUDIO_DIRECTION_OUTPUT))) return 0;
    AAudioStreamBuilder_setPerformanceMode(opening, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSampleRate(opening, sound->config.rate);
    AAudioStreamBuilder_setChannelCount(opening, sound->config.channels);
    AAudioStreamBuilder_setFormat(opening, sound->format);
    /* Room to grow into, a twentieth of a second. By itself it may be as little as two steps. */
    AAudioStreamBuilder_setBufferCapacityInFrames(opening, sound->config.rate / 20);
    AAudioStreamBuilder_setDataCallback(opening, give, sound);
    AAudioStreamBuilder_setErrorCallback(opening, lost, sound);
    result = AAudioStreamBuilder_openStream(opening, &stream);
    AAudioStreamBuilder_delete(opening);
    if (result != AAUDIO_OK) return 0;
    if (AAudioStream_getFormat(stream) != sound->format ||
        AAudioStream_getChannelCount(stream) != (int32_t)sound->config.channels)
    {
        AAudioStream_close(stream);
        return 0;
    }
    sound->stream = stream;
    sound->step = AAudioStream_getFramesPerBurst(stream);
    if (sound->step <= 0) sound->step = 192;
    sound->most = AAudioStream_getBufferCapacityInFrames(stream);
    if (sound->most < LEAST_STEPS * sound->step) sound->most = LEAST_STEPS * sound->step;
    sound->dry_before = AAudioStream_getXRunCount(stream);
    sound->quiet_since = now();
    set_steps(sound, sound->steps);
    return 1;
}

/* With the lock of the device. */
static void close_stream(struct sound *sound)
{
    if (!sound->stream) return;
    AAudioStream_requestStop(sound->stream);
    /* Returns once Android's thread is out of give(). */
    AAudioStream_close(sound->stream);
    sound->stream = NULL;
}

/* With the lock of the device. */
static void reopen_stream(struct sound *sound)
{
    if (now() < sound->reopen_at) return;
    close_stream(sound);
    /* After closing, or the old stream could still say that it is lost. */
    atomic_store(&sound->lost, 0);
    if (open_stream(sound) &&
        (!atomic_load(&sound->playing) || AAudioStream_requestStart(sound->stream) == AAUDIO_OK))
        return;
    atomic_store(&sound->lost, 1);
    sound->reopen_at = now() + SECOND / 5;
}

/* Whether the phone's buffer has too little or too much in reserve. With the lock of the device. */
static void look_at_buffer(struct sound *sound, int64_t time)
{
    const int32_t dry = AAudioStream_getXRunCount(sound->stream);

    if (dry > sound->dry_before)
    {
        sound->dry_before = dry;
        /* One hold-up shows as several, and one more step has to get a chance first. */
        if (time >= sound->grow_at)
        {
            /* Whoever took it away too early waits for longer the next time. */
            if (sound->shrunk_at && time - sound->shrunk_at < 10 * SECOND)
                sound->patience = sound->patience > 300 * SECOND ? 600 * SECOND : sound->patience * 2;
            set_steps(sound, sound->steps + 1);
            sound->grow_at = time + SECOND / 2;
        }
    }
    else if (time - sound->quiet_since < sound->patience)
        return;
    /* One step less, and there would still have been one left at the worst moment. */
    else if (sound->steps > LEAST_STEPS && atomic_load(&sound->lowest) != INT_MAX &&
             atomic_load(&sound->lowest) >= 2 * sound->step)
    {
        set_steps(sound, sound->steps - 1);
        sound->shrunk_at = time;
    }
    sound->quiet_since = time;
    atomic_store(&sound->lowest, INT_MAX);
}

/* Whether the program is late often enough that its ring needs a reserve. */
static void look_at_ring(struct sound *sound, int64_t time)
{
    const unsigned int gaps = atomic_load(&sound->gaps), period = sound->config.period;
    unsigned int reserve = atomic_load(&sound->reserve);

    if (gaps != sound->gaps_before)
    {
        sound->gaps_before = gaps;
        reserve += period;
        if (reserve > sound->config.capacity / 2) reserve = sound->config.capacity / 2;
    }
    else if (reserve && time - sound->reserve_since >= 30 * SECOND)
        reserve -= reserve < period ? reserve : period;
    else
        return;
    sound->reserve_since = time;
    atomic_store(&sound->reserve, reserve);
}

struct sound *sound_open(const struct sound_config *config)
{
    static const unsigned char size[] = { 2, 4, 1, 3, 4 };
    struct sound *sound = calloc(1, sizeof(*sound));
    pthread_mutexattr_t kind;
    unsigned int c;

    if (!sound) return NULL;
    sound->config = *config;
    sound->in_frame = config->channels * size[config->format];
    sound->format = config->format == SOUND_S16 || config->format == SOUND_U8 ? AAUDIO_FORMAT_PCM_I16
                                                                              : AAUDIO_FORMAT_PCM_FLOAT;
    sound->steps = FIRST_STEPS;
    sound->patience = 20 * SECOND;
    atomic_init(&sound->lowest, INT_MAX);
    for (c = 0; c < SOUND_CHANNELS; c++) atomic_init(&sound->volume[c], 1.0f);
    pthread_mutexattr_init(&kind);
    pthread_mutexattr_setprotocol(&kind, PTHREAD_PRIO_INHERIT);
    pthread_mutex_init(&sound->device, &kind);
    pthread_mutexattr_destroy(&kind);
    sound->wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    /* The microphone is opened only once the program records, but whether it can be as asked for is
     * found out now: a program that was told so would wait for what never comes. */
    if (sound->wake >= 0 && open_stream(sound))
    {
        if (config->record) close_stream(sound);
        return sound;
    }
    if (sound->wake >= 0) close(sound->wake);
    pthread_mutex_destroy(&sound->device);
    free(sound);
    return NULL;
}

void sound_close(struct sound *sound)
{
    atomic_store(&sound->playing, 0);
    pthread_mutex_lock(&sound->device);
    close_stream(sound);
    pthread_mutex_unlock(&sound->device);
    pthread_mutex_destroy(&sound->device);
    close(sound->wake);
    free(sound);
}

void sound_start(struct sound *sound)
{
    pthread_mutex_lock(&sound->device);
    atomic_store(&sound->playing, 1);
    sound->quiet_since = now();
    atomic_store(&sound->lowest, INT_MAX);
    if (!sound->stream || atomic_load(&sound->lost) || AAudioStream_requestStart(sound->stream) != AAUDIO_OK)
    {
        sound->reopen_at = 0;
        reopen_stream(sound);
    }
    pthread_mutex_unlock(&sound->device);
}

void sound_stop(struct sound *sound)
{
    pthread_mutex_lock(&sound->device);
    atomic_store(&sound->playing, 0);
    if (sound->config.record)
    {
        close_stream(sound);
        atomic_store(&sound->lost, 0);
    }
    else if (sound->stream && !atomic_load(&sound->lost)) AAudioStream_requestPause(sound->stream);
    pthread_mutex_unlock(&sound->device);
}

void sound_reset(struct sound *sound)
{
    pthread_mutex_lock(&sound->device);
    /* Android's thread may still be where it saw that it plays. It is quick. */
    while (atomic_load(&sound->inside)) sched_yield();
    atomic_store(&sound->played, 0);
    atomic_store(&sound->written, 0);
    atomic_store(&sound->forget, 1);
    if (sound->stream && !atomic_load(&sound->lost))
    {
        aaudio_stream_state_t state = AAudioStream_getState(sound->stream);

        /* What is still in the phone's buffer can only be thrown away once it stands still. */
        if (state == AAUDIO_STREAM_STATE_PAUSING)
            AAudioStream_waitForStateChange(sound->stream, state, &state, SECOND / 20);
        AAudioStream_requestFlush(sound->stream);
    }
    pthread_mutex_unlock(&sound->device);
}

void sound_wrote(struct sound *sound, unsigned int frames)
{
    follow_volume();
    atomic_fetch_add_explicit(&sound->written, frames, memory_order_release);
}

unsigned int sound_held(struct sound *sound)
{
    /* In this order, or more could seem to be played than was written. */
    const uint64_t played = atomic_load_explicit(&sound->played, memory_order_acquire);

    /* When recording, what was written is read next. */
    return (unsigned int)(atomic_load_explicit(&sound->written, memory_order_acquire) - played);
}

void sound_read(struct sound *sound, unsigned int frames)
{
    follow_volume();
    atomic_fetch_add_explicit(&sound->played, frames, memory_order_release);
}

int sound_overran(struct sound *sound)
{
    return atomic_exchange(&sound->overran, 0);
}

uint64_t sound_played(struct sound *sound)
{
    return atomic_load_explicit(&sound->played, memory_order_acquire);
}

unsigned int sound_delay(struct sound *sound)
{
    unsigned int frames;

    pthread_mutex_lock(&sound->device);
    frames = sound->steps * sound->step;
    pthread_mutex_unlock(&sound->device);
    return frames;
}

void sound_volume(struct sound *sound, const float *volume)
{
    unsigned int c;

    for (c = 0; c < sound->config.channels; c++)
        atomic_store_explicit(&sound->volume[c], volume[c], memory_order_relaxed);
}

void sound_wait(struct sound *sound)
{
    struct pollfd bell = { .fd = sound->wake, .events = POLLIN };
    const int period = (int)((uint64_t)sound->config.period * 1000 / sound->config.rate) + 1;
    const int64_t time = now();
    uint64_t count;

    pthread_mutex_lock(&sound->device);
    if (sound->config.record)
    {
        /* Never open while it does not record. */
        if (atomic_load(&sound->playing) && (!sound->stream || atomic_load(&sound->lost))) reopen_stream(sound);
    }
    else if (atomic_load(&sound->lost)) reopen_stream(sound);
    else if (sound->stream && atomic_load(&sound->playing)) look_at_buffer(sound, time);
    pthread_mutex_unlock(&sound->device);
    if (!sound->config.record && atomic_load(&sound->playing)) look_at_ring(sound, time);

    /* Programs count on being woken also while nothing is played. */
    if (poll(&bell, 1, period < 50 ? period : 50) > 0)
        while (read(sound->wake, &count, sizeof(count)) > 0) {}
}

void sound_wake(struct sound *sound)
{
    ring_bell(sound);
}
