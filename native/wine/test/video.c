/* Tests winegstreamer/phone_elements.c in GStreamer itself, with a phone that is made up here: it looks at
 * what it is given and gives back pictures that tell their number by their brightness. */
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <gst/video/video.h>

#include "phone_codec.h"
#include "unix_private.h"

#define check(what) do { if (!(what)) { printf("line %d: not so: %s\n", __LINE__, #what); exit(1); } } while (0)

enum { WIDTH = 318, HEIGHT = 178, STRIDE = 384, LINES = 192, SLOTS = 4, PICTURES = 60 };

struct phone_codec
{
    int64_t waiting[SLOTS];
    unsigned int count, given, shown;
    bool has_setup, last;
};

static struct
{
    bool none;            /* the phone has no decoder for this */
    int breaks;           /* after so many pictures, or -1 */
    unsigned int opened, closed;
} phone;

struct phone_codec *phone_codec_open(const char *mime, int width, int height)
{
    phone.opened++;
    check(!strcmp(mime, "video/avc") && width == WIDTH && height == HEIGHT);
    return phone.none ? NULL : calloc(1, sizeof(struct phone_codec));
}

void phone_codec_close(struct phone_codec *codec)
{
    if (codec) phone.closed++;
    free(codec);
}

static bool has_piece(const uint8_t *data, size_t size, int type)
{
    size_t i;
    for (i = 0; i + 3 < size; i++)
        if (!data[i] && !data[i + 1] && data[i + 2] == 1 && (data[i + 3] & 0x1f) == type) return true;
    return false;
}

enum phone_answer phone_codec_put(struct phone_codec *codec, const void *data, size_t size, int64_t time, int flags, int64_t wait)
{
    if (codec->count == SLOTS) return PHONE_LATER;
    if (flags & PHONE_LAST)
    {
        codec->last = true;
        return PHONE_OK;
    }
    check(size > 4 && !memcmp(data, "\0\0\0\1", 4));
    if (flags & PHONE_SETUP)
    {
        check(has_piece(data, size, 7) && has_piece(data, size, 8));
        codec->has_setup = true;
        return PHONE_OK;
    }
    check(codec->has_setup && !codec->last);
    check(has_piece(data, size, 5) || has_piece(data, size, 1));
    if (phone.breaks >= 0 && codec->given >= (unsigned int)phone.breaks) return PHONE_FAILED;
    codec->given++;
    codec->waiting[codec->count++] = time;
    return PHONE_OK;
}

enum phone_answer phone_codec_get(struct phone_codec *codec, struct picture *picture, int64_t *time, int64_t wait)
{
    static uint8_t memory[STRIDE * LINES * 3 / 2];

    /* it holds some back until it has no room, or knows that no more will come */
    if (!codec->count) return codec->last ? PHONE_END : PHONE_LATER;
    if (codec->count < SLOTS && !codec->last) return PHONE_LATER;
    /* some phones give it back a little changed */
    *time = codec->waiting[0] - !!codec->waiting[0];
    memset(memory, codec->shown++ + 20, STRIDE * LINES);
    memset(memory + STRIDE * LINES, 128, STRIDE * LINES / 2);
    memmove(codec->waiting, codec->waiting + 1, --codec->count * sizeof(codec->waiting[0]));
    *picture = (struct picture){ PICTURE_NV12, WIDTH, HEIGHT, { memory, memory + STRIDE * LINES }, { STRIDE, STRIDE } };
    return PHONE_OK;
}

void phone_codec_done(struct phone_codec *codec) {}

enum phone_answer phone_codec_flush(struct phone_codec *codec)
{
    memset(codec, 0, sizeof(*codec));
    return PHONE_OK;
}

GstElement *create_element(const char *name, const char *plugin_set)
{
    return gst_element_factory_make(name, NULL);
}

static struct
{
    unsigned int count, of_phone;
    GstClockTime last;
} seen;

static void on_picture(GstElement *sink, GstBuffer *buffer, GstPad *pad, gpointer user)
{
    GstMapInfo map;

    check(!seen.count || GST_BUFFER_PTS(buffer) > seen.last);
    seen.last = GST_BUFFER_PTS(buffer);
    check(gst_buffer_map(buffer, &map, GST_MAP_READ));
    /* the phone's are all of one brightness, and in the order in which they were given */
    if (map.data[0] == seen.count + 20 && map.data[WIDTH - 1] == map.data[0]) seen.of_phone++;
    gst_buffer_unmap(buffer, &map);
    seen.count++;
}

