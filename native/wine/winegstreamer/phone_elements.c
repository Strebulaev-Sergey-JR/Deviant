/*
 * GStreamer decodes videos with FFmpeg and turns their colours for a screen, both on the processor.
 * Here are two elements that go in the place of its own and are those, but for what the phone or
 * picture.c can do better: a decoder that hands its work to the phone's own, and a converter for the
 * ways between colours that games really take.
 *
 * Each is a class made from GStreamer's at run time, so whatever is not better here stays as it was,
 * and a video that the phone does not take, or gives up in the middle of, goes on as before. The
 * pictures the phone still owed are then decoded once more.
 */
#if 0
#pragma makedep unix
#endif
#include "config.h"

#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <gst/video/video.h>
#include <gst/video/gstvideodecoder.h>
#include <gst/video/gstvideofilter.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "unix_private.h"
#include "phone_codec.h"
#include "picture.h"

/* The phone sees the number of a picture as its time, as if there were sixty in a second. Some count in
 * other units and give it back a little less than it was. */
#define PICTURE_TIME  16667
/* Microseconds between two looks at it, and how many come to nothing before it counts as broken. Not
 * a time on the clock: that goes on while the app is stopped. */
#define MOMENT        5000
#define PATIENCE      600

struct kind
{
    const char *theirs, *ours, *mime;
    enum { SETUP_NONE, SETUP_H264, SETUP_HEVC } setup;
    GstElementFactory *factory;
    GstVideoDecoderClass *parent;
    gsize offset;                /* of our part in an instance */
};

/* Our part of each decoder. */
struct phone_side
{
    struct phone_codec *codec;   /* NULL while GStreamer's own does the work */
    GstVideoCodecState *state;
    GByteArray *setup;           /* the parameter sets, each with a start code */
    GByteArray *joined;          /* a picture, with start codes where the video has lengths */
    unsigned int length_size;    /* of those lengths, 0 if it has start codes already */
    gboolean setup_due;
    gboolean refused;            /* it has given up once */
    gboolean shown;              /* it has shown something before */
    unsigned int given;          /* pictures since it last began anew */
    int width, height;           /* of the pictures that go out */
};

static struct kind kinds[] =
{
    { "avdec_h264", "phone_avdec_h264", "video/avc", SETUP_H264 },
    { "avdec_h265", "phone_avdec_h265", "video/hevc", SETUP_HEVC },
    { "avdec_vp9", "phone_avdec_vp9", "video/x-vnd.on2.vp9", SETUP_NONE },
    { "avdec_vp8", "phone_avdec_vp8", "video/x-vnd.on2.vp8", SETUP_NONE },
};
static GQuark kind_quark;

static struct kind *kind_of( GstVideoDecoder *decoder ) { return g_type_get_qdata( G_OBJECT_TYPE( decoder ), kind_quark ); }

static struct phone_side *side_of( GstVideoDecoder *decoder )
{
    return (struct phone_side *)((char *)decoder + kind_of( decoder )->offset);
}

/* A kind of video of which the phone never showed anything is not tried with this game again. The app gives
 * every game a folder of its own, for Mesa. */
static bool refusal_name( const struct kind *kind, char *name, size_t size )
{
    const char *folder = getenv( "MESA_SHADER_CACHE_DIR" );
    return folder && snprintf( name, size, "%s/no-%s", folder, kind->ours ) < (int)size;
}

/* The type of a piece of the stream, by its first byte, and whether pictures begin there. */
static bool is_setup( const struct kind *kind, guint8 first )
{
    const unsigned int type = kind->setup == SETUP_H264 ? first & 0x1f : first >> 1 & 0x3f;
    return kind->setup == SETUP_H264 ? type == 7 || type == 8 : type >= 32 && type <= 34;
}

static bool is_picture( const struct kind *kind, guint8 first )
{
    const unsigned int type = kind->setup == SETUP_H264 ? first & 0x1f : first >> 1 & 0x3f;
    return kind->setup == SETUP_H264 ? type >= 1 && type <= 5 : type < 32;
}

