/*
 * The phone's own decoder of videos.
 *
 * Every phone has a part of its chip for this, which needs a tenth of the power and next to none of
 * the time of the processor. Android's library for it is only loaded once there is a video.
 */
#if 0
#pragma makedep unix
#endif
#include "config.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

#include "phone_codec.h"

/* Ways to lay out a picture, by the numbers that Android's decoders have for them. */
enum
{
    PLANAR = 19,
    PACKED_PLANAR = 20,
    SEMI_PLANAR = 21,
    PACKED_SEMI_PLANAR = 39,
    QUALCOMM_SEMI_PLANAR = 0x7fa30c00,
    QUALCOMM_SEMI_PLANAR_32 = 0x7fa30c04,  /* the same with wider lines */
};

#define FUNCTIONS( DO ) \
    DO( AMediaCodec_createDecoderByType ) DO( AMediaCodec_delete ) DO( AMediaCodec_configure ) DO( AMediaCodec_start ) \
    DO( AMediaCodec_stop ) DO( AMediaCodec_flush ) DO( AMediaCodec_getInputBuffer ) DO( AMediaCodec_getOutputBuffer ) \
    DO( AMediaCodec_dequeueInputBuffer ) DO( AMediaCodec_queueInputBuffer ) DO( AMediaCodec_dequeueOutputBuffer ) \
    DO( AMediaCodec_getOutputFormat ) DO( AMediaCodec_releaseOutputBuffer ) DO( AMediaFormat_new ) \
    DO( AMediaFormat_delete ) DO( AMediaFormat_setInt32 ) DO( AMediaFormat_setString ) DO( AMediaFormat_getInt32 ) \
    DO( AMediaFormat_getRect )

static struct
{
#define MEMBER( name ) __typeof__( name ) *name;
    FUNCTIONS( MEMBER )
#undef MEMBER
} media;
static int loaded;

struct phone_codec
{
    AMediaCodec *codec;
    ssize_t held;          /* the picture that was given out, or -1 */
    int ended;             /* that was the last one */
    enum picture_format format;
    int width, height, left, top, stride, lines;
};

static void load( void )
{
    void *library = dlopen( "libmediandk.so", RTLD_NOW );
    void *binder = dlopen( "libbinder_ndk.so", RTLD_NOW );
    int (*most)( uint32_t ) = binder ? dlsym( binder, "ABinderProcess_setThreadPoolMaxThreadCount" ) : NULL;
    void (*start)( void ) = binder ? dlsym( binder, "ABinderProcess_startThreadPool" ) : NULL;

    if (!library) return;
#define FIND( name ) if (!(media.name = dlsym( library, #name ))) return;
    FUNCTIONS( FIND )
#undef FIND
    /* The decoder is a program of its own, and its answers need a thread to arrive on. An app has
     * some from the beginning, a Windows program does not. */
    if (most && start)
    {
        most( 1 );
        start();
    }
    loaded = 1;
}

struct phone_codec *phone_codec_open( const char *mime, int width, int height )
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    struct phone_codec *codec;
    AMediaFormat *format;
    int good = 0;

    pthread_once( &once, load );
    if (!loaded || !(codec = calloc( 1, sizeof(*codec) ))) return NULL;
    codec->held = -1;
    if ((codec->codec = media.AMediaCodec_createDecoderByType( mime )))
    {
        if ((format = media.AMediaFormat_new()))
        {
            media.AMediaFormat_setString( format, "mime", mime );
            media.AMediaFormat_setInt32( format, "width", width );
            media.AMediaFormat_setInt32( format, "height", height );
            media.AMediaFormat_setInt32( format, "color-format", SEMI_PLANAR );
            /* A key picture of a video that is hardly compressed. */
            media.AMediaFormat_setInt32( format, "max-input-size", width * height < 1 << 20 ? 1 << 20 : width * height );
            good = !media.AMediaCodec_configure( codec->codec, format, NULL, NULL, 0 ) &&
                   !media.AMediaCodec_start( codec->codec );
            media.AMediaFormat_delete( format );
        }
        if (good) return codec;
        media.AMediaCodec_delete( codec->codec );
    }
    free( codec );
    return NULL;
}

void phone_codec_close( struct phone_codec *codec )
{
    if (!codec) return;
    phone_codec_done( codec );
    media.AMediaCodec_stop( codec->codec );
    media.AMediaCodec_delete( codec->codec );
    free( codec );
}

enum phone_answer phone_codec_put( struct phone_codec *codec, const void *data, size_t size, int64_t time, int flags,
                                   int64_t wait )
{
    const ssize_t index = media.AMediaCodec_dequeueInputBuffer( codec->codec, wait );
    size_t room = 0;
    uint8_t *buffer;

    if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER) return PHONE_LATER;
    if (index < 0) return PHONE_FAILED;
    buffer = media.AMediaCodec_getInputBuffer( codec->codec, index, &room );
    if (!buffer || room < size) return PHONE_FAILED;
    if (size) memcpy( buffer, data, size );
    return media.AMediaCodec_queueInputBuffer( codec->codec, index, 0, size, time, flags ) ? PHONE_FAILED : PHONE_OK;
}

