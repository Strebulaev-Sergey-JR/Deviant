/*
 * Pictures of a video.
 *
 * What decodes videos gives brightness for each pixel and colour for four of them, and games want
 * that in another order or red, green and blue. GStreamer can do all of it, but works each pixel out
 * by itself where it was built without its own compiler, as it is for Android: a picture for a whole
 * screen then takes longer than a frame may. The few ways that games really take are here, sixteen
 * pixels at a time. For other processors and the ends of lines there is the same arithmetic in
 * plain C, to the last bit.
 */
#ifndef PICTURE_TEST
#if 0
#pragma makedep unix
#endif
#include "config.h"
#endif

#include <stddef.h>
#include <string.h>

#include "picture.h"

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

/*
 * Brightness is taken times 128 and colour times 256, which is as much as sixteen bits hold. Then
 * they are multiplied by these, of which the upper half is kept: that gives 32 for each step of red,
 * green and blue, so the rounding never shows.
 */
void picture_colours( struct picture_colours *colours, double red, double blue, int all )
{
    const double green = 1.0 - red - blue;
    const double y = all ? 1.0 : 255.0 / 219.0, c = all ? 1.0 : 255.0 / 224.0;

    colours->dark = all ? 0 : 16;
    colours->bright = (int16_t)(y * 32 / 128 * 32768 + 0.5);
    colours->red_v = (int16_t)(c * 2 * (1 - red) * 32 / 256 * 32768 + 0.5);
    colours->blue_u = (int16_t)(c * 2 * (1 - blue) * 32 / 256 * 32768 + 0.5);
    colours->green_u = (int16_t)(c * 2 * (1 - blue) * blue / green * 32 / 256 * 32768 + 0.5);
    colours->green_v = (int16_t)(c * 2 * (1 - red) * red / green * 32 / 256 * 32768 + 0.5);
}

/* What the processor's own instruction does: no two of the factors here are both the least number. */
static inline int times( int a, int b ) { return (2 * a * b + 32768) >> 16; }

static inline uint8_t bounded( int value )
{
    value = (value + 16) >> 5;
    return value < 0 ? 0 : value > 255 ? 255 : value;
}