static void add_piece( GByteArray *to, const guint8 *data, gsize size )
{
    static const guint8 start[] = { 0, 0, 0, 1 };

    g_byte_array_append( to, start, sizeof(start) );
    g_byte_array_append( to, data, size );
}

/* The parameter sets as the file has them: a head, then lists of pieces with their lengths. */
static bool read_codec_data( const struct kind *kind, struct phone_side *side, const guint8 *data, gsize size )
{
    const bool hevc = kind->setup == SETUP_HEVC;
    unsigned int lists, list, count, length;
    gsize at = hevc ? 23 : 5;

    if (size < at + 1 || data[0] != 1) return false;
    side->length_size = (data[hevc ? 21 : 4] & 3) + 1;
    lists = hevc ? data[22] : 2;
    for (list = 0; list < lists; list++)
    {
        if (hevc)
        {
            if (at + 3 > size) return false;
            count = data[at + 1] << 8 | data[at + 2];
            at += 3;
        }
        else
        {
            if (at + 1 > size) return false;
            count = list ? data[at] : data[at] & 0x1f;
            at++;
        }
        while (count--)
        {
            if (at + 2 > size) return false;
            length = data[at] << 8 | data[at + 1];
            at += 2;
            if (length > size - at) return false;
            add_piece( side->setup, data + at, length );
            at += length;
        }
    }
    return side->setup->len > 0;
}

/* Keeps the parameter sets that come in front of a picture, for when the decoder begins anew. */
static void note_setup( const struct kind *kind, struct phone_side *side, const guint8 *data, gsize size )
{
    gsize at = 0, begin = 0;
    bool in_piece = false, first = true;

    for (; at + 3 < size; at++)
    {
        if (data[at] || data[at + 1] || data[at + 2] != 1) continue;
        if (in_piece)
        {
            if (first) g_byte_array_set_size( side->setup, 0 );
            first = false;
            /* the zero before a start code of four bytes does no harm at the end of a piece */
            add_piece( side->setup, data + begin, at - begin );
        }
        begin = at + 3;
        if (is_picture( kind, data[begin] )) return;
        in_piece = is_setup( kind, data[begin] );
        at += 2;
    }
}

/* What the decoder is to get for a picture. The phone only knows pieces that begin with start codes. */
static const guint8 *as_stream( const struct kind *kind, struct phone_side *side, const guint8 *data, gsize *size )
{
    gsize at = 0;

    if (kind->setup == SETUP_NONE) return data;
    if (!side->length_size)
    {
        note_setup( kind, side, data, *size );
        return data;
    }
    g_byte_array_set_size( side->joined, 0 );
    while (at + side->length_size <= *size)
    {
        gsize length = 0;
        unsigned int i;

        for (i = 0; i < side->length_size; i++) length = length << 8 | data[at++];
        if (length > *size - at) return NULL;
        add_piece( side->joined, data + at, length );
        at += length;
    }
    *size = side->joined->len;
    return side->joined->data;
}

/* Eight bits, the usual colours and whole pictures: more than that phones either do not take or give
 * in ways of their own. */
static bool is_usual( const GstVideoCodecState *state )
{
    const GstStructure *caps = gst_caps_get_structure( state->caps, 0 );
    const char *text;
    guint depth;

    if ((text = gst_structure_get_string( caps, "chroma-format" )) && strcmp( text, "4:2:0" )) return false;
    if (gst_structure_get_uint( caps, "bit-depth-luma", &depth ) && depth != 8) return false;
    if ((text = gst_structure_get_string( caps, "profile" )) &&
        (strstr( text, "10" ) || strstr( text, "12" ) || strstr( text, "4:" ) || !strcmp( text, "1" ) ||
         !strcmp( text, "2" ) || !strcmp( text, "3" ))) return false;
    if ((text = gst_structure_get_string( caps, "interlace-mode" )) && strcmp( text, "progressive" )) return false;
    return state->info.width >= 64 && state->info.height >= 64;
}

