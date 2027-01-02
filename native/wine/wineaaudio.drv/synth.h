/* A General MIDI synthesiser that needs no sampled instruments: every sound is calculated. */
#ifndef DEVIANT_SYNTH_H
#define DEVIANT_SYNTH_H

#include <stdint.h>

#define SYNTH_VOICES 64
/* The channel of the drums, counted from 0. */
#define SYNTH_DRUMS 9

struct synth;

struct synth *synth_new(unsigned int rate);
void synth_free(struct synth *synth);

/* One message as Windows packs it: the status in the lowest byte, then the two bytes of data.
 * Status 0xff puts everything back as it began. */
void synth_message(struct synth *synth, uint32_t message);

/* Writes so many frames of two channels, every sample between -1 and 1. */
void synth_render(struct synth *synth, float *out, unsigned int frames);

/* How many voices sound. */
unsigned int synth_active(const struct synth *synth);

#endif