/* Plays a video with an element of ours in the middle and says whether it came to its end. */
static void play(const char *before, GstElement *element, const char *after)
{
    char text[1024];
    GstElement *pipeline, *from, *to, *sink;
    GstMessage *message;
    GError *error = NULL;

    memset(&seen, 0, sizeof(seen));
    snprintf(text, sizeof(text), "%s ! identity name=from  identity name=to ! %s ! fakesink name=sink signal-handoffs=true", before, after);
    pipeline = gst_parse_launch(text, &error);
    if (error) printf("%s\n", error->message);
    check(pipeline && !error && element);
    gst_bin_add(GST_BIN(pipeline), element);
    from = gst_bin_get_by_name(GST_BIN(pipeline), "from");
    to = gst_bin_get_by_name(GST_BIN(pipeline), "to");
    sink = gst_bin_get_by_name(GST_BIN(pipeline), "sink");
    check(gst_element_link(from, element) && gst_element_link(element, to));
    g_signal_connect(sink, "handoff", G_CALLBACK(on_picture), NULL);
    gst_element_set_state(pipeline, GST_STATE_PLAYING);
    message = gst_bus_timed_pop_filtered(GST_ELEMENT_BUS(pipeline), 60 * GST_SECOND, GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
    if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR)
    {
        gst_message_parse_error(message, &error, NULL);
        printf("%s\n", error->message);
    }
    check(message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS);
    gst_message_unref(message);
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(from);
    gst_object_unref(to);
    gst_object_unref(sink);
    gst_object_unref(pipeline);
}

static void decode(const char *format, bool none, int breaks)
{
    GstElementFactory *theirs = gst_element_factory_find("avdec_h264"), *ours;
    char before[512];

    check(theirs);
    ours = phone_factory(theirs);
    check(ours != theirs);
    phone.none = none;
    phone.breaks = breaks;
    phone.opened = phone.closed = 0;
    /* all of them key pictures, so that FFmpeg may take over at any of them */
    snprintf(before, sizeof(before), "videotestsrc num-buffers=%d ! video/x-raw,format=I420,width=%d,height=%d,framerate=30/1 ! "
             "x264enc key-int-max=1 bframes=0 speed-preset=ultrafast ! h264parse ! video/x-h264,stream-format=%s,alignment=au",
             PICTURES, WIDTH, HEIGHT, format);
    play(before, gst_element_factory_create(ours, NULL), "video/x-raw");
    gst_object_unref(theirs);
}

/* What went into the converters, and what ours and GStreamer's made of it. */
static uint8_t *converted[3];

static void on_converted(GstElement *sink, GstBuffer *buffer, GstPad *pad, gpointer user)
{
    uint8_t **to = user;
    if (*to) return;
    *to = malloc(gst_buffer_get_size(buffer));
    gst_buffer_extract(buffer, 0, *to, gst_buffer_get_size(buffer));
}

static uint8_t clamped(double value) { return value < 0 ? 0 : value > 255 ? 255 : value + 0.5; }

/* The colour that a place of the picture has by the book, as red, green and blue. */
static void by_the_book(const char *from, const uint8_t *data, int x, int y, uint8_t *colour)
{
    const uint8_t *chroma = data + 640 * 360 + y / 2 * (*from == 'N' ? 640 : 320);
    const uint8_t *other = data + 640 * 360 * 5 / 4 + y / 2 * 320;
    const double light = (data[y * 640 + x] - 16) * 255.0 / 219;
    double u, v;

    if (*from == 'N') u = chroma[x / 2 * 2], v = chroma[x / 2 * 2 + 1];
    else if (*from == 'I') u = chroma[x / 2], v = other[x / 2];
    else v = chroma[x / 2], u = other[x / 2];
    u = (u - 128) * 255 / 224;
    v = (v - 128) * 255 / 224;
    colour[0] = clamped(light + 1.5748 * v);
    colour[1] = clamped(light - 0.1873 * u - 0.4681 * v);
    colour[2] = clamped(light + 1.8556 * u);
}

