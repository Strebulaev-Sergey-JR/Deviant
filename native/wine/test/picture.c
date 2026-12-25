/* Tests winegstreamer/picture.c: every way against the plain sums, in all sizes, and how long it takes. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../winegstreamer/picture.h"

#define check(what) do { if (!(what)) { printf("line %d: not so: %s\n", __LINE__, #what); exit(1); } } while (0)

enum { GAP = 32, GUARD = 0xA5 };

/* A picture with room beside each line, which nobody may touch. */
static struct picture make(enum picture_format format, int width, int height, int random)
{
    struct picture p = { .format = format, .width = width, .height = height };
    const int half = (width + 1) / 2, lines = (height + 1) / 2;
    int bytes[3] = { width, 0, 0 }, count[3] = { height, 0, 0 }, i, k;

    if (format == PICTURE_NV12 || format == PICTURE_NV21) bytes[1] = half * 2, count[1] = lines;
    if (format == PICTURE_I420) bytes[1] = bytes[2] = half, count[1] = count[2] = lines;
    if (format == PICTURE_YUY2 || format == PICTURE_UYVY) bytes[0] = width * 2;
    if (format == PICTURE_BGRA || format == PICTURE_RGBA) bytes[0] = width * 4;
    for (i = 0; i < 3; i++)
    {
        if (!count[i]) continue;
        p.stride[i] = bytes[i] + GAP;
        p.plane[i] = malloc((size_t)p.stride[i] * count[i]);
        memset(p.plane[i], GUARD, (size_t)p.stride[i] * count[i]);
        for (k = 0; random && k < p.stride[i] * count[i]; k++)
            if (k % p.stride[i] < bytes[i]) p.plane[i][k] = rand();
    }
    return p;
}

static void drop(struct picture *p)
{
    int i;
    for (i = 0; i < 3; i++) free(p->plane[i]);
}

static int beside(const struct picture *p)
{
    const int per = p->format >= PICTURE_BGRA ? 4 : p->format >= PICTURE_YUY2 ? 2 : 1;
    int line, k, good = 1;

    for (line = 0; line < p->height; line++)
        for (k = p->width * per; k < p->stride[0]; k++) good &= p->plane[0][line * p->stride[0] + k] == GUARD;
    return good;
}

static void read_pixel(const struct picture *p, int x, int y, int *bright, int *u, int *v)
{
    const uint8_t *line = p->plane[0] + y * p->stride[0], *colour = p->plane[1] + (p->plane[1] ? y / 2 * p->stride[1] : 0);

    switch (p->format)
    {
    case PICTURE_NV12: *bright = line[x], *u = colour[x / 2 * 2], *v = colour[x / 2 * 2 + 1]; break;
    case PICTURE_NV21: *bright = line[x], *v = colour[x / 2 * 2], *u = colour[x / 2 * 2 + 1]; break;
    case PICTURE_I420: *bright = line[x], *u = colour[x / 2], *v = p->plane[2][y / 2 * p->stride[2] + x / 2]; break;
    case PICTURE_YUY2: *bright = line[x * 2], *u = line[x / 2 * 4 + 1], *v = line[x / 2 * 4 + 3]; break;
    case PICTURE_UYVY: *bright = line[x * 2 + 1], *u = line[x / 2 * 4], *v = line[x / 2 * 4 + 2]; break;
    default: abort();
    }
}

static int near(double exact, int value)
{
    exact = exact < 0 ? 0 : exact > 255 ? 255 : exact;
    return fabs(exact - value) <= 0.6;
}

static void one(enum picture_format from, enum picture_format to, int width, int height, double red, double blue, int all)
{
    struct picture in = make(from, width, height, 1), out = make(to, width, height, 0);
    struct picture_colours colours;
    int x, y;

    picture_colours(&colours, red, blue, all);
    check(picture_convert(&in, &out, &colours));
    check(beside(&out));
    for (y = 0; y < height; y++)
        for (x = 0; x < width; x++)
        {
            int a[3], b[3];

            read_pixel(&in, x, y, &a[0], &a[1], &a[2]);
            if (to < PICTURE_BGRA)
            {
                read_pixel(&out, x, y, &b[0], &b[1], &b[2]);
                check(!memcmp(a, b, sizeof(a)));
            }
            else
            {
                const double bright = all ? a[0] : (a[0] - 16) * 255.0 / 219, scale = all ? 1 : 255.0 / 224;
                const double cu = (a[1] - 128) * scale, cv = (a[2] - 128) * scale, green = 1 - red - blue;
                const uint8_t *is = out.plane[0] + y * out.stride[0] + x * 4;

                check(near(bright + 2 * (1 - red) * cv, is[to == PICTURE_RGBA ? 0 : 2]));
                check(near(bright - 2 * (1 - blue) * blue / green * cu - 2 * (1 - red) * red / green * cv, is[1]));
                check(near(bright + 2 * (1 - blue) * cu, is[to == PICTURE_RGBA ? 2 : 0]));
                check(is[3] == 255);
            }
        }
    drop(&in);
    drop(&out);
}

static double milliseconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int main(void)
{
    static const enum picture_format from[] = { PICTURE_NV12, PICTURE_NV21, PICTURE_I420 };
    static const char *const names[] = { "", "NV12", "NV21", "I420", "YUY2", "UYVY", "BGRA", "RGBA" };
    static const int sizes[][2] = { { 1, 1 }, { 2, 2 }, { 15, 3 }, { 16, 2 }, { 17, 5 }, { 31, 4 }, { 33, 7 }, { 64, 8 }, { 98, 11 }, { 640, 17 } };
    unsigned int i, k, to, round, tried = 0;

    for (i = 0; i < 3; i++)
        for (to = PICTURE_NV12; to <= PICTURE_RGBA; to++)
            for (k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++)
            {
                const int uneven = sizes[k][0] & 1;

                if (to == PICTURE_NV21 || (from[i] == PICTURE_NV21 && (to == PICTURE_NV12 || to == PICTURE_YUY2 || to == PICTURE_UYVY)))
                    continue;
                if (uneven && (to == PICTURE_YUY2 || to == PICTURE_UYVY)) continue;
                for (round = 0; round < 4; round++, tried++)
                    one(from[i], to, sizes[k][0], sizes[k][1], round & 1 ? 0.2126 : 0.299, round & 1 ? 0.0722 : 0.114, round / 2);
            }
    printf("%u conversions are right\n", tried);

    for (i = 0; i < 3; i += 2)
        for (to = PICTURE_NV12; to <= PICTURE_BGRA; to++)
        {
            struct picture in, out;
            struct picture_colours colours;
            double began;

            if (to == PICTURE_NV21) continue;
            in = make(from[i], 1920, 1080, 1);
            out = make(to, 1920, 1080, 1);
            picture_colours(&colours, 0.2126, 0.0722, 0);
            for (began = milliseconds(), k = 0; k < 50; k++) picture_convert(&in, &out, &colours);
            printf("1920x1080 %s to %s: %.2f ms\n", names[from[i]], names[to], (milliseconds() - began) / 50);
            drop(&in);
            drop(&out);
        }
    return 0;
}
