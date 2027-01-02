/*
 * A General MIDI synthesiser for games that play their music as notes.
 *
 * Windows brings one along with a few megabytes of sampled instruments, which cannot be had here.
 * This one calculates every sound: a wave whose phase a second wave pushes (frequency modulation),
 * which gives each of the sixteen families of instruments a colour of its own, and for the drums
 * noise and falling tones. It does not sound like a piano that was recorded, but the music plays,
 * in tune, in time and at the loudness the game asks for.
 *
 * Nothing here knows of Windows or of Android, so that it is tested by itself.
 */
#ifndef SYNTH_TEST
#if 0
#pragma makedep unix
#endif
#include "config.h"
#endif

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "synth.h"

#define TABLE_BITS 11
#define TABLE (1u << TABLE_BITS)
/* Pitch, pan and fading are worked out once for so many frames. */
#define BLOCK 32
#define PI 3.14159265358979323846

struct patch
{
    float ratio;   /* of the second wave to the first */
    float depth;   /* how far it pushes the phase, in turns */
    float fading;  /* seconds in which the push falls to a third, 0 for never */
    float attack;  /* seconds */
    float decay;   /* seconds in which the level falls to a third of what is above the sustain */
    float sustain; /* the level that is held, 0 for instruments that die away */
    float release; /* seconds */
    float gain;
};

static const struct patch families[16] =
{
    /* piano */        { 1.0f,   0.22f, 0.40f, 0.002f, 1.20f, 0.00f, 0.20f, 1.00f },
    /* struck metal */ { 3.5f,   0.28f, 0.20f, 0.001f, 0.90f, 0.00f, 0.40f, 0.80f },
    /* organ */        { 2.0f,   0.14f, 0.00f, 0.010f, 0.10f, 1.00f, 0.05f, 0.60f },
    /* guitar */       { 1.0f,   0.32f, 0.30f, 0.002f, 1.00f, 0.00f, 0.15f, 0.90f },
    /* bass */         { 1.0f,   0.28f, 0.22f, 0.004f, 0.80f, 0.35f, 0.08f, 1.10f },
    /* strings */      { 1.0f,   0.22f, 0.00f, 0.100f, 0.30f, 0.80f, 0.30f, 0.65f },
    /* ensemble */     { 1.002f, 0.20f, 0.00f, 0.150f, 0.40f, 0.80f, 0.40f, 0.65f },
    /* brass */        { 1.0f,   0.40f, 0.80f, 0.050f, 0.30f, 0.80f, 0.12f, 0.65f },
    /* reed */         { 2.0f,   0.22f, 0.00f, 0.030f, 0.20f, 0.85f, 0.10f, 0.60f },
    /* pipe */         { 1.0f,   0.06f, 0.00f, 0.050f, 0.20f, 0.90f, 0.10f, 0.75f },
    /* lead */         { 1.0f,   0.30f, 0.00f, 0.005f, 0.20f, 0.80f, 0.10f, 0.55f },
    /* pad */          { 2.003f, 0.14f, 0.00f, 0.300f, 0.60f, 0.80f, 0.60f, 0.55f },
    /* effects */      { 1.41f,  0.30f, 0.00f, 0.100f, 0.80f, 0.50f, 0.60f, 0.50f },
    /* plucked */      { 3.0f,   0.22f, 0.20f, 0.002f, 0.70f, 0.00f, 0.15f, 0.90f },
    /* percussive */   { 1.4f,   0.45f, 0.10f, 0.001f, 0.35f, 0.00f, 0.15f, 0.90f },
    /* noises */       { 7.13f,  1.00f, 0.00f, 0.010f, 0.60f, 0.00f, 0.20f, 0.45f },
};

/* The ocarina is the one instrument that is nearly a pure tone. */
static const struct patch pure = { 1.0f, 0.0f, 0.0f, 0.010f, 0.10f, 1.00f, 0.05f, 0.80f };

struct drum
{
    float tone;   /* in hertz, 0 for none */
    float fall;   /* where the tone ends, as a part of where it began */
    float noise;  /* 0 none, 1 all */
    float bright; /* how much of the noise's low end is taken away */
    float decay;  /* seconds */
    float gain;
};

enum stage { OFF, ATTACK, DECAY, RELEASE };

