/*
 * Megler on BlackBerry 10: the phone's own video decoder for a Java app's MediaCodec -- H.264 by BB10's OpenMAX IL core
 * (/base/lib/libOmxCore.so, Qualcomm's OMX.qcom.video.decoder.avc), the one BlackBerry's own Android runtime builds its
 * MediaCodec on (its /system/lib/libstagefrighthw.so opens that core). Found 2026-12-20: an app's process reaches it
 * (BB10's documented way to video, mm-renderer, plays a file into a window of its own and gives an app no pictures).
 * codec.c takes it for H.264 before FFmpeg, and FFmpeg where it cannot be had (the flag no-omx, or the decoder refused:
 * the phone has a few at most at once). On the Leap 576x1024: 40 pictures a second, its processor all but idle.
 *
 * The component: input port 0 (access units as the app queues them, Annex B; the codec's configuration first, flagged
 * CODECCONFIG), output port 1, whose pictures are laid out by the phone's processor:
 *
 *   MSM8960's (the Leap, the Classic): Qualcomm's colour 0x7F000004, NV12 in tiles of 64x32 bytes laid out Z-flip-Z, a row
 *     of tiles 128-pixel aligned, rows of tiles 32 lines, the luma plane 8192-byte aligned -- as GStreamer's NV12_64Z32;
 *     checked against FFmpeg's picture of the same stream to the byte.
 *   MSM8974's (the Passport): 0x27, OMX_COLOR_FormatYUV420PackedSemiPlanar -- NV12 in plain rows, 128-pixel aligned, the
 *     colours right behind the luma's lines (a multiple of 32). Read as tiles, the last of its colours were 4 KB behind
 *     the end of the buffer (1413248 bytes for 1280x736: one and a half of it, and 128): Spotify ended at its first video.
 *   Any other: FFmpeg decodes.
 *
 * One that fails, or takes nothing more, is given up (player_omx_abandon), and codec.c has FFmpeg go on where it stopped.
 *
 * A thread of the decoder's own takes each filled output buffer, makes it a plain NV12 picture of the shell's memory and gives the buffer back at once, so the app never
 * holds the decoder's memory; it also answers the component's events (a new picture size: the output port disabled, its
 * buffers freed, enabled with new ones), which must not be acted on inside the component's own callbacks.
 */
#include "player.h"
#include "omx.h"
#include "video.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#if defined(__QNXNTO__)
#include <devctl.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#endif

#if defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

#define OMX_TILED_NV12 0x7F000004
#define OMX_PLAIN_NV12_32M 0x7F000005    /* Qualcomm's own name for plain rows, the lines a multiple of 32 (omxenc.c) */
#define MAX_BUFFERS 32

/* ------------------------------------------------------------------------------------------------------------ the core */

static player_once_t g_once = PLAYER_ONCE;
static OMX_ERRORTYPE (*p_init)(void);
static OMX_ERRORTYPE (*p_get)(OMX_HANDLETYPE *, OMX_STRING, OMX_PTR, OMX_CALLBACKTYPE *);
static OMX_ERRORTYPE (*p_free)(OMX_HANDLETYPE);
static bool g_core;

static void core_load(void)
{
    struct stat st;
    void *so;
    if (stat("/accounts/1000/shared/misc/megler/flags/no-omx", &st) == 0) {
        player_log("omx: the flag no-omx: H.264 by FFmpeg");
        return;
    }
    so = dlopen("/base/lib/libOmxCore.so", RTLD_NOW);
    if (!so) {
        player_log("omx: /base/lib/libOmxCore.so not opened (%s): H.264 by FFmpeg", dlerror());
        return;
    }
    p_init = (OMX_ERRORTYPE (*)(void))dlsym(so, "OMX_Init");
    p_get = (OMX_ERRORTYPE (*)(OMX_HANDLETYPE *, OMX_STRING, OMX_PTR, OMX_CALLBACKTYPE *))dlsym(so, "OMX_GetHandle");
    p_free = (OMX_ERRORTYPE (*)(OMX_HANDLETYPE))dlsym(so, "OMX_FreeHandle");
    g_core = p_init && p_get && p_free && p_init() == OMX_ErrorNone;
    player_log("omx: the phone's OpenMAX IL core %s", g_core ? "up" : "not up: H.264 by FFmpeg");
}

bool player_omx_available(void)
{
    player_once(&g_once, core_load);
    return g_core;
}

static bool service_stands(void), stands_elsewhere(void);

OMX_ERRORTYPE player_omx_component(OMX_HANDLETYPE *h, const char *name, void *app, OMX_CALLBACKTYPE *cb)
{
    return player_omx_available() && !service_stands() && !stands_elsewhere() ? p_get(h, (OMX_STRING)(uintptr_t)name, app, cb) : OMX_ErrorInsufficientResources;
}
void player_omx_component_free(OMX_HANDLETYPE h) { p_free(h); }

/* ------------------------------------------------------------------------------------------------------- the pictures */

typedef struct omx_picture {
    struct omx_picture *next;
    megler_codec_picture pic;
    uint8_t *mem;
    player_vframe *frame;                /* or one of video.c's */
} omx_picture;

/* Qualcomm's 64x32 tiles, Z-flip-Z: which tile (x, y) of a plane of x_tiles by y_tiles is (GStreamer's video-tile.c). */
static unsigned tile_index(unsigned x, unsigned y, unsigned x_tiles, unsigned y_tiles)
{
    unsigned i = (y & ~1u) * x_tiles + x;
    if (y & 1) i += (x & ~3u) + 2;
    else if ((y_tiles & 1) == 0 || y != y_tiles - 1) i += (x + 2) & ~3u;
    return i;
}

/* A plane of tiles (rows of `stride` bytes, `lines` lines) into w x h bytes, rows `to` apart, a row of 64 bytes of a tile at a time. */
static void untile(const uint8_t *src, unsigned stride, unsigned lines, uint8_t *dst, unsigned to, unsigned w, unsigned h)
{
    unsigned xt = stride / 64, yt = (lines + 31) / 32, y, tx;
    for (y = 0; y < h; y++) {
        unsigned ty = y / 32, ry = y % 32;
        uint8_t *d = dst + (size_t)y * to;
        for (tx = 0; tx < xt && tx * 64 < w; tx++) {
            const uint8_t *s = src + (size_t)tile_index(tx, ty, xt, yt) * 2048 + ry * 64;
            unsigned n = w - tx * 64 < 64 ? w - tx * 64 : 64;
#if defined(__ARM_NEON__)
            if (n == 64) {
                vst1q_u8(d + tx * 64, vld1q_u8(s));
                vst1q_u8(d + tx * 64 + 16, vld1q_u8(s + 16));
                vst1q_u8(d + tx * 64 + 32, vld1q_u8(s + 32));
                vst1q_u8(d + tx * 64 + 48, vld1q_u8(s + 48));
                continue;
            }
#endif
            memcpy(d + tx * 64, s, n);
        }
    }
}

/* w x h bytes of plain rows, `stride` apart, into rows `to` apart. */
static void rows_of(const uint8_t *src, unsigned stride, uint8_t *dst, unsigned to, unsigned w, unsigned h)
{
    unsigned y;
    for (y = 0; y < h; y++) memcpy(dst + (size_t)y * to, src + (size_t)y * stride, w);
}

/* Where the colours of a picture of `stride` x `lines` begin, and how many bytes of its buffer are read at the most for `h` lines of it. */
static size_t chroma_at(bool tiles, unsigned stride, unsigned lines) { return tiles ? ((size_t)stride * lines + 8191) & ~(size_t)8191 : (size_t)stride * lines; }
static size_t bytes_read(bool tiles, unsigned stride, unsigned lines, unsigned h)
{
    return chroma_at(tiles, stride, lines) + (tiles ? (size_t)(stride / 64) * ((lines / 2 + 31) / 32) * 2048 : (size_t)stride * ((h + 1) / 2));
}

