/* Plays MIDI messages through the synthesiser and Android's AAudio. */
#ifndef DEVIANT_MIDI_H
#define DEVIANT_MIDI_H

#include <stdint.h>

struct midi;

struct midi *midi_open(void);
void midi_close(struct midi *midi);

/* One message, packed as for midiOutShortMsg, also one that leaves out its status byte. */
void midi_send(struct midi *midi, uint32_t message);
/* A system exclusive message: the ones that put everything back are heeded. */
void midi_long(struct midi *midi, const unsigned char *data, unsigned int length);
/* As midiOutSetVolume has it: the left side in the lower word, the right one in the upper. */
void midi_set_volume(struct midi *midi, uint32_t volume);
/* Silences all that sounds and puts every channel back. */
void midi_reset(struct midi *midi);

#endif