/* A line in which `step` bytes lie between one colour and the next. */
static void line_to_screen( uint8_t *to, const uint8_t *y, const uint8_t *u, const uint8_t *v, int step, int width,
                            const struct picture_colours *colours, int red_first )
{
    int i = 0;

#ifdef __ARM_NEON
    const int16x8_t middle = vdupq_n_s16( 128 ), dark = vdupq_n_s16( colours->dark );
    uint8x16x4_t out;

    out.val[3] = vdupq_n_u8( 255 );
    for (; i + 16 <= width; i += 16)
    {
        const uint8x16_t bright = vld1q_u8( y + i );
        uint8x8_t blueness, redness;
        int16x8_t cu, cv, low, high;
        int16x8x2_t red, green, blue;

        if (step == 1)
        {
            blueness = vld1_u8( u + i / 2 );
            redness = vld1_u8( v + i / 2 );
        }
        else if (u < v)
        {
            const uint8x8x2_t both = vld2_u8( u + i );
            blueness = both.val[0];
            redness = both.val[1];
        }
        else
        {
            const uint8x8x2_t both = vld2_u8( v + i );
            blueness = both.val[1];
            redness = both.val[0];
        }
        cu = vshlq_n_s16( vsubq_s16( vreinterpretq_s16_u16( vmovl_u8( blueness ) ), middle ), 8 );
        cv = vshlq_n_s16( vsubq_s16( vreinterpretq_s16_u16( vmovl_u8( redness ) ), middle ), 8 );
        low = vshlq_n_s16( vsubq_s16( vreinterpretq_s16_u16( vmovl_u8( vget_low_u8( bright ) ) ), dark ), 7 );
        high = vshlq_n_s16( vsubq_s16( vreinterpretq_s16_u16( vmovl_u8( vget_high_u8( bright ) ) ), dark ), 7 );
        low = vqrdmulhq_n_s16( low, colours->bright );
        high = vqrdmulhq_n_s16( high, colours->bright );

        /* the same for each two pixels */
        red.val[0] = vqrdmulhq_n_s16( cv, colours->red_v );
        blue.val[0] = vqrdmulhq_n_s16( cu, colours->blue_u );
        green.val[0] = vaddq_s16( vqrdmulhq_n_s16( cu, colours->green_u ), vqrdmulhq_n_s16( cv, colours->green_v ) );
        red = vzipq_s16( red.val[0], red.val[0] );
        blue = vzipq_s16( blue.val[0], blue.val[0] );
        green = vzipq_s16( green.val[0], green.val[0] );

        out.val[red_first ? 0 : 2] = vcombine_u8( vqrshrun_n_s16( vaddq_s16( low, red.val[0] ), 5 ),
                                                  vqrshrun_n_s16( vaddq_s16( high, red.val[1] ), 5 ) );
        out.val[1] = vcombine_u8( vqrshrun_n_s16( vsubq_s16( low, green.val[0] ), 5 ),
                                  vqrshrun_n_s16( vsubq_s16( high, green.val[1] ), 5 ) );
        out.val[red_first ? 2 : 0] = vcombine_u8( vqrshrun_n_s16( vaddq_s16( low, blue.val[0] ), 5 ),
                                                  vqrshrun_n_s16( vaddq_s16( high, blue.val[1] ), 5 ) );
        vst4q_u8( to + i * 4, out );
    }
#endif
    for (; i < width; i++)
    {
        const int bright = times( (y[i] - colours->dark) * 128, colours->bright );
        const int cu = (u[i / 2 * step] - 128) * 256, cv = (v[i / 2 * step] - 128) * 256;

        to[i * 4 + (red_first ? 0 : 2)] = bounded( bright + times( cv, colours->red_v ) );
        to[i * 4 + 1] = bounded( bright - times( cu, colours->green_u ) - times( cv, colours->green_v ) );
        to[i * 4 + (red_first ? 2 : 0)] = bounded( bright + times( cu, colours->blue_u ) );
        to[i * 4 + 3] = 255;
    }
}

/* Two into one, by turns. */
static void weave( uint8_t *to, const uint8_t *first, const uint8_t *second, int count )
{
    int i = 0;

#ifdef __ARM_NEON
    for (; i + 16 <= count; i += 16)
    {
        const uint8x16x2_t both = { { vld1q_u8( first + i ), vld1q_u8( second + i ) } };
        vst2q_u8( to + i * 2, both );
    }
#endif
    for (; i < count; i++)
    {
        to[i * 2] = first[i];
        to[i * 2 + 1] = second[i];
    }
}

static void unweave( uint8_t *first, uint8_t *second, const uint8_t *from, int count )
{
    int i = 0;

#ifdef __ARM_NEON
    for (; i + 16 <= count; i += 16)
    {
        const uint8x16x2_t both = vld2q_u8( from + i * 2 );
        vst1q_u8( first + i, both.val[0] );
        vst1q_u8( second + i, both.val[1] );
    }
#endif
    for (; i < count; i++)
    {
        first[i] = from[i * 2];
        second[i] = from[i * 2 + 1];
    }
}

/* Brightness, blueness, brightness, redness, where the colours are in planes of their own. */
static void weave_three( uint8_t *to, const uint8_t *y, const uint8_t *u, const uint8_t *v, int width, int colour_first )
{
    int i = 0;

#ifdef __ARM_NEON
    for (; i + 32 <= width; i += 32)
    {
        const uint8x16x2_t bright = vld2q_u8( y + i );
        const uint8x16_t cu = vld1q_u8( u + i / 2 ), cv = vld1q_u8( v + i / 2 );
        uint8x16x4_t out;

        out.val[colour_first ? 1 : 0] = bright.val[0];
        out.val[colour_first ? 3 : 2] = bright.val[1];
        out.val[colour_first ? 0 : 1] = cu;
        out.val[colour_first ? 2 : 3] = cv;
        vst4q_u8( to + i * 2, out );
    }
#endif
    for (; i < width; i++)
    {
        to[i * 2 + !!colour_first] = y[i];
        to[i * 2 + !colour_first] = i & 1 ? v[i / 2] : u[i / 2];
    }
}