/* Both planes at once into a picture of video.c's, BT.709's colours made BT.601's on the way (player_video_rows_709). */
static void untile_709(const uint8_t *src, unsigned stride, unsigned lines, const player_vframe *f, unsigned w, unsigned h)
{
    const uint8_t *csrc = src + ((stride * lines + 8191) & ~8191u);
    const unsigned xt = stride / 64, yt = (lines + 31) / 32, cyt = (lines / 2 + 31) / 32;
    const size_t to = (size_t)f->stride;
    unsigned y, tx;
    for (y = 0; y < h; y += 2) {
        const unsigned cy = y / 2;
        for (tx = 0; tx < xt && tx * 64 < w; tx++) {
            const uint8_t *l = src + (size_t)tile_index(tx, y / 32, xt, yt) * 2048 + (y % 32) * 64;
            const uint8_t *uv = csrc + (size_t)tile_index(tx, cy / 32, xt, cyt) * 2048 + (cy % 32) * 64;
            const size_t at = tx * 64;
            player_video_rows_709(l, l + 64, uv, f->luma + y * to + at, f->luma + (y + 1) * to + at, f->chroma + cy * to + at, (int)(w - at < 64 ? w - at : 64));
        }
    }
}

static void rows_709(const uint8_t *src, unsigned stride, unsigned lines, const player_vframe *f, unsigned w, unsigned h)
{
    const uint8_t *csrc = src + chroma_at(false, stride, lines);
    const size_t to = (size_t)f->stride;
    unsigned y;
    for (y = 0; y < h; y += 2) {
        const uint8_t *l = src + (size_t)y * stride;
        player_video_rows_709(l, l + stride, csrc + (size_t)(y / 2) * stride, f->luma + y * to, f->luma + (y + 1) * to, f->chroma + y / 2 * to, (int)w);
    }
}

/*
 * The matrix a stream's sequence parameters say its colours have (H.264, 7.3.2.1 and annex E: matrix_coefficients; 1 BT.709, 5
 * and 6 BT.601), 2 where they leave it out, -1 where there are none in the data's first units. And the size of what is to be
 * shown of its pictures (frame_cropping), which are a multiple of 16 on each side as they are coded.
 */
typedef struct sps_bits { uint8_t b[512]; unsigned n, at; } sps_bits;
static unsigned bits_of(sps_bits *s, unsigned n)
{
    unsigned v = 0;
    while (n--) {
        v = v << 1 | (s->at / 8 < s->n ? s->b[s->at / 8] >> (7 - s->at % 8) & 1 : 0);
        s->at++;
    }
    return v;
}
static unsigned ue_of(sps_bits *s)
{
    unsigned zeros = 0;
    while (zeros < 32 && s->at / 8 < s->n && !bits_of(s, 1)) zeros++;
    return zeros ? (zeros < 32 ? (1u << zeros) - 1 + bits_of(s, zeros) : 0) : 0;
}
static int se_of(sps_bits *s) { const unsigned v = ue_of(s); return v & 1 ? (int)(v / 2 + 1) : -(int)(v / 2); }

static int sps_read(const uint8_t *p, size_t size, unsigned *shown_w, unsigned *shown_h)
{
    sps_bits s;
    size_t i = 0;
    unsigned profile, chroma = 1, k, n, w, h, whole, off[4] = { 0, 0, 0, 0 };
    for (;;) {
        while (i + 4 < size && i < 64 && !(p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1)) i++;
        if (i + 4 >= size || i >= 64) return -1;
        i += 3;
        if ((p[i] & 0x1f) == 7) break;
    }
    memset(&s, 0, sizeof(s));
    for (i++; i < size && s.n < sizeof(s.b); i++) {
        if (i + 2 < size && p[i] == 0 && p[i + 1] == 0 && p[i + 2] <= 1) break;                  /* the next unit */
        if (p[i] == 3 && s.n >= 2 && s.b[s.n - 1] == 0 && s.b[s.n - 2] == 0 && p[i - 1] == 0) continue;
        s.b[s.n++] = p[i];
    }
    profile = bits_of(&s, 8);
    bits_of(&s, 16);
    ue_of(&s);
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 || profile == 83 || profile == 86 || profile == 118 || profile == 128) {
        chroma = ue_of(&s);
        if (chroma == 3) bits_of(&s, 1);
        ue_of(&s);
        ue_of(&s);
        bits_of(&s, 1);
        if (bits_of(&s, 1))
            for (k = 0; k < (chroma == 3 ? 12u : 8u); k++) {
                int last = 8, next = 8;
                if (!bits_of(&s, 1)) continue;
                for (n = 0; n < (k < 6 ? 16u : 64u); n++) {
                    if (next) next = (last + se_of(&s) + 256) & 255;
                    if (next) last = next;
                }
            }
    }
    ue_of(&s);
    k = ue_of(&s);
    if (k == 0) {
        ue_of(&s);
    } else if (k == 1) {
        bits_of(&s, 1);
        se_of(&s);
        se_of(&s);
        for (n = ue_of(&s); n && n < 256; n--) se_of(&s);
    }
    ue_of(&s);
    bits_of(&s, 1);
    w = (ue_of(&s) + 1) * 16;
    h = (ue_of(&s) + 1) * 16;
    whole = bits_of(&s, 1);                   /* frame_mbs_only_flag: else a field's lines, and the frame has two of them */
    if (!whole) bits_of(&s, 1), h *= 2;
    bits_of(&s, 1);
    if (bits_of(&s, 1)) for (k = 0; k < 4; k++) off[k] = ue_of(&s);
    off[0] = (off[0] + off[1]) * (chroma == 1 || chroma == 2 ? 2 : 1);
    off[2] = (off[2] + off[3]) * (chroma == 1 ? 2 : 1) * (whole ? 1 : 2);
    if (s.at <= s.n * 8 && w <= 8192 && h <= 8192 && off[0] < w && off[2] < h) *shown_w = w - off[0], *shown_h = h - off[2];
    if (!bits_of(&s, 1)) return 2;
    if (bits_of(&s, 1) && bits_of(&s, 8) == 255) bits_of(&s, 32);
    if (bits_of(&s, 1)) bits_of(&s, 1);
    if (!bits_of(&s, 1)) return 2;
    bits_of(&s, 4);
    if (!bits_of(&s, 1)) return 2;
    bits_of(&s, 16);
    k = bits_of(&s, 8);
    return s.at <= s.n * 8 ? (int)k : 2;
}

/* -------------------------------------------------------------------------------------------------------- the decoder */

typedef struct omx_decoder {
    OMX_HANDLETYPE h;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    pthread_t worker;
    bool worker_up, quit;
    volatile bool up;                          /* it has been opened */
    OMX_BUFFERHEADERTYPE *in[MAX_BUFFERS], *out[MAX_BUFFERS];
    int nin, nout;
    int in_free[MAX_BUFFERS], nin_free;
    int filled[MAX_BUFFERS], nfilled;          /* output buffers the component gave back, for the worker, in that order */
    int out_with_component;                    /* output buffers the component holds */
    int state;                                 /* the last state reached; -1 before */
    int port_cmd;                              /* the last port command done, -1 none */
    int flushed;                               /* flush commands done */
    bool port_changed, reconfiguring, eos, failed;
    bool eos_out;                              /* the output buffer flagged EOS taken out by the worker: every picture before it queued */
    unsigned width, height, stride, lines, crop_x, crop_y, crop_w, crop_h;
    bool tiles;                                /* its pictures are in tiles, not in plain rows */
    unsigned out_size;
    omx_picture *head, *tail;
    int npictures, fed, gave;                  /* pictures waiting; access units taken; pictures made of them */
    int matrix;                                /* its colours', as its stream says (sps_read); 0 not said yet */
    unsigned shown_w, shown_h;                 /* its pictures', as the stream says; 0 not said yet */
    player_vpool *pool;                        /* video.c's, of its pictures */
    FILE *dumped;
    struct omx_decoder *other;                 /* the next of all that are open (g_all) */
} omx_decoder;

