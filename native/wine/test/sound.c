/*
 * Tests wineaaudio.drv/sound.c without Wine and without a phone.
 *
 * This file is the phone: it plays one step after the other in a time of its own, so an hour takes a
 * moment, and it can hold up Android's thread or the program for as long as it likes. What came out
 * of the speaker is looked at sample by sample.
 */
#include <aaudio/AAudio.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../wineaaudio.drv/sound.h"

#define RATE 48000
#define STEP 240 /* 5 ms */
#define PERIOD 480
#define CAPACITY (4 * PERIOD)
#define MOST 2400

#define check(what) do { if (!(what)) { printf("line %d: not so: %s\n", __LINE__, #what); exit(1); } } while (0)

struct AAudioStreamBuilder
{
    int32_t rate, channels, format, capacity, direction;
    AAudioStream_dataCallback give;
    AAudioStream_errorCallback lost;
    void *user;
};

struct AAudioStream
{
    struct AAudioStreamBuilder like;
    _Atomic int32_t size, dry, state;
    _Atomic int64_t written, read;
    unsigned char buffer[MOST * SOUND_CHANNELS * 4];
};

static AAudioStream *phone;
static int opened;
static int deaf; /* no leave to use the microphone */
static int64_t clock_ns;

/* What sound.c takes for the clock and for waiting: compiled in by their names. */
int test_clock_gettime(clockid_t which, struct timespec *time)
{
    (void)which;
    time->tv_sec = clock_ns / 1000000000;
    time->tv_nsec = clock_ns % 1000000000;
    return 0;
}

int test_poll(struct pollfd *what, nfds_t count, int timeout)
{
    (void)timeout;
    return poll(what, count, 0);
}

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder **builder)
{
    *builder = calloc(1, sizeof(**builder));
    (*builder)->rate = RATE;
    (*builder)->channels = 2;
    (*builder)->format = AAUDIO_FORMAT_PCM_FLOAT;
    return AAUDIO_OK;
}
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder *b, int32_t v) { b->direction = v; }
void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder *b, int32_t v) { (void)b, (void)v; }
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder *b, int32_t v) { (void)b, (void)v; }
void AAudioStreamBuilder_setInputPreset(AAudioStreamBuilder *b, int32_t v) { (void)b, (void)v; }
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder *b, int32_t v) { (void)b, (void)v; }
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder *b, int32_t v) { b->rate = v; }
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder *b, int32_t v) { b->channels = v; }
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder *b, aaudio_format_t v) { b->format = v; }
void AAudioStreamBuilder_setBufferCapacityInFrames(AAudioStreamBuilder *b, int32_t v) { b->capacity = v; }
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder *b, AAudioStream_dataCallback v, void *u)
{
    b->give = v;
    b->user = u;
}
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder *b, AAudioStream_errorCallback v, void *u)
{
    b->lost = v;
    b->user = u;
}
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder *builder, AAudioStream **stream)
{
    if (deaf && builder->direction == AAUDIO_DIRECTION_INPUT) return -1;
    phone = calloc(1, sizeof(*phone));
    phone->like = *builder;
    if (!phone->like.capacity || phone->like.capacity > MOST) phone->like.capacity = MOST;
    phone->size = phone->like.capacity;
    opened++;
    *stream = phone;
    return AAUDIO_OK;
}
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder *builder) { free(builder); return AAUDIO_OK; }