/* From here on GStreamer's own does the work. */
static GstFlowReturn take_over( GstVideoDecoder *decoder, const char *why )
{
    struct kind *kind = kind_of( decoder );
    struct phone_side *side = side_of( decoder );
    char name[PATH_MAX];
    int file;

    fprintf( stderr, "gamedeck: the phone's decoder for %s %s, FFmpeg goes on\n", kind->mime, why );
    phone_codec_close( side->codec );
    side->codec = NULL;
    side->refused = TRUE;
    if (!side->shown && refusal_name( kind, name, sizeof(name) ) &&
        (file = open( name, O_WRONLY | O_CREAT | O_CLOEXEC, 0600 )) != -1) close( file );

    return kind->parent->set_format( decoder, side->state ) ? GST_FLOW_OK : GST_FLOW_NOT_NEGOTIATED;
}

/* The same, beginning with the pictures that are still owed. */
static GstFlowReturn give_up( GstVideoDecoder *decoder, const char *why )
{
    GstVideoDecoderClass *parent = kind_of( decoder )->parent;
    GstFlowReturn flow = take_over( decoder, why );
    GList *frames, *next;

    frames = gst_video_decoder_get_frames( decoder );
    for (next = frames; next; next = next->next)
    {
        if (flow == GST_FLOW_OK) flow = parent->handle_frame( decoder, next->data );
        else gst_video_codec_frame_unref( next->data );
    }
    g_list_free( frames );
    return flow;
}

static enum picture_format picture_format_of( GstVideoFormat format )
{
    switch (format)
    {
    case GST_VIDEO_FORMAT_NV12: return PICTURE_NV12;
    case GST_VIDEO_FORMAT_NV21: return PICTURE_NV21;
    case GST_VIDEO_FORMAT_I420:
    case GST_VIDEO_FORMAT_YV12: return PICTURE_I420;
    case GST_VIDEO_FORMAT_YUY2: return PICTURE_YUY2;
    case GST_VIDEO_FORMAT_UYVY: return PICTURE_UYVY;
    case GST_VIDEO_FORMAT_BGRA:
    case GST_VIDEO_FORMAT_BGRx: return PICTURE_BGRA;
    case GST_VIDEO_FORMAT_RGBA:
    case GST_VIDEO_FORMAT_RGBx: return PICTURE_RGBA;
    default: return PICTURE_NONE;
    }
}

static struct picture picture_of( GstVideoFrame *frame )
{
    struct picture picture = { picture_format_of( GST_VIDEO_FRAME_FORMAT( frame ) ), GST_VIDEO_FRAME_WIDTH( frame ),
                               GST_VIDEO_FRAME_HEIGHT( frame ) };
    unsigned int i;

    for (i = 0; i < GST_VIDEO_FRAME_N_PLANES( frame ) && i < 3; i++)
    {
        /* the planes of I420 and YV12 by what is in them, not by which comes first */
        const bool by_colour = picture.format == PICTURE_I420;
        picture.plane[i] = by_colour ? GST_VIDEO_FRAME_COMP_DATA( frame, i ) : GST_VIDEO_FRAME_PLANE_DATA( frame, i );
        picture.stride[i] = by_colour ? GST_VIDEO_FRAME_COMP_STRIDE( frame, i ) : GST_VIDEO_FRAME_PLANE_STRIDE( frame, i );
    }
    return picture;
}

/* Tells the next element about the pictures to come. */
static bool announce( GstVideoDecoder *decoder, struct phone_side *side, const struct picture *picture )
{
    GstCaps *allowed = gst_pad_get_allowed_caps( GST_VIDEO_DECODER_SRC_PAD( decoder ) );
    GstCaps *nv12 = gst_caps_new_simple( "video/x-raw", "format", G_TYPE_STRING, "NV12", NULL );
    const bool can = !allowed || gst_caps_can_intersect( allowed, nv12 );
    GstVideoCodecState *state;

    if (allowed) gst_caps_unref( allowed );
    gst_caps_unref( nv12 );
    if (!(state = gst_video_decoder_set_output_state( decoder, can ? GST_VIDEO_FORMAT_NV12 : GST_VIDEO_FORMAT_I420,
                                                      picture->width, picture->height, side->state ))) return false;
    gst_video_codec_state_unref( state );
    side->width = picture->width;
    side->height = picture->height;
    return gst_video_decoder_negotiate( decoder );
}