static pthread_mutex_t g_all_lock = PTHREAD_MUTEX_INITIALIZER;
static omx_decoder *g_all;
/*
 * How the phone's decoder does. One that fails before it has made ten pictures is, on a Passport, followed by others that do (hardware error 80001009, half of them within a tenth of a second): none is
 * opened for a while then, each time for longer, and FFmpeg decodes, which that phone does with ease. One that fails in the middle of a video had, as a rule, only that video to blame: another may be had
 * at once, and this video has it back at a key frame some seconds later.
 */
static volatile int g_bad;                     /* such failures in a row */
static volatile long g_bad_until, g_refused_until;     /* now_s: not opened before; not asked for again at a key frame before */
static volatile bool g_ending;                 /* the process ends: what is open is given back (player_omx_end) */

static long now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)t.tv_sec + 1;
}

static OMX_ERRORTYPE on_event(OMX_HANDLETYPE c, OMX_PTR app, OMX_EVENTTYPE e, OMX_U32 d1, OMX_U32 d2, OMX_PTR data)
{
    omx_decoder *d = (omx_decoder *)app;
    (void)c;
    (void)data;
    pthread_mutex_lock(&d->lock);
    if (e == OMX_EventCmdComplete && d1 == OMX_CommandStateSet) d->state = (int)d2;
    else if (e == OMX_EventCmdComplete && (d1 == OMX_CommandPortDisable || d1 == OMX_CommandPortEnable)) d->port_cmd = (int)d1;
    else if (e == OMX_EventCmdComplete && d1 == OMX_CommandFlush) d->flushed++;
    else if (e == OMX_EventPortSettingsChanged && (d1 == 1 || d1 == OMX_ALL)) d->port_changed = true;
    else if (e == OMX_EventError) {
        player_log("omx: the decoder said error %x (%x)", (unsigned)d1, (unsigned)d2);
        if ((OMX_ERRORTYPE)d1 != OMX_ErrorStreamCorrupt) d->failed = true;
    }
    pthread_cond_broadcast(&d->cond);
    pthread_mutex_unlock(&d->lock);
    return OMX_ErrorNone;
}

static OMX_ERRORTYPE on_empty(OMX_HANDLETYPE c, OMX_PTR app, OMX_BUFFERHEADERTYPE *b)
{
    omx_decoder *d = (omx_decoder *)app;
    int i;
    (void)c;
    pthread_mutex_lock(&d->lock);
    for (i = 0; i < d->nin; i++)
        if (d->in[i] == b) d->in_free[d->nin_free++] = i;
    pthread_cond_broadcast(&d->cond);
    pthread_mutex_unlock(&d->lock);
    return OMX_ErrorNone;
}

static OMX_ERRORTYPE on_fill(OMX_HANDLETYPE c, OMX_PTR app, OMX_BUFFERHEADERTYPE *b)
{
    omx_decoder *d = (omx_decoder *)app;
    int i;
    (void)c;
    pthread_mutex_lock(&d->lock);
    for (i = 0; i < d->nout; i++)
        if (d->out[i] == b) {
            d->filled[d->nfilled++] = i;
            d->out_with_component--;
        }
    pthread_cond_broadcast(&d->cond);
    pthread_mutex_unlock(&d->lock);
    return OMX_ErrorNone;
}

static bool state_set(omx_decoder *d, OMX_STATETYPE s)
{
    bool ok;
    if (OMX_SendCommand(d->h, OMX_CommandStateSet, s, NULL) != OMX_ErrorNone) return false;
    pthread_mutex_lock(&d->lock);
    ok = WAIT_FOR(d, d->state == (int)s, 3000);
    pthread_mutex_unlock(&d->lock);
    return ok;
}

static void port_def(omx_decoder *d, int port, OMX_PARAM_PORTDEFINITIONTYPE *p)
{
    INIT(*p);
    p->nPortIndex = (OMX_U32)port;
    OMX_GetParameter(d->h, OMX_IndexParamPortDefinition, p);
}

/* Pictures this does not read were given once: no decoder of the phone's is opened after it. */
static volatile bool g_unread;

/* The output port's picture as the component says it now: its size, its layout, what of it is shown. False: laid out in a way this does not read. */
static bool out_shape(omx_decoder *d)
{
    unsigned colour;
    OMX_PARAM_PORTDEFINITIONTYPE p;
    OMX_CONFIG_RECTTYPE crop;
    port_def(d, 1, &p);
    d->width = p.format.video.nFrameWidth;
    d->height = p.format.video.nFrameHeight;
    d->stride = p.format.video.nStride > 0 ? (unsigned)p.format.video.nStride : (d->width + 127) & ~127u;
    d->lines = p.format.video.nSliceHeight ? p.format.video.nSliceHeight : (d->height + 31) & ~31u;
    d->out_size = p.nBufferSize;
    d->crop_x = d->crop_y = 0;
    d->crop_w = d->width;
    d->crop_h = d->height;
    INIT(crop);
    crop.nPortIndex = 1;
    if (OMX_GetConfig(d->h, OMX_IndexConfigCommonOutputCrop, &crop) == OMX_ErrorNone && crop.nWidth > 0 && crop.nHeight > 0 &&
        crop.nLeft + crop.nWidth <= d->width && crop.nTop + crop.nHeight <= d->height) {
        d->crop_x = (unsigned)crop.nLeft & ~1u;
        d->crop_y = (unsigned)crop.nTop & ~1u;
        d->crop_w = crop.nWidth;
        d->crop_h = crop.nHeight;
    }
    /*
     * (MSM8974's says its pictures as they are coded, a multiple of 16 on each side, and that all of it is shown: a film of
     * 1920x1080 had eight lines more, 1920x1088, on a Passport. The stream knows better.)
     */
    pthread_mutex_lock(&d->lock);
    if (d->shown_w && d->crop_w > d->shown_w && d->crop_w - d->shown_w < 16) d->crop_w = d->shown_w;
    if (d->shown_h && d->crop_h > d->shown_h && d->crop_h - d->shown_h < 32) d->crop_h = d->shown_h;
    pthread_mutex_unlock(&d->lock);
    colour = (unsigned)p.format.video.eColorFormat;
    d->tiles = colour == OMX_TILED_NV12;
    player_log("omx: pictures %ux%u (shown %ux%u at %u,%u), rows of %u bytes, %u lines, %d buffers of %u bytes, %s (colour %x)", d->width, d->height,
               d->crop_w, d->crop_h, d->crop_x, d->crop_y, d->stride, d->lines, (int)p.nBufferCountActual, d->out_size, d->tiles ? "in tiles" : "in plain rows", colour);
    if (!d->tiles && colour != OMX_COLOR_FormatYUV420PackedSemiPlanar && colour != OMX_COLOR_FormatYUV420SemiPlanar && colour != OMX_PLAIN_NV12_32M) {
        player_log("omx: that is a way of laying them out this does not read: FFmpeg decodes");
        g_unread = true;
    } else if (bytes_read(d->tiles, d->stride, d->lines, d->crop_y + d->crop_h) > d->out_size) {
        player_log("omx: %u bytes would be read of a buffer of %u: FFmpeg decodes", (unsigned)bytes_read(d->tiles, d->stride, d->lines, d->crop_y + d->crop_h), d->out_size);
        g_unread = true;
    }
    return !g_unread;
}

static bool out_alloc(omx_decoder *d)
{
    OMX_PARAM_PORTDEFINITIONTYPE p;
    int i;
    port_def(d, 1, &p);
    d->nout = (int)(p.nBufferCountActual < MAX_BUFFERS ? p.nBufferCountActual : MAX_BUFFERS);
    for (i = 0; i < d->nout; i++)
        if (OMX_AllocateBuffer(d->h, &d->out[i], 1, d, p.nBufferSize) != OMX_ErrorNone) {
            player_log("omx: output buffer %d of %u bytes not had", i, (unsigned)p.nBufferSize);
            d->nout = i;
            return false;
        }
    return true;
}