/* How its pictures lie in memory from now on. */
static int take_format( struct phone_codec *codec )
{
    AMediaFormat *format = media.AMediaCodec_getOutputFormat( codec->codec );
    int32_t kind = 0, width = 0, height = 0, stride = 0, lines = 0, left = 0, top = 0, right, bottom;

    if (!format) return 0;
    media.AMediaFormat_getInt32( format, "color-format", &kind );
    media.AMediaFormat_getInt32( format, "width", &width );
    media.AMediaFormat_getInt32( format, "height", &height );
    if (!media.AMediaFormat_getInt32( format, "stride", &stride ) || stride < width) stride = width;
    if (!media.AMediaFormat_getInt32( format, "slice-height", &lines ) || lines < height) lines = height;
    /* The last column and line that are seen, not the first that are not. */
    right = width - 1;
    bottom = height - 1;
    if (!media.AMediaFormat_getRect( format, "crop", &left, &top, &right, &bottom ) || left < 0 || top < 0 ||
        right < left || bottom < top || right >= stride || bottom >= lines)
    {
        left = top = 0;
        right = width - 1;
        bottom = height - 1;
    }
    media.AMediaFormat_delete( format );

    codec->format = kind == SEMI_PLANAR || kind == PACKED_SEMI_PLANAR || kind == QUALCOMM_SEMI_PLANAR ||
                    kind == QUALCOMM_SEMI_PLANAR_32 ? PICTURE_NV12
                  : kind == PLANAR || kind == PACKED_PLANAR ? PICTURE_I420 : PICTURE_NONE;
    codec->width = right - left + 1;
    codec->height = bottom - top + 1;
    /* A colour belongs to two columns and two lines. */
    codec->left = left & ~1;
    codec->top = top & ~1;
    codec->stride = stride;
    codec->lines = lines;
    return codec->format != PICTURE_NONE && codec->width > 0 && codec->height > 0;
}

/* Where the planes are in what it has given. It has happened that a phone says it left out lines below
 * the picture and has not, or the other way round: then the size tells. */
static int find_planes( const struct phone_codec *codec, uint8_t *data, size_t size, struct picture *picture )
{
    const int half_stride = codec->format == PICTURE_I420 ? (codec->stride + 1) / 2 : codec->stride;
    const size_t half_lines = (codec->height + 1) / 2;
    size_t lines = codec->lines, colours, last;
    int tried;

    for (tried = 0; tried < 2; tried++)
    {
        colours = lines * codec->stride;
        /* the end of the last plane that is seen */
        last = colours + (codec->format == PICTURE_I420 ? (lines + 1) / 2 * half_stride : 0) +
               (codec->top / 2 + half_lines - 1) * half_stride +
               (codec->format == PICTURE_I420 ? (codec->left + codec->width + 1) / 2 : codec->left + (codec->width + 1) / 2 * 2);
        if (last <= size) break;
        lines = codec->top + codec->height;
        if (lines & 1) lines++;
    }
    if (tried == 2) return 0;

    picture->format = codec->format;
    picture->width = codec->width;
    picture->height = codec->height;
    picture->plane[0] = data + (size_t)codec->top * codec->stride + codec->left;
    picture->stride[0] = codec->stride;
    picture->stride[1] = picture->stride[2] = half_stride;
    picture->plane[1] = data + colours + (size_t)codec->top / 2 * half_stride + (codec->format == PICTURE_I420 ? codec->left / 2 : codec->left);
    picture->plane[2] = codec->format == PICTURE_I420 ? picture->plane[1] + (lines + 1) / 2 * half_stride : NULL;
    return 1;
}

enum phone_answer phone_codec_get( struct phone_codec *codec, struct picture *picture, int64_t *time, int64_t wait )
{
    AMediaCodecBufferInfo info;
    size_t size = 0;
    uint8_t *data;
    ssize_t index;

    if (codec->ended) return PHONE_END;
    while ((index = media.AMediaCodec_dequeueOutputBuffer( codec->codec, &info, wait )) < 0)
    {
        if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER) return PHONE_LATER;
        if (index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
        if (index != AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED || !take_format( codec )) return PHONE_FAILED;
    }
    codec->held = index;
    codec->ended = !!(info.flags & PHONE_LAST);
    if (info.size <= 0)
    {
        phone_codec_done( codec );
        return codec->ended ? PHONE_END : PHONE_LATER;
    }
    if (codec->format == PICTURE_NONE && !take_format( codec )) return PHONE_FAILED;
    data = media.AMediaCodec_getOutputBuffer( codec->codec, index, &size );
    if (!data || info.offset < 0 || (size_t)info.offset > size) return PHONE_FAILED;
    /* What is said of the size leaves out what lies beside the last line. */
    if (!find_planes( codec, data + info.offset, size - info.offset, picture )) return PHONE_FAILED;
    *time = info.presentationTimeUs;
    return PHONE_OK;
}

void phone_codec_done( struct phone_codec *codec )
{
    if (codec->held < 0) return;
    media.AMediaCodec_releaseOutputBuffer( codec->codec, codec->held, false );
    codec->held = -1;
}

enum phone_answer phone_codec_flush( struct phone_codec *codec )
{
    phone_codec_done( codec );
    codec->ended = 0;
    return media.AMediaCodec_flush( codec->codec ) ? PHONE_FAILED : PHONE_OK;
}