struct voice
{
    enum stage stage;
    int channel, note, held /* the key is down */, drum;
    const struct patch *patch;
    struct drum kind;
    unsigned int phase, step, mod_phase, mod_step;
    float level, velocity, depth, tone, noise_before;
    unsigned int age;
};

struct channel
{
    int program, volume, expression, pan, sustain, wheel, rpn;
    float bend, bend_range; /* the bend between -1 and 1, its range in semitones */
};

struct synth
{
    unsigned int rate, clock;
    float wave[TABLE];
    float sweep; /* of the vibrato */
    unsigned int noise;
    struct channel channels[16];
    struct voice voices[SYNTH_VOICES];
};

static void channel_reset(struct channel *c)
{
    c->expression = 127;
    c->sustain = 0;
    c->wheel = 0;
    c->bend = 0;
    c->rpn = 0x3fff;
}

static void all_reset(struct synth *s)
{
    int i;

    for (i = 0; i < SYNTH_VOICES; i++) s->voices[i].stage = OFF;
    for (i = 0; i < 16; i++)
    {
        channel_reset(&s->channels[i]);
        s->channels[i].program = 0;
        s->channels[i].volume = 100;
        s->channels[i].pan = 64;
        s->channels[i].bend_range = 2;
    }
}

struct synth *synth_new(unsigned int rate)
{
    struct synth *s;
    unsigned int i;

    if (!rate || !(s = calloc(1, sizeof(*s)))) return NULL;
    s->rate = rate;
    s->noise = 0x1234567;
    for (i = 0; i < TABLE; i++) s->wave[i] = (float)sin(2 * PI * i / TABLE);
    all_reset(s);
    return s;
}

void synth_free(struct synth *s)
{
    free(s);
}

unsigned int synth_active(const struct synth *s)
{
    unsigned int i, count = 0;

    for (i = 0; i < SYNTH_VOICES; i++) count += s->voices[i].stage != OFF;
    return count;
}

static struct drum drum_of(int note)
{
    struct drum d = { 440.0f * (float)pow(2, (note - 69) / 12.0), 1.0f, 0.0f, 0.0f, 0.08f, 0.5f };

    switch (note)
    {
    case 35: case 36: /* bass drum */
        d = (struct drum){ 150, 0.3f, 0.0f, 0.0f, 0.18f, 1.4f };
        break;
    case 37: case 39: /* side stick, clap */
        d = (struct drum){ 0, 1.0f, 1.0f, 0.6f, 0.07f, 0.8f };
        break;
    case 38: case 40: /* snare */
        d = (struct drum){ 190, 0.7f, 0.7f, 0.4f, 0.14f, 1.0f };
        break;
    case 42: case 44: /* closed hi-hat */
        d = (struct drum){ 0, 1.0f, 1.0f, 0.95f, 0.04f, 0.6f };
        break;
    case 46: /* open hi-hat */
        d = (struct drum){ 0, 1.0f, 1.0f, 0.95f, 0.28f, 0.5f };
        break;
    case 41: case 43: case 45: case 47: case 48: case 50: /* toms */
        d = (struct drum){ 90.0f + (note - 41) * 18.0f, 0.65f, 0.1f, 0.3f, 0.22f, 1.0f };
        break;
    case 49: case 51: case 52: case 53: case 55: case 57: case 59: /* cymbals */
        d = (struct drum){ 0, 1.0f, 1.0f, 0.85f, note == 51 || note == 53 ? 0.35f : 0.8f, 0.45f };
        break;
    default:
        break;
    }
    return d;
}

static unsigned int step_of(const struct synth *s, double hertz)
{
    double step = hertz / s->rate * 4294967296.0;

    return step < 0 ? 0 : step > 2147483647.0 ? 2147483647u : (unsigned int)step;
}

/* A free voice, or else the oldest of those that were let go, or the oldest of all. */
static struct voice *free_voice(struct synth *s)
{
    struct voice *best = NULL;
    int i, worth = -1;

    for (i = 0; i < SYNTH_VOICES; i++)
    {
        struct voice *v = &s->voices[i];
        int now;

        if (v->stage == OFF) return v;
        now = v->stage == RELEASE ? 2 : !v->held;
        if (now > worth || (now == worth && s->clock - v->age > s->clock - best->age))
        {
            best = v;
            worth = now;
        }
    }
    return best;
}