static void out_give_all(omx_decoder *d)
{
    int i;
    pthread_mutex_lock(&d->lock);
    d->out_with_component += d->nout;
    pthread_mutex_unlock(&d->lock);
    for (i = 0; i < d->nout; i++) OMX_FillThisBuffer(d->h, d->out[i]);
}

/* A filled output buffer as a plain NV12 picture, where the display and the graphics processor have it (video.c) or in the shell's memory, queued for the app. */
static void picture_of(omx_decoder *d, OMX_BUFFERHEADERTYPE *b)
{
    unsigned w = d->crop_w & ~1u, h = d->crop_h & ~1u;
    const size_t luma_size = chroma_at(d->tiles, d->stride, d->lines);
    omx_picture *p;
    uint8_t *full_y, *full_c;
    const uint8_t *src = b->pBuffer + b->nOffset;
    if (!w || !h || d->failed) return;
    /* (Tiles: a picture is there with all its lines. And nothing is read behind the buffer's end, whatever the component said of its pictures.) */
    if (d->tiles && b->nFilledLen < luma_size + (size_t)d->stride * d->lines / 2) return;
    if (b->nOffset + bytes_read(d->tiles, d->stride, d->lines, d->crop_y + h) > b->nAllocLen) return;
    p = (omx_picture *)calloc(1, sizeof(*p));
    if (!p) return;
    /* (the whole picture untiled, then its shown part, where the decoder crops: most streams it is all of it) */
    if (!d->crop_x && !d->crop_y && (p->frame = player_video_new(&d->pool, (int)w, (int)h)) && player_video_is_709(d->matrix, (int)w, (int)h)) {
        if (d->tiles) untile_709(src, d->stride, d->lines, p->frame, w, h);
        else rows_709(src, d->stride, d->lines, p->frame, w, h);
    } else if (!d->tiles) {
        uint8_t *to_y, *to_c;
        unsigned to = w;
        if (p->frame) {
            to_y = p->frame->luma;
            to_c = p->frame->chroma;
            to = (unsigned)p->frame->stride;
        } else {
            to_y = p->mem = player_frame_mem((size_t)w * h * 3 / 2);
            if (!p->mem) { free(p); return; }
            to_c = to_y + (size_t)w * h;
        }
        rows_of(src + (size_t)d->crop_y * d->stride + d->crop_x, d->stride, to_y, to, w, h);
        rows_of(src + luma_size + (size_t)(d->crop_y / 2) * d->stride + d->crop_x, d->stride, to_c, to, w, h / 2);
    } else if (p->frame) {
        untile(src, d->stride, d->lines, p->frame->luma, (unsigned)p->frame->stride, w, h);
        untile(src + luma_size, d->stride, d->lines / 2, p->frame->chroma, (unsigned)p->frame->stride, w, h / 2);
    } else if (!d->crop_x && !d->crop_y) {
        p->mem = player_frame_mem((size_t)w * h * 3 / 2);
        if (!p->mem) { free(p); return; }
        untile(src, d->stride, d->lines, p->mem, w, w, h);
        untile(src + luma_size, d->stride, d->lines / 2, p->mem + (size_t)w * h, w, w, h / 2);
    } else {
        unsigned fw = d->width, fh = d->height, y;
        full_y = player_frame_mem((size_t)fw * fh * 3 / 2);
        p->mem = player_frame_mem((size_t)w * h * 3 / 2);
        if (!full_y || !p->mem) { player_frame_free(full_y); player_frame_free(p->mem); free(p); return; }
        full_c = full_y + (size_t)fw * fh;
        untile(src, d->stride, d->lines, full_y, fw, fw, fh);
        untile(src + luma_size, d->stride, d->lines / 2, full_c, fw, fw, fh / 2);
        for (y = 0; y < h; y++) memcpy(p->mem + (size_t)y * w, full_y + (size_t)(y + d->crop_y) * fw + d->crop_x, w);
        for (y = 0; y < h / 2; y++) memcpy(p->mem + (size_t)w * h + (size_t)y * w, full_c + (size_t)(y + d->crop_y / 2) * fw + d->crop_x, w);
        player_frame_free(full_y);
    }
    p->pic.width = (int)w;
    p->pic.height = (int)h;
    if (p->frame) {
        p->pic.format = MEGLER_CODEC_GPU;
    } else {
        p->pic.format = MEGLER_CODEC_NV12;
        p->pic.data = p->mem;
        p->pic.chroma = p->mem + (size_t)w * h;
        p->pic.stride = p->pic.chroma_stride = (int)w;
    }
    p->pic.time_us = b->nTimeStamp;
    pthread_mutex_lock(&d->lock);
    if (d->tail) d->tail->next = p;
    else d->head = p;
    d->tail = p;
    d->npictures++;
    pthread_mutex_unlock(&d->lock);
    if (++d->gave == 30) g_bad = 0;
}

/* The output port made anew for a new picture size: disabled, its buffers freed, enabled with buffers of the new size. */
static void reconfigure(omx_decoder *d)
{
    int i;
    pthread_mutex_lock(&d->lock);
    d->reconfiguring = true;
    d->port_cmd = -1;
    pthread_mutex_unlock(&d->lock);
    OMX_SendCommand(d->h, OMX_CommandPortDisable, 1, NULL);
    /* (the buffers the component still holds come back first, as it disables the port) */
    pthread_mutex_lock(&d->lock);
    WAIT_FOR(d, d->out_with_component <= 0, 2000);
    d->nfilled = 0;
    pthread_mutex_unlock(&d->lock);
    for (i = 0; i < d->nout; i++) OMX_FreeBuffer(d->h, 1, d->out[i]);
    d->nout = 0;
    pthread_mutex_lock(&d->lock);
    WAIT_FOR(d, d->port_cmd == OMX_CommandPortDisable, 2000);
    d->port_cmd = -1;
    d->out_with_component = 0;
    pthread_mutex_unlock(&d->lock);
    if (!out_shape(d)) d->failed = true;       /* (codec.c opens another at the next key frame: FFmpeg's, for this one's kind is not opened again) */
    OMX_SendCommand(d->h, OMX_CommandPortEnable, 1, NULL);
    out_alloc(d);
    pthread_mutex_lock(&d->lock);
    WAIT_FOR(d, d->port_cmd == OMX_CommandPortEnable, 2000);
    d->port_cmd = -1;
    d->reconfiguring = false;
    pthread_mutex_unlock(&d->lock);
    out_give_all(d);
}

/*
 * A thread of the decoder's goes on as the app's UI thread does, for the pictures wait for nothing else. Made as whoever opened the decoder, it was one of two hundred that take what is left:
 * TikTok Lite's first decoder, asked for in the midst of the app's start, was up after 5 to 11 s in place of 0.3, and the app had given it up by then, for good: its videos were its own
 * program's from then on, 8 frames a second. The threads the phone's component makes for itself are made as the one that opens it.
 */
static void as_the_display(void)
{
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 13;
    pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
}

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)(t.tv_sec % 1000000) * 1000 + t.tv_nsec / 1000000;
}

