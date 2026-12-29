/* What sound.c does for the rest of Wine's Android sound driver. Frames are samples of all channels. */
#ifndef DEVIANT_SOUND_H
#define DEVIANT_SOUND_H

#include <stdint.h>

#define SOUND_CHANNELS 8

enum sound_format { SOUND_S16, SOUND_F32, SOUND_U8, SOUND_S24, SOUND_S32 };

struct sound_config
{
    enum sound_format format;
    unsigned int channels;
    unsigned int rate;
    unsigned int period;   /* the program is woken after so many frames were played */
    unsigned int capacity; /* of the ring */
    const void *ring;      /* the program writes into it, in its own format */
    int record;            /* the other way round: the microphone writes, the program takes */
};

struct sound;

/* What the phone plays at by itself, so that nothing has to be converted. */
unsigned int sound_rate(void);
/* What the microphone records at, or 0 where Android gives none, for example without leave. */
unsigned int sound_microphone(void);

struct sound *sound_open(const struct sound_config *config);
void sound_close(struct sound *sound);

void sound_start(struct sound *sound);
void sound_stop(struct sound *sound);
/* Forgets what was not played yet. Only while it is stopped. */
void sound_reset(struct sound *sound);

/* The program has written so many frames more, right behind the ones before. */
void sound_wrote(struct sound *sound, unsigned int frames);
unsigned int sound_held(struct sound *sound);
/* The same for the other way round: the program has taken so many of the frames that are held. */
void sound_read(struct sound *sound, unsigned int frames);
/* Whether what the microphone heard was thrown away since the last time, for lack of room. */
int sound_overran(struct sound *sound);
uint64_t sound_played(struct sound *sound);
/* How long a frame takes from the ring to the ear, in frames. */
unsigned int sound_delay(struct sound *sound);

/* One for each channel. */
void sound_volume(struct sound *sound, const float *volume);

/* Looks after the phone's side of it, then waits for a period to be played, or as long as it takes. */
void sound_wait(struct sound *sound);
/* Ends such a wait. */
void sound_wake(struct sound *sound);

#endif