int32_t AAudioStream_getSampleRate(AAudioStream *s) { return s->like.rate; }
int32_t AAudioStream_getChannelCount(AAudioStream *s) { return s->like.channels; }
aaudio_format_t AAudioStream_getFormat(AAudioStream *s) { return s->like.format; }
int32_t AAudioStream_getFramesPerBurst(AAudioStream *s) { (void)s; return STEP; }
int32_t AAudioStream_getBufferCapacityInFrames(AAudioStream *s) { return s->like.capacity; }
aaudio_result_t AAudioStream_setBufferSizeInFrames(AAudioStream *s, int32_t v) { return s->size = v; }
int32_t AAudioStream_getXRunCount(AAudioStream *s) { return s->dry; }
int64_t AAudioStream_getFramesWritten(AAudioStream *s) { return s->written; }
int64_t AAudioStream_getFramesRead(AAudioStream *s) { return s->read; }
aaudio_stream_state_t AAudioStream_getState(AAudioStream *s) { return s->state; }
aaudio_result_t AAudioStream_waitForStateChange(AAudioStream *s, aaudio_stream_state_t from, aaudio_stream_state_t *to,
                                                int64_t timeout)
{
    (void)from, (void)timeout;
    *to = s->state = AAUDIO_STREAM_STATE_PAUSED;
    return AAUDIO_OK;
}
aaudio_result_t AAudioStream_requestStart(AAudioStream *s) { s->state = 1; return AAUDIO_OK; }
aaudio_result_t AAudioStream_requestPause(AAudioStream *s) { s->state = AAUDIO_STREAM_STATE_PAUSING; return AAUDIO_OK; }
aaudio_result_t AAudioStream_requestFlush(AAudioStream *s) { s->written = (int64_t)s->read; return AAUDIO_OK; }
aaudio_result_t AAudioStream_requestStop(AAudioStream *s) { s->state = 0; return AAUDIO_OK; }
aaudio_result_t AAudioStream_close(AAudioStream *s) { if (s == phone) phone = NULL; free(s); return AAUDIO_OK; }

/* The speaker. */
static float heard[STEP * SOUND_CHANNELS];

/* Android's thread fills the buffer up as far as it is allowed to. */
static void android(void)
{
    const int sample = phone->like.format == AAUDIO_FORMAT_PCM_FLOAT ? 4 : 2, frame = phone->like.channels * sample;

    while (phone->state == 1 && phone->written - phone->read + STEP <= phone->size)
    {
        const int at = (int)(phone->written % (MOST / STEP * STEP));

        phone->like.give(phone, phone->like.user, phone->buffer + at * frame, STEP);
        phone->written += STEP;
    }
}

/* Plays one step. */
static void speaker(void)
{
    const int count = STEP * phone->like.channels, at = (int)(phone->read % (MOST / STEP * STEP)) * phone->like.channels;
    int i;

    clock_ns += STEP * 1000000000ll / RATE;
    memset(heard, 0, sizeof(heard));
    if (phone->state != 1) return;
    if (phone->written - phone->read < STEP)
    {
        phone->dry++;
        return;
    }
    for (i = 0; i < count; i++)
        heard[i] = phone->like.format == AAUDIO_FORMAT_PCM_FLOAT ? ((float *)phone->buffer)[at + i]
                                                                 : ((int16_t *)phone->buffer)[at + i] / 32768.0f;
    phone->read += STEP;
}

/* The program: fills the ring with a slow wave, up to `level` frames, whenever it is woken. */
static float ring[CAPACITY * 2];
static uint64_t wrote;

static float wave(uint64_t frame)
{
    static float one[4800];
    int i;

    if (one[0] == 0.0f)
        for (i = 4799; i >= 0; i--) one[i] = 0.5f * sinf((float)i * (2.0f * (float)M_PI / 4800.0f)) + 0.25f;
    return one[frame % 4800];
}

static void program(struct sound *sound, unsigned int level)
{
    unsigned int held = sound_held(sound), i;

    if (held >= level) return;
    for (i = 0; i < level - held; i++, wrote++)
        ring[wrote % CAPACITY * 2] = ring[wrote % CAPACITY * 2 + 1] = wave(wrote);
    sound_wrote(sound, level - held);
}

static struct sound *begin(void)
{
    const struct sound_config config = { SOUND_F32, 2, RATE, PERIOD, CAPACITY, ring, 0 };
    struct sound *sound = sound_open(&config);

    check(sound);
    wrote = 0;
    program(sound, CAPACITY);
    sound_start(sound);
    return sound;
}

/* Runs for some steps. What is late is so for the given number of steps, once in `every`. */
struct run { int steps, every, android_late, program_late; unsigned int level; };
struct seen { int dry, silent; float jump; };

static struct seen run(struct sound *sound, struct run how)
{
    static float before;
    struct seen seen = { 0 };
    const int dry = phone->dry;
    int i, j, late = 0, program_late = 0;