static void *worker_main(void *arg)
{
    omx_decoder *d = (omx_decoder *)arg;
    as_the_display();
    pthread_mutex_lock(&d->lock);
    while (!d->quit && !g_ending) {
        if (d->port_changed && !d->reconfiguring) {
            d->port_changed = false;
            pthread_mutex_unlock(&d->lock);
            reconfigure(d);
            pthread_mutex_lock(&d->lock);
            continue;
        }
        if (d->nfilled && !d->reconfiguring) {
            /* (the oldest first: pictures in the order the component gave them, its EOS after them all) */
            OMX_BUFFERHEADERTYPE *b = d->out[d->filled[0]];
            memmove(d->filled, d->filled + 1, sizeof(d->filled[0]) * (size_t)--d->nfilled);
            bool give_back = !d->port_changed;
            pthread_mutex_unlock(&d->lock);
            if (b->nFilledLen) picture_of(d, b);
            if (b->nFlags & OMX_BUFFERFLAG_EOS) {
                pthread_mutex_lock(&d->lock);
                d->eos = d->eos_out = true;
                pthread_cond_broadcast(&d->cond);
                pthread_mutex_unlock(&d->lock);
            }
            if (give_back) {
                pthread_mutex_lock(&d->lock);
                d->out_with_component++;
                pthread_mutex_unlock(&d->lock);
                b->nFilledLen = 0;
                b->nFlags = 0;
                OMX_FillThisBuffer(d->h, b);
            }
            pthread_mutex_lock(&d->lock);
            continue;
        }
        pthread_cond_wait(&d->cond, &d->lock);
    }
    pthread_mutex_unlock(&d->lock);
    return NULL;
}

static void close_decoder(omx_decoder *d);

/* (By a thread of its own, player_omx_ask.) */
static omx_decoder *open_decoder(const megler_codec_format *fmt)
{
    OMX_CALLBACKTYPE cb = { on_event, on_empty, on_fill };
    OMX_PARAM_PORTDEFINITIONTYPE in, out;
    const long from = now_ms();
    omx_decoder *d;
    int i;
    d = (omx_decoder *)calloc(1, sizeof(*d));
    if (!d) return NULL;
    pthread_mutex_init(&d->lock, NULL);
    pthread_cond_init(&d->cond, NULL);
    d->state = -1;
    d->port_cmd = -1;
    if (p_get(&d->h, (OMX_STRING) "OMX.qcom.video.decoder.avc", d, &cb) != OMX_ErrorNone || !d->h) {
        player_log("omx: the phone's H.264 decoder not had (another app or player may hold it): FFmpeg decodes");
        g_refused_until = now_s() + 10;
        free(d);
        return NULL;
    }
    pthread_mutex_lock(&g_all_lock);
    d->other = g_all;
    g_all = d;
    pthread_mutex_unlock(&g_all_lock);
    port_def(d, 0, &in);
    in.format.video.nFrameWidth = fmt->width > 0 ? (OMX_U32)fmt->width : 1280;
    in.format.video.nFrameHeight = fmt->height > 0 ? (OMX_U32)fmt->height : 720;
    in.format.video.eCompressionFormat = OMX_VIDEO_CodingAVC;
    OMX_SetParameter(d->h, OMX_IndexParamPortDefinition, &in);
    port_def(d, 0, &in);
    port_def(d, 1, &out);
    out.format.video.nFrameWidth = in.format.video.nFrameWidth;
    out.format.video.nFrameHeight = in.format.video.nFrameHeight;
    OMX_SetParameter(d->h, OMX_IndexParamPortDefinition, &out);
    if (!out_shape(d)) {
        close_decoder(d);
        return NULL;
    }
    if (OMX_SendCommand(d->h, OMX_CommandStateSet, OMX_StateIdle, NULL) != OMX_ErrorNone) {
        player_log("omx: the decoder did not go to Idle: FFmpeg decodes");
        close_decoder(d);
        return NULL;
    }
    d->nin = (int)(in.nBufferCountActual < MAX_BUFFERS ? in.nBufferCountActual : MAX_BUFFERS);
    for (i = 0; i < d->nin; i++) {
        if (OMX_AllocateBuffer(d->h, &d->in[i], 0, d, in.nBufferSize) != OMX_ErrorNone) {
            d->nin = i;
            break;
        }
        d->in_free[d->nin_free++] = i;
    }
    if (!d->nin || !out_alloc(d)) {
        player_log("omx: the decoder's buffers not had: FFmpeg decodes");
        close_decoder(d);
        return NULL;
    }
    pthread_mutex_lock(&d->lock);
    if (!WAIT_FOR(d, d->state == OMX_StateIdle, 3000)) {
        pthread_mutex_unlock(&d->lock);
        player_log("omx: the decoder did not reach Idle (its resources taken?): FFmpeg decodes");
        close_decoder(d);
        return NULL;
    }
    pthread_mutex_unlock(&d->lock);
    if (!state_set(d, OMX_StateExecuting)) {
        player_log("omx: the decoder did not reach Executing: FFmpeg decodes");
        close_decoder(d);
        return NULL;
    }
    d->worker_up = pthread_create(&d->worker, NULL, worker_main, d) == 0;
    pthread_setname_np(d->worker, "omx decoder");
    out_give_all(d);
    player_log("omx: the phone's H.264 decoder up, %ux%u asked, %d input buffers of %u bytes, in %ld ms", (unsigned)in.format.video.nFrameWidth,
               (unsigned)in.format.video.nFrameHeight, d->nin, (unsigned)in.nBufferSize, now_ms() - from);
    if (fmt->config && fmt->config_size) player_omx_push(d, fmt->config, fmt->config_size, 0, true);
    return d;
}

bool player_own_flag(const char *name)
{
    char path[1100];
    struct stat st;
    snprintf(path, sizeof(path), "%s/flags/%s", g_player.data_dir, name);
    return stat(path, &st) == 0;
}

/*
 * Two flags in the app's folder. omx-dump: every access unit as it comes, one behind the other, into omx-<decoder>.h264 there; what it was fed is looked at so.
 * omx-fail: each decoder fails at its hundredth, as a broken stream made one (codec.c makes another then).
 */
static void dump(omx_decoder *d, const uint8_t *data, size_t size)
{
    static int on = -1, fails, decoders;
    char path[1100];
    if (on < 0) on = player_own_flag("omx-dump"), fails = player_own_flag("omx-fail");
    if (fails && d->fed == 100) d->failed = true;
    if (!on) return;
    if (!d->dumped) {
        snprintf(path, sizeof(path), "%s/omx-%d.h264", g_player.data_dir, ++decoders);
        d->dumped = fopen(path, "wb");
    }
    if (d->dumped) {
        fwrite(data, 1, size, d->dumped);
        fflush(d->dumped);
    }
}

/* An access unit (or the codec's configuration) into input buffers, a piece per buffer where it is larger than one. */
bool player_omx_push(void *dec, const uint8_t *data, size_t size, int64_t time_us, bool config)
{
    omx_decoder *d = (omx_decoder *)dec;
    size_t at = 0;
    unsigned shown_w = 0, shown_h = 0;
    int matrix;
    if (g_ending) return true;                 /* (and shows nothing) */
    dump(d, data, size);
    if ((matrix = sps_read(data, size, &shown_w, &shown_h)) >= 0 && (matrix != d->matrix || shown_w != d->shown_w || shown_h != d->shown_h)) {
        pthread_mutex_lock(&d->lock);
        d->matrix = matrix;
        d->shown_w = shown_w;
        d->shown_h = shown_h;
        pthread_mutex_unlock(&d->lock);
        player_log("omx: the stream's pictures are %ux%u, its colours: %s", shown_w, shown_h, matrix == 1 ? "BT.709" : matrix == 5 || matrix == 6 ? "BT.601" : "not said, taken by the picture's size");
    }
    do {
        OMX_BUFFERHEADERTYPE *b;
        size_t n;
        pthread_mutex_lock(&d->lock);
        if (!WAIT_FOR(d, d->nin_free > 0 || d->failed || g_ending, 1000) || d->failed) {
            pthread_mutex_unlock(&d->lock);
            if (!d->failed) player_log("omx: the decoder has taken nothing for a second, %d access units and %d pictures after its beginning", d->fed, d->gave);
            return g_ending;
        }
        if (g_ending) {
            pthread_mutex_unlock(&d->lock);
            return true;
        }
        b = d->in[d->in_free[--d->nin_free]];
        pthread_mutex_unlock(&d->lock);
        n = size - at < b->nAllocLen ? size - at : b->nAllocLen;
        memcpy(b->pBuffer, data + at, n);
        b->nOffset = 0;
        b->nFilledLen = (OMX_U32)n;
        b->nTimeStamp = time_us;
        at += n;
        b->nFlags = (at == size ? OMX_BUFFERFLAG_ENDOFFRAME : 0) | (config ? OMX_BUFFERFLAG_CODECCONFIG : 0);
        OMX_EmptyThisBuffer(d->h, b);
    } while (at < size);
    d->fed++;
    return true;
}