static void note_off(struct synth *s, int channel, int note)
{
    int i;

    for (i = 0; i < SYNTH_VOICES; i++)
    {
        struct voice *v = &s->voices[i];

        if (v->stage == OFF || v->channel != channel || v->note != note || !v->held) continue;
        v->held = 0;
        /* A drum rings out by itself. */
        if (!v->drum && !s->channels[channel].sustain) v->stage = RELEASE;
    }
}

static void note_on(struct synth *s, int channel, int note, int velocity)
{
    struct channel *c = &s->channels[channel];
    struct voice *v;
    int i;

    note_off(s, channel, note);
    /* A closing hi-hat ends the open one. */
    if (channel == SYNTH_DRUMS && (note == 42 || note == 44))
        for (i = 0; i < SYNTH_VOICES; i++)
            if (s->voices[i].stage != OFF && s->voices[i].drum && s->voices[i].note == 46) s->voices[i].stage = OFF;

    v = free_voice(s);
    memset(v, 0, sizeof(*v));
    v->channel = channel;
    v->note = note;
    v->held = 1;
    v->velocity = velocity / 127.0f;
    v->age = ++s->clock;
    if (channel == SYNTH_DRUMS)
    {
        v->drum = 1;
        v->kind = drum_of(note);
        v->tone = v->kind.tone;
        v->level = 1;
        v->stage = DECAY;
        return;
    }
    v->patch = c->program == 79 ? &pure : &families[c->program / 8];
    v->depth = v->patch->depth * (0.4f + 0.6f * v->velocity);
    v->stage = ATTACK;
}

static void all_off(struct synth *s, int channel, int at_once)
{
    int i;

    for (i = 0; i < SYNTH_VOICES; i++)
    {
        struct voice *v = &s->voices[i];

        if (v->stage == OFF || v->channel != channel) continue;
        v->held = 0;
        if (at_once) v->stage = OFF;
        else if (!v->drum) v->stage = RELEASE;
    }
}

static void control(struct synth *s, int channel, int which, int value)
{
    struct channel *c = &s->channels[channel];
    int i;

    switch (which)
    {
    case 1: c->wheel = value; break;
    case 6: /* the data of the registered parameter: only the range of the bend is known */
        if (c->rpn == 0) c->bend_range = (float)value;
        break;
    case 7: c->volume = value; break;
    case 10: c->pan = value; break;
    case 11: c->expression = value; break;
    case 64:
        c->sustain = value >= 64;
        if (c->sustain) break;
        for (i = 0; i < SYNTH_VOICES; i++)
        {
            struct voice *v = &s->voices[i];

            if (v->stage != OFF && v->channel == channel && !v->held && !v->drum) v->stage = RELEASE;
        }
        break;
    case 98: case 99: c->rpn = 0x3fff; break;
    case 100: c->rpn = (c->rpn & 0x3f80) | value; break;
    case 101: c->rpn = (c->rpn & 0x007f) | (value << 7); break;
    case 120: all_off(s, channel, 1); break;
    case 121: channel_reset(c); break;
    case 123: case 124: case 125: case 126: case 127: all_off(s, channel, 0); break;
    default: break;
    }
}

void synth_message(struct synth *s, uint32_t message)
{
    int status = message & 0xff, one = (message >> 8) & 0x7f, two = (message >> 16) & 0x7f;
    int channel = status & 0x0f;

    if (status == 0xff)
    {
        all_reset(s);
        return;
    }
    switch (status & 0xf0)
    {
    case 0x80: note_off(s, channel, one); break;
    case 0x90:
        if (two) note_on(s, channel, one, two);
        else note_off(s, channel, one);
        break;
    case 0xb0: control(s, channel, one, two); break;
    case 0xc0: s->channels[channel].program = one; break;
    case 0xe0: s->channels[channel].bend = ((two << 7 | one) - 8192) / 8192.0f; break;
    default: break; /* pressure, and what belongs to the system */
    }
}