static GstFlowReturn show( GstVideoDecoder *decoder, struct phone_side *side, const struct picture *picture, gint64 time )
{
    GstVideoCodecFrame *frame = gst_video_decoder_get_frame( decoder, (time + PICTURE_TIME / 2) / PICTURE_TIME );
    GstVideoCodecState *state;
    GstFlowReturn flow;
    GstVideoFrame to;
    GList *frames, *next;
    bool good = false;

    if (!frame && !(frame = gst_video_decoder_get_oldest_frame( decoder ))) return GST_FLOW_OK;
    /* One that the phone has left out never comes, and each would stay in memory for good. */
    frames = gst_video_decoder_get_frames( decoder );
    for (next = frames; next; next = next->next)
    {
        GstVideoCodecFrame *old = next->data;
        if (old->system_frame_number + 48 < frame->system_frame_number) gst_video_decoder_release_frame( decoder, old );
        else gst_video_codec_frame_unref( old );
    }
    g_list_free( frames );

    if ((side->width != picture->width || side->height != picture->height) && !announce( decoder, side, picture ))
    {
        gst_video_codec_frame_unref( frame );
        return GST_FLOW_NOT_NEGOTIATED;
    }
    if ((flow = gst_video_decoder_allocate_output_frame( decoder, frame )) != GST_FLOW_OK)
    {
        gst_video_codec_frame_unref( frame );
        return flow;
    }
    if ((state = gst_video_decoder_get_output_state( decoder )))
    {
        if (gst_video_frame_map( &to, &state->info, frame->output_buffer, GST_MAP_WRITE ))
        {
            const struct picture target = picture_of( &to );
            good = picture_convert( picture, &target, NULL );
            gst_video_frame_unmap( &to );
        }
        gst_video_codec_state_unref( state );
    }
    if (!good)
    {
        gst_video_codec_frame_unref( frame );
        return GST_FLOW_ERROR;
    }
    side->shown = TRUE;
    return gst_video_decoder_finish_frame( decoder, frame );
}

/* Hands on what is ready. Only the first is waited for. */
static GstFlowReturn take_pictures( GstVideoDecoder *decoder, struct phone_side *side, gint64 wait, enum phone_answer *answer )
{
    GstFlowReturn flow = GST_FLOW_OK;
    struct picture picture;
    int64_t time;

    while (flow == GST_FLOW_OK && (*answer = phone_codec_get( side->codec, &picture, &time, wait )) == PHONE_OK)
    {
        flow = show( decoder, side, &picture, time );
        phone_codec_done( side->codec );
        wait = 0;
    }
    return flow;
}

/* Gives the phone something, and takes pictures from it while it has no room. */
static GstFlowReturn give( GstVideoDecoder *decoder, struct phone_side *side, const guint8 *data, gsize size, gint64 time,
                           int flags, enum phone_answer *answer )
{
    GstFlowReturn flow = GST_FLOW_OK;
    unsigned int looks = 0;

    while (flow == GST_FLOW_OK && (*answer = phone_codec_put( side->codec, data, size, time, flags, 0 )) == PHONE_LATER)
    {
        flow = take_pictures( decoder, side, MOMENT, answer );
        if (++looks > PATIENCE) *answer = PHONE_FAILED;
        if (*answer == PHONE_FAILED) break;
    }
    return flow;
}