bool player_omx_drain(void *dec)
{
    omx_decoder *d = (omx_decoder *)dec;
    OMX_BUFFERHEADERTYPE *b;
    bool out;
    if (g_ending) return true;
    pthread_mutex_lock(&d->lock);
    if (!WAIT_FOR(d, d->nin_free > 0 || d->failed, 1000) || d->failed) {
        pthread_mutex_unlock(&d->lock);
        return false;
    }
    b = d->in[d->in_free[--d->nin_free]];
    d->eos = d->eos_out = false;
    pthread_mutex_unlock(&d->lock);
    b->nOffset = 0;
    b->nFilledLen = 0;
    b->nFlags = OMX_BUFFERFLAG_EOS;
    OMX_EmptyThisBuffer(d->h, b);
    /* (what is left in it comes out before its EOS, the output buffer flagged so: waited for until the worker has taken it out,
       every picture before it queued, as FFmpeg's drain gives everything at once -- the component's own EOS event came before
       the last pictures were, and the stream's last three were lost) */
    pthread_mutex_lock(&d->lock);
    WAIT_FOR(d, d->eos_out || d->failed || g_ending, 2000);
    out = d->eos_out;
    pthread_mutex_unlock(&d->lock);
    if (!out && !d->failed && !g_ending) player_log("omx: the stream's end did not come out in 2 s, %d access units and %d pictures after its beginning", d->fed, d->gave);
    return out || g_ending;
}

void *player_omx_pull(void *dec, megler_codec_picture *out)
{
    omx_decoder *d = (omx_decoder *)dec;
    omx_picture *p;
    pthread_mutex_lock(&d->lock);
    p = d->head;
    if (p) {
        d->head = p->next;
        if (!d->head) d->tail = NULL;
        d->npictures--;
    }
    pthread_mutex_unlock(&d->lock);
    if (!p) return NULL;
    *out = p->pic;
    return p;
}

void player_omx_release(void *pic)
{
    omx_picture *p = (omx_picture *)pic;
    if (!p) return;
    if (p->frame) player_video_release(p->frame);
    else player_frame_free(p->mem);
    free(p);
}

static void drop_pictures(omx_decoder *d)
{
    omx_picture *p;
    pthread_mutex_lock(&d->lock);
    p = d->head;
    d->head = d->tail = NULL;
    d->npictures = 0;
    pthread_mutex_unlock(&d->lock);
    while (p) {
        omx_picture *n = p->next;
        player_omx_release(p);
        p = n;
    }
}

/* Everything queued let go (a seek): both ports flushed, the output buffers given back to it again. */
void player_omx_flush(void *dec)
{
    omx_decoder *d = (omx_decoder *)dec;
    if (d->failed) {
        drop_pictures(d);
        return;
    }
    pthread_mutex_lock(&d->lock);
    d->flushed = 0;
    pthread_mutex_unlock(&d->lock);
    OMX_SendCommand(d->h, OMX_CommandFlush, OMX_ALL, NULL);
    pthread_mutex_lock(&d->lock);
    if (!WAIT_FOR(d, d->flushed >= 2 || d->failed || g_ending, 1000)) {
        player_log("omx: the decoder has not let go of what it had in a second, asked to");
        d->failed = true;
    }
    d->eos = d->eos_out = false;
    pthread_mutex_unlock(&d->lock);
    drop_pictures(d);
}

bool player_omx_failed(void *dec) { return ((omx_decoder *)dec)->failed; }

/* ------------------------------------------------------------------------------------------ the phone asked beside the app */

/*
 * The phone's video service may stand for as long as it likes. On a Passport a decoder that had failed was closed after 38 s; the next one's OMX_GetHandle waited for that, and the decoder it gave
 * then never came up. The app's codec thread stood in it, and so did that of each later video, until YouTube was closed (0.1.0.83, a tester's log of 2026-12-29, both of its runs). So a decoder is
 * opened, and closed, by a thread of its own, and whoever plays a video waits for that no longer than a moment, if at all. While such a thread stands nothing more is asked of the service, nor for ten
 * minutes after one that stood for long: FFmpeg decodes.
 */
#define MOMENT_MS 1500
#define COMES_MS 3000                          /* for one that is just being opened: a Passport took 1.6 to 2.2 s for 3 of 11 of YouTube's videos, and they played */
#define STANDS_S 3                             /* one that takes longer is not waited for by the next */
#define STOOD_LONG_S 8
#define STOOD_REST_S 600

typedef struct asked {
    megler_codec_format fmt;                   /* (its configuration a copy) */
    omx_decoder *d;                            /* what came of it, or what is to be closed */
    bool over, left;                           /* it is done; nobody waits for it: its thread lets go of all this */
} asked;
static struct { pthread_mutex_t lock; pthread_cond_t cond; } g_ask = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER };
static volatile int g_asking;                  /* such threads now. Under g_ask.lock */
static volatile long g_asking_since;           /* now_s, as the first of them began */
static volatile long g_stood_until;            /* now_s, until when nothing is asked */

static bool service_stands(void) { return now_s() < g_stood_until || (g_asking > 0 && now_s() - g_asking_since >= STANDS_S); }

/*
 * An app that cannot end. A thread that waits for the answer of a server of QNX's waits for it through the end of its process, and the process stays for as long, with all it has. On a Passport the service
 * did not answer YouTube's first video at all, nor anybody after it until the phone was started anew (its logs of 0.1.0.84): YouTube was closed and 519 MB of the phone's memory were gone, Crunchyroll
 * took 200 more the same way, and what was left was too little for any app. Reddit, Instagram, Spotify, Snapchat, Firefox and others were each ended by the phone some ten seconds after their start.
 *
 * So the app gives its memory back itself before it ends (player_omx_leave), and it says so to the others, in the folder they share: a note of the process's number, with the time since the phone's start
 * and the time of day. For as long as that process is there the service does not answer, and nobody asks it: FFmpeg decodes. Where the process is gone, or the phone was started again, the note goes.
 */
#ifndef STANDS_FOLDER
#define STANDS_FOLDER "/accounts/1000/shared/misc/megler/omx"
#endif
#define STANDS_NOTED_S 15                      /* it may still come: one was closed after 38 s */

/* (Under g_ask.lock: it is taken back as the last such thread is done.) */
static void stands_note(bool on)
{
    static volatile bool noted;
    char path[200];
    FILE *f;
    if (noted == on) return;
    noted = on;
    snprintf(path, sizeof(path), "%s/stands-%d", STANDS_FOLDER, (int)getpid());
    if (!on) {
        unlink(path);
        return;
    }
    mkdir(STANDS_FOLDER, 0777);
    chmod(STANDS_FOLDER, 0777);
    f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%ld %lld\n", now_s(), (long long)time(NULL));
    fclose(f);
    player_log("omx: the phone's video service has not answered for %ld s: the other apps are told not to ask it", g_asking > 0 ? now_s() - g_asking_since : 0L);
}