/* Takes the voice on by one block and gives how loud it is at its end. */
static float envelope(struct synth *s, struct voice *v, float seconds)
{
    const struct patch *p = v->patch;

    if (v->drum)
    {
        v->level *= expf(-seconds / v->kind.decay);
        if (v->tone > v->kind.tone * v->kind.fall) v->tone *= expf(-seconds / 0.05f);
        if (v->level < 0.001f) v->stage = OFF;
        return v->level;
    }
    if (p->fading > 0) v->depth *= expf(-seconds / p->fading);
    switch (v->stage)
    {
    case ATTACK:
        v->level += seconds / p->attack;
        if (v->level >= 1)
        {
            v->level = 1;
            v->stage = DECAY;
        }
        break;
    case DECAY:
        v->level = p->sustain + (v->level - p->sustain) * expf(-seconds / p->decay);
        if (v->level < 0.001f) v->stage = OFF;
        break;
    case RELEASE:
        v->level *= expf(-4 * seconds / p->release);
        if (v->level < 0.001f) v->stage = OFF;
        break;
    case OFF:
        break;
    }
    return v->stage == OFF ? 0 : v->level;
}

static void render_voice(struct synth *s, struct voice *v, float *out, unsigned int frames)
{
    const struct channel *c = &s->channels[v->channel];
    float before = v->level, after, loud, left, right, step, level, pan;
    const float volume = c->volume / 127.0f, expression = c->expression / 127.0f;
    unsigned int i;

    after = envelope(s, v, (float)frames / s->rate);
    if (v->drum)
    {
        v->step = step_of(s, v->tone);
        loud = v->kind.gain;
    }
    else
    {
        const double bend = c->bend * c->bend_range + c->wheel / 127.0 * 0.5 * sinf(s->sweep);
        const double hertz = 440.0 * pow(2, (v->note - 69 + bend) / 12.0);

        v->step = step_of(s, hertz);
        v->mod_step = step_of(s, hertz * v->patch->ratio);
        loud = v->patch->gain;
    }
    /* Loudness as General MIDI has it: the square of each of the three. */
    loud *= v->velocity * v->velocity * volume * volume * expression * expression * 0.3f;
    pan = v->drum ? (v->note % 7 - 3) * 0.08f : (c->pan - 64) / 64.0f;
    pan = pan < -1 ? -1 : pan > 1 ? 1 : pan;
    left = loud * (float)cos((pan + 1) * PI / 4);
    right = loud * (float)sin((pan + 1) * PI / 4);
    step = (after - before) / frames;
    level = before;

    for (i = 0; i < frames; i++)
    {
        float sample;

        level += step;
        if (v->drum)
        {
            float noise, high;

            s->noise ^= s->noise << 13;
            s->noise ^= s->noise >> 17;
            s->noise ^= s->noise << 5;
            noise = (int)(s->noise & 0xffff) / 32768.0f - 1;
            high = noise - v->noise_before * v->kind.bright;
            v->noise_before = noise;
            sample = v->kind.noise * high;
            if (v->step) sample += (1 - v->kind.noise) * s->wave[v->phase >> (32 - TABLE_BITS)];
        }
        else
        {
            const float push = v->depth * s->wave[v->mod_phase >> (32 - TABLE_BITS)];

            sample = s->wave[(v->phase + (unsigned int)(long long)(push * 4294967296.0f)) >> (32 - TABLE_BITS)];
            v->mod_phase += v->mod_step;
        }
        v->phase += v->step;
        out[2 * i] += sample * level * left;
        out[2 * i + 1] += sample * level * right;
    }
}

void synth_render(struct synth *s, float *out, unsigned int frames)
{
    unsigned int i;

    memset(out, 0, frames * 2 * sizeof(*out));
    while (frames)
    {
        const unsigned int now = frames < BLOCK ? frames : BLOCK;

        s->sweep += 2 * (float)PI * 5.5f * now / s->rate;
        if (s->sweep > 2 * (float)PI) s->sweep -= 2 * (float)PI;
        for (i = 0; i < SYNTH_VOICES; i++)
            if (s->voices[i].stage != OFF) render_voice(s, &s->voices[i], out, now);
        /* Many voices together are bent into range instead of being cut off. */
        for (i = 0; i < 2 * now; i++) out[i] /= sqrtf(1 + out[i] * out[i]);
        out += 2 * now;
        frames -= now;
    }
}