static void copy_plane( const struct picture *from, const struct picture *to, int plane, int bytes, int lines )
{
    int i;

    if (from->stride[plane] == to->stride[plane] && from->stride[plane] == bytes)
    {
        memcpy( to->plane[plane], from->plane[plane], (size_t)bytes * lines );
        return;
    }
    for (i = 0; i < lines; i++)
        memcpy( to->plane[plane] + (ptrdiff_t)i * to->stride[plane], from->plane[plane] + (ptrdiff_t)i * from->stride[plane], bytes );
}

int picture_convert( const struct picture *from, const struct picture *to, const struct picture_colours *colours )
{
    const int width = from->width, height = from->height, half = (width + 1) / 2, half_lines = (height + 1) / 2;
    const int woven = from->format == PICTURE_NV12 || from->format == PICTURE_NV21;
    /* where each colour begins, and how far it is to the next */
    const uint8_t *u, *v;
    int step, u_stride, v_stride, i;

    if (width != to->width || height != to->height) return 0;
    if (!woven && from->format != PICTURE_I420) return 0;
    if (woven)
    {
        u = from->plane[1] + (from->format == PICTURE_NV21);
        v = from->plane[1] + (from->format == PICTURE_NV12);
        u_stride = v_stride = from->stride[1];
        step = 2;
    }
    else
    {
        u = from->plane[1];
        v = from->plane[2];
        u_stride = from->stride[1];
        v_stride = from->stride[2];
        step = 1;
    }

    switch (to->format)
    {
    case PICTURE_NV12:
        if (from->format == PICTURE_NV21) return 0;
        copy_plane( from, to, 0, width, height );
        if (woven)
        {
            copy_plane( from, to, 1, half * 2, half_lines );
            return 1;
        }
        for (i = 0; i < half_lines; i++)
            weave( to->plane[1] + (ptrdiff_t)i * to->stride[1], u + (ptrdiff_t)i * u_stride, v + (ptrdiff_t)i * v_stride, half );
        return 1;
    case PICTURE_I420:
        copy_plane( from, to, 0, width, height );
        if (!woven)
        {
            copy_plane( from, to, 1, half, half_lines );
            copy_plane( from, to, 2, half, half_lines );
            return 1;
        }
        for (i = 0; i < half_lines; i++)
        {
            uint8_t *first = to->plane[1] + (ptrdiff_t)i * to->stride[1], *second = to->plane[2] + (ptrdiff_t)i * to->stride[2];
            unweave( from->format == PICTURE_NV12 ? first : second, from->format == PICTURE_NV12 ? second : first,
                     from->plane[1] + (ptrdiff_t)i * from->stride[1], half );
        }
        return 1;
    case PICTURE_YUY2:
    case PICTURE_UYVY:
        /* A last pixel without a neighbour has none in these either: nobody makes such videos. */
        if (width & 1 || from->format == PICTURE_NV21) return 0;
        for (i = 0; i < height; i++)
        {
            uint8_t *line = to->plane[0] + (ptrdiff_t)i * to->stride[0];
            const uint8_t *y = from->plane[0] + (ptrdiff_t)i * from->stride[0];
            const uint8_t *cu = u + (ptrdiff_t)(i / 2) * u_stride, *cv = v + (ptrdiff_t)(i / 2) * v_stride;

            if (!woven) weave_three( line, y, cu, cv, width, to->format == PICTURE_UYVY );
            else if (to->format == PICTURE_YUY2) weave( line, y, cu, width );
            else weave( line, cu, y, width );
        }
        return 1;
    case PICTURE_BGRA:
    case PICTURE_RGBA:
        for (i = 0; i < height; i++)
            line_to_screen( to->plane[0] + (ptrdiff_t)i * to->stride[0], from->plane[0] + (ptrdiff_t)i * from->stride[0],
                            u + (ptrdiff_t)(i / 2) * u_stride, v + (ptrdiff_t)(i / 2) * v_stride, step, width, colours,
                            to->format == PICTURE_RGBA );
        return 1;
    default:
        return 0;
    }
}