    for (i = 0; i < how.steps; i++)
    {
        if (how.every && i % how.every == how.every - 1)
        {
            late = how.android_late;
            program_late = how.program_late;
        }
        speaker();
        for (j = 0; j < STEP; j++)
        {
            if (fabsf(heard[j * 2] - before) > seen.jump) seen.jump = fabsf(heard[j * 2] - before);
            before = heard[j * 2];
            seen.silent += heard[j * 2] == 0.0f;
        }
        if (late) late--;
        else android();
        sound_wait(sound);
        if (program_late) program_late--;
        else program(sound, how.level);
    }
    seen.dry = phone->dry - dry;
    return seen;
}

static void quiet_phone(void)
{
    struct sound *sound = begin();
    struct seen seen;
    int i, j;

    for (i = 0; i < 2000; i++)
    {
        android();
        speaker();
        for (j = 0; j < STEP; j++)
            check(heard[j * 2] == wave((uint64_t)i * STEP + j) && heard[j * 2 + 1] == heard[j * 2]);
        sound_wait(sound);
        program(sound, CAPACITY);
    }
    check(sound_played(sound) + sound_held(sound) == wrote);
    check(sound_delay(sound) == 3 * STEP);
    seen = run(sound, (struct run){ .steps = 20000, .level = CAPACITY });
    printf("quiet phone: %d ms from the ring to the ear, dry %d times\n", sound_delay(sound) * 1000 / RATE, seen.dry);
    check(sound_delay(sound) == 2 * STEP && !seen.dry);
    sound_close(sound);
}

/* Android's thread comes 20 ms late twice a second. */
static void busy_phone(void)
{
    struct sound *sound = begin();
    struct seen first = run(sound, (struct run){ .steps = 2000, .every = 100, .android_late = 4, .level = CAPACITY });
    struct seen then = run(sound, (struct run){ .steps = 40000, .every = 100, .android_late = 4, .level = CAPACITY });

    printf("busy phone: dry %d times in the first 10 s, %d in the next 200 s, %d ms\n", first.dry, then.dry,
           sound_delay(sound) * 1000 / RATE);
    check(first.dry > 0 && first.dry <= 4 && then.dry == 0);
    /* And when it is quiet again, the delay goes back to what it was. */
    run(sound, (struct run){ .steps = 40000, .level = CAPACITY });
    check(sound_delay(sound) == 2 * STEP);
    sound_close(sound);
}

/* The program writes no more than it has to, and comes 15 ms late now and then. */
static void late_program(void)
{
    struct sound *sound = begin();
    struct seen first, then;

    run(sound, (struct run){ .steps = 100, .level = PERIOD });
    first = run(sound, (struct run){ .steps = 1000, .every = 100, .program_late = 3, .level = PERIOD });
    printf("late program: %d frames silent, the largest jump is %.3f\n", first.silent, first.jump);
    check(first.silent > 0 && first.jump < 0.05f);
    /* Everything it wrote is still played, in the order it was written. */
    check(sound_played(sound) + sound_held(sound) == wrote);
    then = run(sound, (struct run){ .steps = 20000, .every = 100, .program_late = 3, .level = CAPACITY });
    check(then.silent < 100 && then.jump < 0.05f);
    sound_close(sound);
}

/* A program that writes a period for each period played, whatever is in the ring. */
static void steady_program(void)
{
    struct sound *sound = begin();
    unsigned int due = 0, silent[2] = { 0 }, late = 0;
    int i, j, half;

    run(sound, (struct run){ .steps = 100, .level = PERIOD });
    for (half = 0; half < 2; half++)
        for (i = 0; i < 4000; i++)
        {
            speaker();
            for (j = 0; j < STEP; j++) silent[half] += heard[j * 2] == 0.0f;
            android();
            sound_wait(sound);
            due += STEP;
            if (i % 200 == 199) late = 5;
            if (late && late--) continue;
            for (; due >= PERIOD && sound_held(sound) + PERIOD <= CAPACITY; due -= PERIOD)
                program(sound, sound_held(sound) + PERIOD);
        }
    printf("steady program: %u frames silent in the first 20 s, %u in the next\n", silent[0], silent[1]);
    check(silent[0] > 0 && silent[1] < 200);
    sound_close(sound);
}