static GstFlowReturn phone_handle_frame( GstVideoDecoder *decoder, GstVideoCodecFrame *frame )
{
    struct kind *kind = kind_of( decoder );
    struct phone_side *side = side_of( decoder );
    enum phone_answer answer = PHONE_OK;
    GstFlowReturn flow = GST_FLOW_OK;
    const guint8 *data;
    GstMapInfo map;
    gsize size;

    if (!side->codec) return kind->parent->handle_frame( decoder, frame );

    if (!gst_buffer_map( frame->input_buffer, &map, GST_MAP_READ ))
    {
        gst_video_codec_frame_unref( frame );
        return GST_FLOW_ERROR;
    }
    size = map.size;
    if (!(data = as_stream( kind, side, map.data, &size ))) answer = PHONE_FAILED;
    if (answer == PHONE_OK && side->setup_due && side->setup->len)
        flow = give( decoder, side, side->setup->data, side->setup->len, 0, PHONE_SETUP, &answer );
    if (answer == PHONE_OK && flow == GST_FLOW_OK)
    {
        side->setup_due = FALSE;
        flow = give( decoder, side, data, size, (gint64)frame->system_frame_number * PICTURE_TIME, 0, &answer );
    }
    gst_buffer_unmap( frame->input_buffer, &map );
    /* the decoder keeps it in its list until its picture is there */
    gst_video_codec_frame_unref( frame );
    if (flow == GST_FLOW_OK && answer != PHONE_FAILED)
    {
        side->given++;
        flow = take_pictures( decoder, side, 0, &answer );
    }
    return flow == GST_FLOW_OK && answer == PHONE_FAILED ? give_up( decoder, "stopped" ) : flow;
}

/* When nothing is owed, or nobody wants it any more. */
static gboolean begin_anew( GstVideoDecoder *decoder, struct phone_side *side )
{
    side->setup_due = TRUE;
    side->given = 0;
    if (phone_codec_flush( side->codec ) == PHONE_OK) return TRUE;
    return take_over( decoder, "could not begin anew" ) == GST_FLOW_OK;
}

/* All that is still owed, now. */
static GstFlowReturn phone_drain( GstVideoDecoder *decoder )
{
    struct kind *kind = kind_of( decoder );
    struct phone_side *side = side_of( decoder );
    enum phone_answer answer = PHONE_OK;
    unsigned int looks = 0;
    GstFlowReturn flow;

    if (!side->codec) return kind->parent->drain( decoder );
    if (!side->given) return GST_FLOW_OK;
    flow = give( decoder, side, NULL, 0, 0, PHONE_LAST, &answer );
    while (flow == GST_FLOW_OK && answer != PHONE_END && answer != PHONE_FAILED)
    {
        flow = take_pictures( decoder, side, MOMENT, &answer );
        if (answer == PHONE_LATER && ++looks > PATIENCE) answer = PHONE_FAILED;
    }
    if (flow == GST_FLOW_OK && answer == PHONE_FAILED)
    {
        flow = give_up( decoder, "did not finish" );
        return flow == GST_FLOW_OK ? kind->parent->drain( decoder ) : flow;
    }
    begin_anew( decoder, side );
    return flow;
}

static GstFlowReturn phone_finish( GstVideoDecoder *decoder )
{
    return side_of( decoder )->codec ? phone_drain( decoder ) : kind_of( decoder )->parent->finish( decoder );
}

static gboolean phone_flush( GstVideoDecoder *decoder )
{
    struct phone_side *side = side_of( decoder );

    if (!side->codec) return kind_of( decoder )->parent->flush( decoder );
    return !side->given || begin_anew( decoder, side );
}

static void forget( struct phone_side *side )
{
    phone_codec_close( side->codec );
    side->codec = NULL;
    if (side->state) gst_video_codec_state_unref( side->state );
    side->state = NULL;
    if (side->setup) g_byte_array_unref( side->setup );
    if (side->joined) g_byte_array_unref( side->joined );
    side->setup = side->joined = NULL;
}

static gboolean phone_stop( GstVideoDecoder *decoder )
{
    struct phone_side *side = side_of( decoder );

    forget( side );
    memset( side, 0, sizeof(*side) );
    return kind_of( decoder )->parent->stop( decoder );
}

static bool same_format( const GstVideoCodecState *a, const GstVideoCodecState *b )
{
    if (a->info.width != b->info.width || a->info.height != b->info.height) return false;
    if (!a->codec_data != !b->codec_data) return false;
    if (a->codec_data)
    {
        GstMapInfo map;
        bool same;

        if (!gst_buffer_map( a->codec_data, &map, GST_MAP_READ )) return false;
        same = gst_buffer_get_size( b->codec_data ) == map.size && !gst_buffer_memcmp( b->codec_data, 0, map.data, map.size );
        gst_buffer_unmap( a->codec_data, &map );
        return same;
    }
    return true;
}

