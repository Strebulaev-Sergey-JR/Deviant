/*
 * Tests the synthesiser and the way to it, wineaaudio.drv/synth.c and midi.c, without Wine and
 * without a phone. This file is the phone: it asks for the sound as Android's thread would.
 */
#include <aaudio/AAudio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "../wineaaudio.drv/midi.h"
#include "../wineaaudio.drv/synth.h"

#define RATE 48000
#define check(what) do { if (!(what)) { printf("line %d: not so: %s\n", __LINE__, #what); exit(1); } } while (0)

struct AAudioStreamBuilder
{
    AAudioStream_dataCallback give;
    AAudioStream_errorCallback lost;
    void *user;
};

struct AAudioStream
{
    struct AAudioStreamBuilder like;
};

static AAudioStream *phone;
static int opened, closed;

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder **builder)
{
    *builder = calloc(1, sizeof(**builder));
    return AAUDIO_OK;
}
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder *b, int32_t v) { (void)b, (void)v; }
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder *b, int32_t v) { (void)b, (void)v; }
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder *b, int32_t v) { (void)b, (void)v; }
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder *b, aaudio_format_t v) { (void)b, (void)v; }
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder *b, int32_t v) { (void)b, (void)v; }
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder *b, AAudioStream_dataCallback give, void *user)
{
    b->give = give;
    b->user = user;
}
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder *b, AAudioStream_errorCallback lost, void *user)
{
    b->lost = lost;
    b->user = user;
}
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder *b, AAudioStream **stream)
{
    phone = *stream = calloc(1, sizeof(**stream));
    phone->like = *b;
    opened++;
    return AAUDIO_OK;
}
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder *b) { free(b); return AAUDIO_OK; }
int32_t AAudioStream_getSampleRate(AAudioStream *s) { (void)s; return RATE; }
int32_t AAudioStream_getChannelCount(AAudioStream *s) { (void)s; return 2; }
aaudio_format_t AAudioStream_getFormat(AAudioStream *s) { (void)s; return AAUDIO_FORMAT_PCM_FLOAT; }
aaudio_result_t AAudioStream_requestStart(AAudioStream *s) { (void)s; return AAUDIO_OK; }
aaudio_result_t AAudioStream_close(AAudioStream *s)
{
    if (s == phone) phone = NULL;
    free(s);
    closed++;
    return AAUDIO_OK;
}

static float out[RATE * 2];

/* The loudest sample, and that none leaves the range. */
static float loudest(unsigned int frames)
{
    float most = 0;
    unsigned int i;

    for (i = 0; i < frames * 2; i++)
    {
        check(isfinite(out[i]) && out[i] >= -1 && out[i] <= 1);
        if (fabsf(out[i]) > most) most = fabsf(out[i]);
    }
    return most;
}

static uint32_t message(int status, int one, int two)
{
    return (uint32_t)(status | one << 8 | two << 16);
}

static void sounds_and_ends(struct synth *synth, int channel, int note)
{
    int second;

    synth_message(synth, message(0x90 | channel, note, 100));
    synth_render(synth, out, RATE / 4);
    check(loudest(RATE / 4) > 0.005f);
    synth_message(synth, message(0x80 | channel, note, 0));
    for (second = 0; second < 8 && synth_active(synth); second++) synth_render(synth, out, RATE);
    check(!synth_active(synth));
    synth_render(synth, out, 480);
    check(loudest(480) == 0);
}