static void formats(void)
{
    static const unsigned char u8[] = { 0, 128, 255, 64 };
    static const int16_t s16[] = { -32768, 0, 32767, 1234 };
    static const unsigned char s24[] = { 0, 0, 0x80, 0, 0, 0, 0xff, 0xff, 0x7f, 0, 0, 0x40 };
    static const int32_t s32[] = { INT32_MIN, 0, INT32_MAX, 1 << 30 };
    static const struct { enum sound_format format; const void *data; float is[4]; } kinds[] = {
        { SOUND_U8, u8, { -1.0f, 0.0f, 127.0f / 128.0f, -0.5f } },
        { SOUND_S16, s16, { -1.0f, 0.0f, 32767.0f / 32768.0f, 1234.0f / 32768.0f } },
        { SOUND_S24, s24, { -1.0f, 0.0f, 1.0f, 0.5f } },
        { SOUND_S32, s32, { -1.0f, 0.0f, 1.0f, 0.5f } },
    };
    unsigned int i, j;

    for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
    {
        const struct sound_config config = { kinds[i].format, 4, RATE, PERIOD, 1, kinds[i].data, 0 };
        struct sound *sound = sound_open(&config);

        check(sound);
        sound_wrote(sound, 1);
        sound_start(sound);
        android();
        speaker();
        for (j = 0; j < 4; j++) check(fabsf(heard[j] - kinds[i].is[j]) < 0.0001f);
        /* It ends in a fade, not in a jump. */
        for (j = 4; j < STEP * 4; j++) check(fabsf(heard[j] - heard[j - 4]) < 0.05f);
        check(heard[STEP * 4 - 1] == 0.0f);
        sound_close(sound);
    }
}

static void volume(void)
{
    struct sound *sound = begin();
    const float half[] = { 0.5f, 0.0f };
    struct seen seen;

    run(sound, (struct run){ .steps = 100, .level = CAPACITY });
    sound_volume(sound, half);
    seen = run(sound, (struct run){ .steps = 100, .level = CAPACITY });
    check(seen.jump < 0.05f);
    check(heard[0] != 0.0f && fabsf(heard[1]) < 0.0001f);
    check(fabsf(heard[0]) < 0.38f);
    sound_close(sound);
}

static void stops_and_starts(void)
{
    struct sound *sound = begin();
    int before, i;

    run(sound, (struct run){ .steps = 101, .level = CAPACITY });
    sound_stop(sound);
    sound_reset(sound);
    check(!sound_held(sound) && !sound_played(sound));
    wrote = 0;
    program(sound, CAPACITY);
    sound_start(sound);
    android();
    speaker();
    for (i = 0; i < STEP; i++) check(heard[i * 2] == wave(i));

    /* The headphones are pulled out: a new stream goes on where the old one was. */
    before = opened;
    phone->like.lost(phone, phone->like.user, -899);
    sound_wait(sound);
    check(opened == before + 1 && phone->state == 1);
    android();
    speaker();
    check(heard[0] != 0.0f);
    sound_close(sound);
}

/* With threads that really run at the same time, for the checker of races. */
static atomic_int over;

static void *phone_thread(void *result)
{
    uint64_t *count = result;
    float highest = 0.0f;
    int j;

    while (!over)
    {
        android();
        while (phone->written - phone->read >= STEP)
        {
            const float *from = (float *)phone->buffer + phone->read % (MOST / STEP * STEP) * 2;

            /* What is faded is no whole number, or a smaller one than those before it. */
            for (j = 0; j < STEP; j++)
                if (from[j * 2] > highest && from[j * 2] == floorf(from[j * 2])) highest = from[j * 2], ++*count;
            phone->read += STEP;
        }
    }
    return NULL;
}

static void races(void)
{
    const struct sound_config config = { SOUND_F32, 2, RATE, PERIOD, CAPACITY, ring, 0 };
    struct sound *sound = sound_open(&config);
    uint64_t count = 0, played = 0;
    pthread_t thread;

    sound_start(sound);
    pthread_create(&thread, NULL, phone_thread, &played);
    while (count < 3000000)
    {
        const unsigned int room = CAPACITY - sound_held(sound);
        unsigned int i;

        for (i = 0; i < room; i++, count++)
            ring[count % CAPACITY * 2] = ring[count % CAPACITY * 2 + 1] = (float)(count + 1);
        sound_wrote(sound, room);
        sound_wait(sound);
    }
    while (sound_held(sound)) sched_yield();
    over = 1;
    pthread_join(thread, NULL);
    printf("races: %llu of %llu frames came through as they were\n", (unsigned long long)played, (unsigned long long)count);
    check(sound_played(sound) == count);
    sound_close(sound);
}