/* Whether another app's process stands in the service. (Looked at again after ten seconds at the soonest.) */
static bool stands_elsewhere(void)
{
    static volatile long looked = -1000;
    static volatile bool is;
    const long now = now_s();
    struct dirent *e;
    bool any = false;
    DIR *d;
    if (now - looked < 10) return is;
    looked = now;
    d = opendir(STANDS_FOLDER);
    while (d && (e = readdir(d)) != NULL) {
        char path[400];
        long long day = 0;
        long up = 0;
        int pid = 0, n = 0;
        FILE *f;
        if (sscanf(e->d_name, "stands-%d", &pid) != 1 || pid <= 0 || pid == (int)getpid()) continue;
        snprintf(path, sizeof(path), "%s/%s", STANDS_FOLDER, e->d_name);
        f = fopen(path, "r");
        if (f) {
            n = fscanf(f, "%ld %lld", &up, &day);
            fclose(f);
        }
        /* (The phone was started again where its clock says less than it did, or where more or less time has passed by it than by the day's.) */
        if (n != 2 || now < up || llabs((long long)time(NULL) - day - (now - up)) > 300 || (kill(pid, 0) != 0 && errno == ESRCH)) unlink(path);
        else any = true;
    }
    if (d) closedir(d);
    if (any && !is) player_log("omx: the phone's video service does not answer another app, which cannot end for it: it is not asked, FFmpeg decodes");
    is = any;
    return any;
}

static void asked_free(asked *a)
{
    free((void *)(uintptr_t)a->fmt.config);
    free(a);
}

/* It took so long. (Said before the thread counts as done, so that nobody asks in between.) */
static void took_long(long took, const char *what)
{
    if (took < STOOD_LONG_S) return;
    g_stood_until = now_s() + STOOD_REST_S;
    player_log("omx: the phone's video service took %ld s to %s a decoder: it is not asked for %d minutes, FFmpeg decodes", took, what, STOOD_REST_S / 60);
}

/* The thread's work is done, `d` what came of it. Under g_ask.lock, still held as this returns. True: nobody waits for it, nor will ask: the thread lets go of `a`. */
static bool asked_over(asked *a, omx_decoder *d)
{
    a->d = d;
    a->over = true;
    if (--g_asking <= 0) stands_note(false);
    pthread_cond_broadcast(&g_ask.cond);
    return a->left;
}

static bool asks(asked *a, void *(*run)(void *))
{
    pthread_attr_t attr;
    pthread_t t;
    bool runs;
    pthread_mutex_lock(&g_ask.lock);
    /* (First the time, then that there is one: service_stands looks without the lock.) */
    if (!g_asking) g_asking_since = now_s();
    g_asking++;
    pthread_mutex_unlock(&g_ask.lock);
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 512 * 1024);  /* (the core opens the component's library on it) */
    runs = pthread_create(&t, &attr, run, a) == 0;
    pthread_attr_destroy(&attr);
    if (runs) {
        pthread_setname_np(t, "omx asks");
        pthread_detach(t);
        return true;
    }
    pthread_mutex_lock(&g_ask.lock);
    g_asking--;
    pthread_mutex_unlock(&g_ask.lock);
    return false;
}

static void *ask_main(void *arg)
{
    asked *a = (asked *)arg;
    const long from = now_s();
    omx_decoder *d;
    long took;
    bool left;
    as_the_display();
    d = open_decoder(&a->fmt);
    took = now_s() - from;
    if (d) d->up = true;
    took_long(took, "open");
    pthread_mutex_lock(&g_ask.lock);
    if (d && (a->left || took >= STOOD_LONG_S)) {
        /* (Nobody's: closed before this thread counts as done.) */
        pthread_mutex_unlock(&g_ask.lock);
        player_log("omx: the decoder came up after %ld s, wanted no more", took);
        close_decoder(d);
        d = NULL;
        took_long(now_s() - from - took, "close");
        pthread_mutex_lock(&g_ask.lock);
    }
    left = asked_over(a, d);
    pthread_mutex_unlock(&g_ask.lock);
    if (left) asked_free(a);
    return NULL;
}

/* A decoder of the phone's for this stream, to be there in its own time (player_omx_answered). NULL: it is not to be asked for now. `first`: one that is just being closed, the last video's, is waited for. */
void *player_omx_ask(const megler_codec_format *fmt, bool first)
{
    asked *a;
    if (!player_omx_available() || g_ending || g_unread || now_s() < g_stood_until) return NULL;
    if (now_s() < g_bad_until) {
        if (first) player_log("omx: the phone's H.264 decoder failed %d times in a row, and is not asked for %ld s: FFmpeg decodes", g_bad ? g_bad : 1, g_bad_until - now_s());
        return NULL;
    }
    if (g_asking <= 0 && stands_elsewhere()) return NULL;
    if (g_asking > 0) {
        bool idle = false;
        if (first && !service_stands()) {
            pthread_mutex_lock(&g_ask.lock);
            idle = WAIT_FOR(&g_ask, g_asking <= 0, MOMENT_MS);
            pthread_mutex_unlock(&g_ask.lock);
        }
        if (!idle) {
            if (first) player_log("omx: the phone's video service has another decoder in hand, for %ld s now: FFmpeg decodes", now_s() - g_asking_since);
            pthread_mutex_lock(&g_ask.lock);
            if (g_asking > 0 && now_s() - g_asking_since >= STANDS_NOTED_S) stands_note(true);
            pthread_mutex_unlock(&g_ask.lock);
            return NULL;
        }
    }
    a = (asked *)calloc(1, sizeof(*a));
    if (!a) return NULL;
    a->fmt = *fmt;
    a->fmt.config = NULL;
    if (fmt->config && fmt->config_size) {
        uint8_t *copy = (uint8_t *)malloc(fmt->config_size);
        if (copy) memcpy(copy, fmt->config, fmt->config_size);
        a->fmt.config = copy;
        if (!copy) a->fmt.config_size = 0;
    }
    if (asks(a, ask_main)) return a;
    asked_free(a);
    return NULL;
}

/* Whether it has been answered, within a moment (`wait`) or already: true, and the decoder, or NULL where it was not had. False: it is still to come. */
bool player_omx_answered(void *ask, bool wait, void **dec)
{
    asked *a = (asked *)ask;
    bool over;
    pthread_mutex_lock(&g_ask.lock);
    over = a->over;
    if (!over && wait) over = WAIT_FOR(&g_ask, a->over, COMES_MS);
    pthread_mutex_unlock(&g_ask.lock);
    if (!over) {
        if (wait) player_log("omx: the phone's H.264 decoder is not up in %d s: FFmpeg decodes until it is", COMES_MS / 1000);
        return false;
    }
    *dec = a->d;
    asked_free(a);
    return true;
}

static void leave(omx_decoder *d, bool wait);

/* It is not wanted any more. */
void player_omx_unask(void *ask)
{
    asked *a = (asked *)ask;
    bool over;
    pthread_mutex_lock(&g_ask.lock);
    over = a->over;
    a->left = true;
    pthread_mutex_unlock(&g_ask.lock);
    if (!over) return;                         /* (its thread closes what comes) */
    if (a->d) leave(a->d, false);
    asked_free(a);
}

bool player_omx_well(void)
{
    const long now = now_s();
    return now >= g_bad_until && now >= g_refused_until && now >= g_stood_until && !g_ending && !g_unread && g_asking <= 0 && player_omx_available() && !stands_elsewhere();
}

/*
 * The decoders still open given back to the phone as the process ends. The phone's video service (videoCore) does not hear of a process' end: what it had stays taken,
 * and once some twenty apps had been ended in the middle of a video, OMX_GetHandle answered "insufficient resources" to every app until the phone's next start. Their
 * threads may be anywhere: only the component is let go of, and nobody waits for it longer than a second and a half in all.
 */