static void convert(const char *from, const char *to)
{
    int i;

    for (i = 0; i < 3; i++)
    {
        GstElement *pipeline = gst_pipeline_new(NULL), *source = gst_element_factory_make("videotestsrc", NULL);
        GstElement *first = gst_element_factory_make("capsfilter", NULL), *second = gst_element_factory_make("capsfilter", NULL);
        GstElement *element = i == 0 ? gst_element_factory_make("identity", NULL) :
                              i == 1 ? create_video_converter() : create_element("videoconvert", "base");
        GstElement *sink = gst_element_factory_make("fakesink", NULL);
        char text[256];
        GstCaps *caps;
        GstMessage *message;

        snprintf(text, sizeof(text), "video/x-raw,format=%s,width=640,height=360,framerate=30/1,colorimetry=bt709", from);
        g_object_set(first, "caps", caps = gst_caps_from_string(text), NULL);
        gst_caps_unref(caps);
        snprintf(text, sizeof(text), "video/x-raw,format=%s", i ? to : from);
        g_object_set(second, "caps", caps = gst_caps_from_string(text), NULL);
        gst_caps_unref(caps);
        /* bars of all colours, without the snow of the usual picture, which is never the same twice */
        gst_util_set_object_arg(G_OBJECT(source), "pattern", "smpte75");
        g_object_set(source, "num-buffers", 1, NULL);
        g_object_set(sink, "signal-handoffs", TRUE, NULL);
        free(converted[i]);
        converted[i] = NULL;
        g_signal_connect(sink, "handoff", G_CALLBACK(on_converted), &converted[i]);
        gst_bin_add_many(GST_BIN(pipeline), source, first, element, second, sink, NULL);
        check(gst_element_link_many(source, first, element, second, sink, NULL));
        gst_element_set_state(pipeline, GST_STATE_PLAYING);
        message = gst_bus_timed_pop_filtered(GST_ELEMENT_BUS(pipeline), 60 * GST_SECOND, GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
        check(message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS && converted[i]);
        gst_message_unref(message);
        gst_element_set_state(pipeline, GST_STATE_NULL);
        gst_object_unref(pipeline);
    }
}

/* How far our colours and GStreamer's are from what they should be, on average. GStreamer's own quick way
 * is three off in a light grey, so it is no measure. */
static void compare(const char *from, const char *to, double *ours, double *theirs)
{
    const bool blue_first = *to == 'B';
    uint8_t colour[3];
    int k, c;

    convert(from, to);
    *ours = *theirs = 0;
    for (k = 0; k < 640 * 360; k++)
    {
        by_the_book(from, converted[0], k % 640, k / 640, colour);
        for (c = 0; c < 3; c++)
        {
            *ours += abs(converted[1][k * 4 + (blue_first ? 2 - c : c)] - colour[c]) / (640 * 360 * 3.0);
            *theirs += abs(converted[2][k * 4 + (blue_first ? 2 - c : c)] - colour[c]) / (640 * 360 * 3.0);
        }
    }
    printf("%s to %s is %.2f off, GStreamer's own %.2f\n", from, to, *ours, *theirs);
}

int main(int argc, char **argv)
{
    static const char *const formats[] = { "NV12", "I420", "YV12" };
    char folder[] = "/tmp/video-XXXXXX", name[64];
    unsigned int i;
    double ours, theirs;

    gst_init(&argc, &argv);
    check(mkdtemp(folder));
    setenv("MESA_SHADER_CACHE_DIR", folder, 1);
    snprintf(name, sizeof(name), "%s/no-phone_avdec_h264", folder);

    decode("avc", false, -1);
    printf("by the phone: %u of %u pictures\n", seen.of_phone, seen.count);
    check(seen.count == PICTURES && seen.of_phone == PICTURES && phone.opened == 1 && phone.closed == 1);
    decode("byte-stream", false, -1);
    check(seen.count == PICTURES && seen.of_phone == PICTURES);

    decode("avc", true, -1);
    printf("a phone without: %u of %u pictures\n", seen.of_phone, seen.count);
    check(seen.count == PICTURES && seen.of_phone < 3 && phone.opened == 1);

    decode("avc", false, 25);
    printf("a phone that gives up in the middle: %u of %u pictures\n", seen.of_phone, seen.count);
    check(seen.count == PICTURES && seen.of_phone >= 20 && seen.of_phone < 28 && phone.closed == 1);
    check(access(name, F_OK));

    decode("avc", false, 0);
    printf("a phone that gives up at once: %u of %u pictures\n", seen.of_phone, seen.count);
    check(seen.count == PICTURES && seen.of_phone < 3 && !access(name, F_OK));
    decode("avc", false, -1);
    check(seen.count == PICTURES && !phone.opened);
    printf("and is not asked again\n");
    unlink(name);
    rmdir(folder);

    for (i = 0; i < 2 * ARRAY_SIZE(formats); i++)
    {
        compare(formats[i / 2], i % 2 ? "RGBA" : "BGRx", &ours, &theirs);
        check(ours < 1 && ours <= theirs);
    }
    /* a way that is not ours */
    convert("AYUV", "BGRx");
    check(!memcmp(converted[1], converted[2], 640 * 360 * 4));
    printf("all as it should be\n");
    return 0;
}