/* The microphone gives a step, each frame one more than the one before. */
static float said;

static void speak(void)
{
    float step[STEP];
    int i;

    for (i = 0; i < STEP; i++) step[i] = said++ / 65536.0f;
    if (phone && phone->state == 1) phone->like.give(phone, phone->like.user, step, STEP);
}

static void microphone(void)
{
    static int16_t kept[CAPACITY * 2];
    const struct sound_config config = { SOUND_S16, 2, RATE, PERIOD, CAPACITY, kept, 1 };
    struct sound *sound;
    int before = opened, i, j, taken = 0;

    sound = sound_open(&config);
    /* It is opened once to find out whether it can be, and closed again. */
    check(sound && opened == before + 1 && !phone);
    before = opened;
    sound_start(sound);
    check(opened == before + 1 && phone->state == 1 && phone->like.channels == 1 && phone->like.direction == AAUDIO_DIRECTION_INPUT);
    /* The ring goes round many times and nothing is lost or changed. */
    said = 0.0f;
    for (i = 0; i < 100; i++)
    {
        speak();
        sound_wait(sound);
        while (sound_held(sound) >= PERIOD)
        {
            for (j = 0; j < PERIOD; j++, taken++)
            {
                const int at = (int)((sound_played(sound) + j) % CAPACITY) * 2;

                check(kept[at] == taken / 2 && kept[at + 1] == kept[at]);
            }
            sound_read(sound, PERIOD);
        }
    }
    check(taken == 100 * STEP && !sound_overran(sound));
    /* A program that takes nothing keeps the oldest, and hears that the rest is gone. */
    for (i = 0; i < 20; i++) speak();
    check(sound_held(sound) == CAPACITY && sound_overran(sound) && !sound_overran(sound));
    check(kept[(int)(sound_played(sound) % CAPACITY) * 2] == taken / 2);
    /* Stopped, it is closed, and stays so. */
    sound_stop(sound);
    sound_wait(sound);
    check(!phone && opened == before + 1);
    sound_reset(sound);
    check(!sound_held(sound) && !sound_played(sound));
    /* The headphones are pulled out while it records. */
    sound_start(sound);
    phone->like.lost(phone, phone->like.user, -899);
    sound_wait(sound);
    check(opened == before + 3 && phone->state == 1);
    sound_close(sound);
    check(!phone);
}

/* The microphone and the program really at the same time, for the checker of races. */
static void *microphone_thread(void *unused)
{
    int i;

    (void)unused;
    for (i = 0; i < 20000; i++)
    {
        speak();
        if (i % 4 == 3) sched_yield();
    }
    over = 1;
    return NULL;
}

static void microphone_races(void)
{
    static float kept[CAPACITY];
    const struct sound_config config = { SOUND_F32, 1, RATE, PERIOD, CAPACITY, kept, 1 };
    struct sound *sound = sound_open(&config);
    float highest = -1.0f;
    pthread_t thread;
    int done;
    unsigned int i;

    said = 0.0f;
    over = 0;
    sound_start(sound);
    pthread_create(&thread, NULL, microphone_thread, NULL);
    do
    {
        done = over;
        while (sound_held(sound) >= STEP)
        {
            for (i = 0; i < STEP; i++)
            {
                const float value = kept[(sound_played(sound) + i) % CAPACITY];

                check(value > highest);
                highest = value;
            }
            sound_read(sound, STEP);
        }
    } while (!done);
    pthread_join(thread, NULL);
    sound_close(sound);
}

static void no_leave(void)
{
    deaf = 1;
    check(!sound_microphone());
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    check(sound_rate() == RATE);
    quiet_phone();
    busy_phone();
    late_program();
    steady_program();
    formats();
    volume();
    stops_and_starts();
    races();
    no_leave();
    deaf = 0;
    microphone();
    microphone_races();
    puts("all as it should be");
    return 0;
}