static gboolean phone_set_format( GstVideoDecoder *decoder, GstVideoCodecState *state )
{
    struct kind *kind = kind_of( decoder );
    struct phone_side *side = side_of( decoder );
    const gboolean refused = side->refused, shown = side->shown, keeps = side->codec && same_format( side->state, state );
    char name[PATH_MAX];
    bool good = true;

    if (keeps)
    {
        gst_video_codec_state_unref( side->state );
        side->state = gst_video_codec_state_ref( state );
        /* for what else may have changed, such as how many pictures there are in a second */
        side->width = 0;
        return TRUE;
    }
    if (side->state && phone_finish( decoder ) != GST_FLOW_OK) GST_WARNING( "The rest of the last video is lost." );
    forget( side );
    memset( side, 0, sizeof(*side) );
    side->refused = refused;
    side->shown = shown;
    side->state = gst_video_codec_state_ref( state );

    if (refused || !is_usual( state ) || (refusal_name( kind, name, sizeof(name) ) && !access( name, F_OK )))
        return kind->parent->set_format( decoder, state );

    side->setup = g_byte_array_new();
    side->joined = g_byte_array_new();
    side->setup_due = TRUE;
    if (kind->setup != SETUP_NONE && state->codec_data)
    {
        GstMapInfo map;

        if ((good = gst_buffer_map( state->codec_data, &map, GST_MAP_READ )))
        {
            good = read_codec_data( kind, side, map.data, map.size );
            gst_buffer_unmap( state->codec_data, &map );
        }
    }
    if (good) side->codec = phone_codec_open( kind->mime, state->info.width, state->info.height );
    fprintf( stderr, "gamedeck: %s %dx%d is decoded by %s\n", kind->mime, state->info.width, state->info.height,
             side->codec ? "the phone" : "FFmpeg" );
    return side->codec ? TRUE : kind->parent->set_format( decoder, state );
}

static gboolean phone_decide_allocation( GstVideoDecoder *decoder, GstQuery *query )
{
    GstVideoDecoderClass *plain;

    /* FFmpeg's wants to know what FFmpeg needs. */
    if (!side_of( decoder )->codec) return kind_of( decoder )->parent->decide_allocation( decoder, query );
    plain = g_type_class_peek( GST_TYPE_VIDEO_DECODER );
    return plain->decide_allocation( decoder, query );
}

static void phone_class_init( gpointer klass, gpointer data )
{
    GstVideoDecoderClass *decoder = GST_VIDEO_DECODER_CLASS( klass );
    struct kind *kind = data;

    kind->parent = g_type_class_peek_parent( klass );
    decoder->set_format = phone_set_format;
    decoder->handle_frame = phone_handle_frame;
    decoder->drain = phone_drain;
    decoder->finish = phone_finish;
    decoder->flush = phone_flush;
    decoder->stop = phone_stop;
    decoder->decide_allocation = phone_decide_allocation;
    gst_element_class_set_static_metadata( GST_ELEMENT_CLASS( klass ), "The phone's decoder", "Codec/Decoder/Video/Hardware",
                                           "Decodes by the phone's chip, or with FFmpeg", "Deviant" );
}

/* The type of the elements that a factory makes. */
static GType type_of( GstElementFactory *factory )
{
    GstPluginFeature *loaded = gst_plugin_feature_load( GST_PLUGIN_FEATURE( factory ) );
    const GType type = loaded ? gst_element_factory_get_element_type( GST_ELEMENT_FACTORY( loaded ) ) : 0;

    if (loaded) gst_object_unref( loaded );
    return type;
}

