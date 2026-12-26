/* Pictures of a video: moves them and turns the colours of videos into those of a screen. */

#ifndef __DEVIANT_PICTURE_H
#define __DEVIANT_PICTURE_H

#include <stdint.h>

enum picture_format
{
    PICTURE_NONE,
    /* Brightness for each pixel, colour for four of them together. */
    PICTURE_NV12,  /* the two colours by turns */
    PICTURE_NV21,  /* the other one first */
    PICTURE_I420,  /* each in a plane of its own, U and then V, whichever comes first in memory */
    /* Two pixels in four bytes. */
    PICTURE_YUY2,
    PICTURE_UYVY,
    /* Ready for a screen, by the order of the bytes. The last is always 255. */
    PICTURE_BGRA,
    PICTURE_RGBA,
};

struct picture
{
    enum picture_format format;
    int width, height;
    uint8_t *plane[3];
    int stride[3];      /* less than zero where the first line is the last in memory */
};

/* How brightness and colour become red, green and blue: see picture_colours(). */
struct picture_colours
{
    int16_t dark;       /* the brightness of black */
    int16_t bright, red_v, green_u, green_v, blue_u;
};

/* By the shares that red and blue have in the brightness, and by whether it uses all of 0 to 255. */
extern void picture_colours( struct picture_colours *colours, double red, double blue, int all );

/* Nothing happens and it returns 0 if there is no way from one to the other here. The sizes have to be
 * the same. The colours are only looked at where they change their kind. */
extern int picture_convert( const struct picture *from, const struct picture *to, const struct picture_colours *colours );

#endif
