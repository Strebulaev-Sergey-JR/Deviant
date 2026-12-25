/* The phone's own decoder of videos. */

#ifndef __DEVIANT_PHONE_CODEC_H
#define __DEVIANT_PHONE_CODEC_H

#include <stddef.h>
#include <stdint.h>

#include "picture.h"

struct phone_codec;

enum phone_answer
{
    PHONE_OK,
    PHONE_LATER,   /* it has no room, or no picture yet */
    PHONE_END,     /* all pictures of what it was given are out */
    PHONE_FAILED,  /* it will not work any more */
};

enum { PHONE_SETUP = 2, PHONE_LAST = 4 };  /* Android's own numbers */

/* NULL if the phone has none for this kind, or not for this size. */
extern struct phone_codec *phone_codec_open( const char *mime, int width, int height );
extern void phone_codec_close( struct phone_codec *codec );

/* One picture as it is in the video, or the setup, or nothing with the note that it was the last. The
 * time comes back with the picture. Waits are in microseconds. */
extern enum phone_answer phone_codec_put( struct phone_codec *codec, const void *data, size_t size, int64_t time,
                                          int flags, int64_t wait );
/* The picture is the decoder's own memory until phone_codec_done(). */
extern enum phone_answer phone_codec_get( struct phone_codec *codec, struct picture *picture, int64_t *time, int64_t wait );
extern void phone_codec_done( struct phone_codec *codec );

/* Forgets all it was given. It has to get its setup anew. */
extern enum phone_answer phone_codec_flush( struct phone_codec *codec );

#endif