static GstElementFactory *make_phone_factory( struct kind *kind, GstElementFactory *theirs )
{
    const GType parent = type_of( theirs );
    GTypeQuery query = { 0 };
    GTypeInfo info = { 0 };
    GType type;

    if (!parent || !g_type_is_a( parent, GST_TYPE_VIDEO_DECODER )) return NULL;
    g_type_query( parent, &query );
    kind->offset = (query.instance_size + 15) & ~(gsize)15;
    if (kind->offset + sizeof(struct phone_side) > G_MAXUINT16) return NULL;
    info.class_size = query.class_size;
    info.class_init = phone_class_init;
    info.class_data = kind;
    info.instance_size = kind->offset + sizeof(struct phone_side);
    if (!(type = g_type_register_static( parent, kind->ours, &info, 0 ))) return NULL;
    g_type_set_qdata( type, kind_quark, kind );
    if (!gst_element_register( NULL, kind->ours, GST_RANK_NONE, type )) return NULL;
    return gst_element_factory_find( kind->ours );
}

GstElementFactory *phone_factory( GstElementFactory *factory )
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static bool tried[ARRAY_SIZE(kinds)];
    const char *name = gst_plugin_feature_get_name( GST_PLUGIN_FEATURE( factory ) );
    GstElementFactory *ours = NULL;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(kinds); i++)
    {
        if (strcmp( name, kinds[i].theirs )) continue;
        pthread_mutex_lock( &lock );
        if (!kind_quark) kind_quark = g_quark_from_static_string( "deviant-kind" );
        if (!tried[i]) kinds[i].factory = make_phone_factory( &kinds[i], factory );
        tried[i] = true;
        ours = kinds[i].factory;
        pthread_mutex_unlock( &lock );
    }
    return ours ? ours : factory;
}

static GstVideoFilterClass *converter_parent;

/* The numbers of the way from one frame to the other, if it is one of ours. */
static bool find_colours( const GstVideoInfo *from, const GstVideoInfo *to, struct picture_colours *colours )
{
    const GstVideoColorimetry *a = &from->colorimetry, *b = &to->colorimetry;
    gdouble red, blue;

    if (GST_VIDEO_INFO_IS_INTERLACED( from )) return false;
    if (GST_VIDEO_INFO_IS_YUV( to )) return a->matrix == b->matrix && a->range == b->range;
    if (!GST_VIDEO_INFO_IS_YUV( from ) || b->range == GST_VIDEO_COLOR_RANGE_16_235) return false;
    if (a->range != GST_VIDEO_COLOR_RANGE_16_235 && a->range != GST_VIDEO_COLOR_RANGE_0_255) return false;
    if (!gst_video_color_matrix_get_Kr_Kb( a->matrix, &red, &blue )) return false;
    picture_colours( colours, red, blue, a->range == GST_VIDEO_COLOR_RANGE_0_255 );
    return true;
}

static GstFlowReturn converter_transform_frame( GstVideoFilter *filter, GstVideoFrame *in, GstVideoFrame *out )
{
    struct picture_colours colours;

    if (find_colours( &in->info, &out->info, &colours ))
    {
        const struct picture from = picture_of( in ), to = picture_of( out );
        if (picture_convert( &from, &to, &colours )) return GST_FLOW_OK;
    }
    return converter_parent->transform_frame( filter, in, out );
}

static void converter_class_init( gpointer klass, gpointer data )
{
    converter_parent = g_type_class_peek_parent( klass );
    GST_VIDEO_FILTER_CLASS( klass )->transform_frame = converter_transform_frame;
}

GstElement *create_video_converter(void)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static GType type;
    static bool tried;
    GstElement *element;

    pthread_mutex_lock( &lock );
    if (!tried)
    {
        GstElementFactory *factory = gst_element_factory_find( "videoconvert" );
        const GType parent = factory ? type_of( factory ) : 0;

        if (parent && g_type_is_a( parent, GST_TYPE_VIDEO_FILTER ))
        {
            GTypeQuery query = { 0 };
            GTypeInfo info = { 0 };

            g_type_query( parent, &query );
            info.class_size = query.class_size;
            info.class_init = converter_class_init;
            info.instance_size = query.instance_size;
            type = g_type_register_static( parent, "phone_videoconvert", &info, 0 );
        }
        if (factory) gst_object_unref( factory );
        tried = true;
    }
    pthread_mutex_unlock( &lock );
    if (type && (element = g_object_new( type, NULL ))) return element;
    return create_element( "videoconvert", "base" );
}