static void synthesiser(void)
{
    struct synth *synth = synth_new(RATE);
    int i, crossings = 0;
    float quiet, loud;

    check(synth);
    synth_render(synth, out, 480);
    check(loudest(480) == 0);

    /* Every instrument and every drum is heard, and stops. */
    for (i = 0; i < 128; i++)
    {
        synth_message(synth, message(0xc0, i, 0));
        sounds_and_ends(synth, 0, 60);
    }
    for (i = 27; i <= 87; i++) sounds_and_ends(synth, SYNTH_DRUMS, i);

    /* The note is in tune: the ocarina is nearly a pure tone, and an A is 440 of them a second. */
    synth_message(synth, message(0xff, 0, 0));
    synth_message(synth, message(0xc0, 79, 0));
    synth_message(synth, message(0x90, 69, 127));
    synth_render(synth, out, RATE);
    for (i = 1; i < RATE; i++) crossings += out[2 * i - 2] < 0 && out[2 * i] >= 0;
    check(crossings >= 438 && crossings <= 442);

    /* An octave up by the bend, once the range allows it. */
    synth_message(synth, message(0xb0, 101, 0));
    synth_message(synth, message(0xb0, 100, 0));
    synth_message(synth, message(0xb0, 6, 12));
    synth_message(synth, message(0xe0, 127, 127));
    synth_render(synth, out, RATE);
    for (i = 1, crossings = 0; i < RATE; i++) crossings += out[2 * i - 2] < 0 && out[2 * i] >= 0;
    check(crossings >= 874 && crossings <= 884);

    /* The channel's volume counts, and its pan. */
    synth_message(synth, message(0xe0, 0, 64));
    synth_message(synth, message(0xb0, 7, 127));
    synth_render(synth, out, 4800);
    loud = loudest(4800);
    synth_message(synth, message(0xb0, 7, 40));
    synth_render(synth, out, 480);
    synth_render(synth, out, 4800);
    quiet = loudest(4800);
    check(quiet < loud / 4);
    synth_message(synth, message(0xb0, 10, 0));
    synth_render(synth, out, 4800);
    for (i = 960; i < 4800; i++) check(fabsf(out[2 * i + 1]) < 0.001f);

    /* The pedal holds a note that was let go. */
    synth_message(synth, message(0xff, 0, 0));
    synth_message(synth, message(0xc0, 19, 0));
    synth_message(synth, message(0xb0, 64, 127));
    synth_message(synth, message(0x90, 60, 100));
    synth_message(synth, message(0x80, 60, 0));
    synth_render(synth, out, RATE);
    check(synth_active(synth) == 1);
    synth_message(synth, message(0xb0, 64, 0));
    synth_render(synth, out, RATE);
    check(!synth_active(synth));

    /* More notes than there are voices, all at once. */
    for (i = 0; i < 400; i++) synth_message(synth, message(0x90 | i % 16, 20 + i % 90, 127));
    check(synth_active(synth) == SYNTH_VOICES);
    synth_render(synth, out, RATE / 2);
    check(loudest(RATE / 2) > 0.3f);
    for (i = 0; i < 16; i++) synth_message(synth, message(0xb0 | i, 120, 0));
    check(!synth_active(synth));

    /* Anything at all does no harm. */
    srand(1);
    for (i = 0; i < 200000; i++)
    {
        synth_message(synth, (uint32_t)rand());
        if (!(i % 100)) synth_render(synth, out, 1 + rand() % 500);
    }
    synth_free(synth);
}

static void ask(int32_t frames)
{
    check(phone);
    check(phone->like.give(phone, phone->like.user, out, frames) == AAUDIO_CALLBACK_RESULT_CONTINUE);
}

static void way(void)
{
    static const unsigned char gm[] = { 0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7 };
    struct midi *midi = midi_open();
    int i;

    check(midi && opened == 1);
    midi_send(midi, message(0x90, 60, 100));
    ask(4800);
    check(loudest(4800) > 0.005f);

    midi_set_volume(midi, 0);
    ask(480);
    check(loudest(480) == 0);
    midi_set_volume(midi, 0xffffffffu);

    midi_long(midi, gm, sizeof(gm));
    ask(480);
    check(loudest(480) == 0);

    /* A message without its status takes the one before. */
    midi_send(midi, message(0x90, 60, 100));
    midi_send(midi, 64 | 100 << 8);
    ask(4800);
    check(loudest(4800) > 0.005f);
    midi_reset(midi);
    midi_send(midi, 64 | 100 << 8);
    ask(480);
    check(loudest(480) == 0);

    /* The headphones are pulled out: the next message opens a new stream. */
    phone->like.lost(phone, phone->like.user, -1);
    midi_send(midi, message(0x90, 60, 100));
    check(opened == 2 && closed == 1);
    ask(4800);
    check(loudest(4800) > 0.005f);

    /* More than the ring holds, while nothing is asked for. */
    for (i = 0; i < 10000; i++) midi_send(midi, message(0x90, 30 + i % 60, 1 + i % 127));
    ask(480);
    midi_close(midi);
    check(closed == 2);
}

int main(void)
{
    synthesiser();
    way();
    printf("MIDI sounds\n");
    return 0;
}