static void *end_main(void *over)
{
    omx_decoder *d;
    pthread_mutex_lock(&g_all_lock);
    for (d = g_all; d; d = d->other) {
        int i;
        if (!d->up) continue;                  /* (its thread stands in the core with it: player_omx_end waited for one that does not) */
        pthread_mutex_lock(&d->lock);
        pthread_cond_broadcast(&d->cond);
        pthread_mutex_unlock(&d->lock);
        if (d->state == OMX_StateExecuting && OMX_SendCommand(d->h, OMX_CommandStateSet, OMX_StateIdle, NULL) == OMX_ErrorNone) {
            pthread_mutex_lock(&d->lock);
            WAIT_FOR(d, d->state == OMX_StateIdle, 400);
            pthread_mutex_unlock(&d->lock);
        }
        if (d->state == OMX_StateIdle && OMX_SendCommand(d->h, OMX_CommandStateSet, OMX_StateLoaded, NULL) == OMX_ErrorNone) {
            for (i = 0; i < d->nin; i++) OMX_FreeBuffer(d->h, 0, d->in[i]);
            for (i = 0; i < d->nout; i++) OMX_FreeBuffer(d->h, 1, d->out[i]);
            pthread_mutex_lock(&d->lock);
            WAIT_FOR(d, d->state == OMX_StateLoaded, 400);
            pthread_mutex_unlock(&d->lock);
        }
        p_free(d->h);
    }
    g_all = NULL;
    pthread_mutex_unlock(&g_all_lock);
    player_omxenc_give_back();
    sem_post((sem_t *)over);
    return NULL;
}

void player_omx_end(void)
{
    static sem_t over;
    struct timespec t;
    pthread_t thread;
    int i;
    /* (One that is being closed is no more among them, and is the phone's to have back too.) */
    for (i = 0; i < 20 && g_asking > 0 && !service_stands(); i++) usleep(50000);
    pthread_mutex_lock(&g_ask.lock);
    if (g_asking > 0) stands_note(true);       /* (this process is not gone until it is answered: player_omx_leave) */
    pthread_mutex_unlock(&g_ask.lock);
    if ((!g_all && !player_omxenc_any()) || __sync_lock_test_and_set(&g_ending, true)) return;
    sem_init(&over, 0, 0);
    if (pthread_create(&thread, NULL, end_main, &over) != 0) return;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += 500000000l;
    t.tv_sec += 1 + t.tv_nsec / 1000000000l;
    t.tv_nsec %= 1000000000l;
    if (sem_timedwait(&over, &t) == 0) player_log("omx: the phone's decoders given back, the app ending");
    else player_log("omx: the phone's decoders not given back in a second and a half: the app ends all the same");
}

/*
 * The very last thing the process does, before its _exit: where a thread of ours stands in the service, and the process so cannot end, its memory goes back to the phone first. Every other thread is held
 * where it is, none goes on from here. What is left is the code of the player and its libraries, the threads' stacks and what the phone's drivers mapped by its place in the machine. The files of shared
 * memory are closed, for such memory is there as long as one is open; those of other servers are not: to close one is to ask its server, who may be the one that does not answer.
 */
bool player_omx_stands(void) { return g_asking > 0; }

void player_omx_leave(void)
{
#if defined(__QNXNTO__)
    static procfs_mapinfo maps[6000];          /* (not of the heap, which goes too) */
    const int room = (int)(sizeof(maps) / sizeof(maps[0]));
    int fd, i, n = 0;
    if (g_asking <= 0) return;
    player_log("omx: a thread of the app stands in the phone's video service: the app's memory is given back before its end");
    player_log_flush();
    fd = open("/proc/self/as", O_RDONLY);
    if (fd < 0 || ThreadCtl(_NTO_TCTL_THREADS_HOLD, 0) == -1) return;
    if (devctl(fd, DCMD_PROC_MAPINFO, maps, sizeof(maps), &n) != EOK) return;
    for (i = 3; i < 4096; i++) {
        struct _server_info of;
        if (i != fd && ConnectServerInfo(0, i, &of) == i && of.pid == SYSMGR_PID) close(i);
    }
    for (i = 0; i < n && i < room; i++) {
        if ((maps[i].flags & (MAP_ELF | MAP_STACK | MAP_PHYS)) || (uint64_t)(uintptr_t)&fd - maps[i].vaddr < maps[i].size) continue;
        munmap((void *)(uintptr_t)maps[i].vaddr, (size_t)maps[i].size);
    }
#endif
}

static void close_decoder(omx_decoder *d)
{
    omx_decoder **at;
    int i;
    pthread_mutex_lock(&g_all_lock);
    for (at = &g_all; *at && *at != d; at = &(*at)->other) { }
    if (*at) *at = d->other;
    pthread_mutex_unlock(&g_all_lock);
    if (g_ending) return;                      /* (player_omx_end's, and the process ends) */
    if (d->worker_up) {
        pthread_mutex_lock(&d->lock);
        d->quit = true;
        pthread_cond_broadcast(&d->cond);
        pthread_mutex_unlock(&d->lock);
        pthread_join(d->worker, NULL);
    }
    if (d->state == OMX_StateExecuting) state_set(d, OMX_StateIdle);
    if (d->state == OMX_StateIdle) OMX_SendCommand(d->h, OMX_CommandStateSet, OMX_StateLoaded, NULL);
    for (i = 0; i < d->nin; i++) OMX_FreeBuffer(d->h, 0, d->in[i]);
    for (i = 0; i < d->nout; i++) OMX_FreeBuffer(d->h, 1, d->out[i]);
    pthread_mutex_lock(&d->lock);
    WAIT_FOR(d, d->state == OMX_StateLoaded, 2000);
    pthread_mutex_unlock(&d->lock);
    p_free(d->h);
    if (!d->failed) g_refused_until = 0;       /* (another may be had now) */
    drop_pictures(d);
    player_video_pool_done(&d->pool);
    if (d->dumped) fclose(d->dumped);
    pthread_mutex_destroy(&d->lock);
    pthread_cond_destroy(&d->cond);
    free(d);
}

static void *leave_main(void *arg)
{
    asked *a = (asked *)arg;
    const long from = now_s();
    long took;
    bool left;
    as_the_display();
    close_decoder(a->d);
    took = now_s() - from;
    if (took > 1) player_log("omx: the decoder took %ld s to be closed", took);
    took_long(took, "close");
    pthread_mutex_lock(&g_ask.lock);
    left = asked_over(a, NULL);
    pthread_mutex_unlock(&g_ask.lock);
    if (left) asked_free(a);
    return NULL;
}

/* It is closed by a thread of its own; `wait`: that is waited for, a moment at the most. */
static void leave(omx_decoder *d, bool wait)
{
    asked *a = (asked *)calloc(1, sizeof(*a));
    bool over;
    if (a) {
        a->d = d;
        a->left = !wait;
    }
    if (!a || !asks(a, leave_main)) {
        free(a);
        close_decoder(d);
        return;
    }
    if (!wait) return;
    pthread_mutex_lock(&g_ask.lock);
    over = WAIT_FOR(&g_ask, a->over, MOMENT_MS);
    a->left = true;
    pthread_mutex_unlock(&g_ask.lock);
    if (over) asked_free(a);
}

void player_omx_close(void *dec)
{
    omx_decoder *d = (omx_decoder *)dec;
    player_log("omx: the decoder closed after %d access units, %d pictures", d->fed, d->gave);
    leave(d, !d->failed);
}

/* It has failed, or takes nothing more. (Its pictures were taken out before. One that answers no more is waited for by its closing, three times for seconds.) */
void player_omx_abandon(void *dec)
{
    omx_decoder *d = (omx_decoder *)dec;
    int wait = 0;
    pthread_mutex_lock(&d->lock);
    d->failed = true;
    pthread_cond_broadcast(&d->cond);
    pthread_mutex_unlock(&d->lock);
    if (d->gave < 10) {
        g_bad++;
        wait = g_bad == 1 ? 3 : g_bad == 2 ? 30 : g_bad == 3 ? 120 : 600;
        g_bad_until = now_s() + wait;
    }
    g_refused_until = now_s() + 5;
    player_log("omx: the decoder given up after %d access units, %d pictures; another in %d s at the soonest", d->fed, d->gave, wait);
    player_video_pool_done(&d->pool);
    leave(d, false);
}
