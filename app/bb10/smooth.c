/*
 * Megler on BlackBerry 10: the canvases drawn in memory -- a bitmap's, and the window's where the graphics processor leaves a drawing to them (gpu.c) -- with
 * smooth edges, real strokes, clips by a shape and pictures filtered as they are scaled. The core's tests' stand-in, whose canvases they are, has none of that:
 * it is made to be told by its pixels. What a paint without MEGLER_GFX_ANTI_ALIAS or MEGLER_GFX_FILTER_BITMAP draws stays the stand-in's, as Android has it.
 *
 *   Shapes: raster.c's spans, each laid on by the stand-in's pen: whole rows at once where a pixel is covered whole, so a large round rectangle costs what a
 *   plain one does. An upright rectangle on whole pixels is the stand-in's.
 *   Clips by a path: mg_gfx_standin_smooth_clips, with raster.c's coverage. A round picture made by Canvas.clipPath and drawBitmap was square.
 *   Pictures: each pixel between the four of the picture's nearest to it, within the part drawn of it.
 */
#include "raster.h"
#include "smooth.h"
#include "../../core/tests/mg_gfx_standin.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static megler_gfx_host g_base;

/* ------------------------------------------------------------------------------------------------------------- shapes */

static void pen_span(void *user, int y, int x, int len, uint8_t coverage) { mg_gfx_standin_pen_span((const mg_gfx_standin_pen *)user, y, x, len, coverage); }

/* The path in the paint's way, smooth; false: the stand-in's to draw. */
static bool shape(void *canvas, const float *path, int count, int fill, const megler_gfx_paint *paint, void *shader)
{
    float m[6], b[4];
    int clip[4], box[4];
    mg_gfx_standin_pen pen;
    if (!(paint->flags & MEGLER_GFX_ANTI_ALIAS) || !mg_gfx_standin_matrix(canvas, m)) return false;
    if (!mg_gfx_standin_clip(canvas, clip)) return true;
    player_raster_bounds(path, count, paint, m, b);
    if (!(b[2] > clip[0] && b[0] < clip[2] && b[3] > clip[1] && b[1] < clip[3])) return true;
    if (paint->style == MEGLER_GFX_FILL_AND_STROKE && (shader || paint->color >> 24 != 255 || paint->blend != MEGLER_GFX_BLEND_SRC_OVER)) {
        /* (Where the two meet a colour that shows what is under it is to be laid on once: gathered first.) */
        uint8_t *mask;
        bool ok;
        box[0] = b[0] > clip[0] ? (int)floorf(b[0]) : clip[0];
        box[1] = b[1] > clip[1] ? (int)floorf(b[1]) : clip[1];
        box[2] = b[2] < clip[2] ? (int)ceilf(b[2]) : clip[2];
        box[3] = b[3] < clip[3] ? (int)ceilf(b[3]) : clip[3];
        if (box[2] <= box[0] || box[3] <= box[1]) return true;
        if (!(mask = (uint8_t *)calloc((size_t)(box[2] - box[0]), (size_t)(box[3] - box[1])))) return false;
        ok = player_raster_mask(path, count, fill, paint, m, box, mask, box[2] - box[0]);
        if (ok) mg_gfx_standin_coverage(canvas, mask, box[2] - box[0], box[3] - box[1], box[2] - box[0], box[0], box[1], paint, shader);
        free(mask);
        return ok;
    }
    mg_gfx_standin_pen_begin(&pen, canvas, paint, shader);
    return player_raster(path, count, fill, paint, m, clip, pen_span, &pen);
}

static void MEGLER_CB s_path(void *user, void *canvas, const float *path, int count, int fill, const megler_gfx_paint *paint, void *shader)
{
    if (!shape(canvas, path, count, fill, paint, shader)) g_base.draw_path(user, canvas, path, count, fill, paint, shader);
}

int player_smooth_round(float *o, float l, float t, float r, float b, float rx, float ry)
{
    /* (Clockwise from the top left corner's end, each corner a quarter of an ellipse as a cubic.) */
    const float hw = (r - l) / 2, hh = (b - t) / 2;
    float kx, ky;
    int n = 0;
    if (rx > hw) rx = hw;
    if (ry > hh) ry = hh;
    if (!(rx > 0) || !(ry > 0)) {
        const float p[13] = { MEGLER_GFX_PATH_MOVE, l, t, MEGLER_GFX_PATH_LINE, r, t, MEGLER_GFX_PATH_LINE, r, b, MEGLER_GFX_PATH_LINE, l, b, MEGLER_GFX_PATH_CLOSE };
        memcpy(o, p, sizeof(p));
        return 13;
    }
    kx = rx * 0.4477153f, ky = ry * 0.4477153f;       /* how far from the corner a control point is */
#define P2(v, x, y) (o[n++] = (v), o[n++] = (x), o[n++] = (y))
#define P6(x1, y1, x2, y2, x, y) (o[n++] = MEGLER_GFX_PATH_CUBIC, o[n++] = (x1), o[n++] = (y1), o[n++] = (x2), o[n++] = (y2), o[n++] = (x), o[n++] = (y))
    P2(MEGLER_GFX_PATH_MOVE, l + rx, t);
    if (rx < hw) P2(MEGLER_GFX_PATH_LINE, r - rx, t);
    P6(r - kx, t, r, t + ky, r, t + ry);
    if (ry < hh) P2(MEGLER_GFX_PATH_LINE, r, b - ry);
    P6(r, b - ky, r - kx, b, r - rx, b);
    if (rx < hw) P2(MEGLER_GFX_PATH_LINE, l + rx, b);
    P6(l + kx, b, l, b - ky, l, b - ry);
    if (ry < hh) P2(MEGLER_GFX_PATH_LINE, l, t + ry);
    P6(l, t + ky, l + kx, t, l + rx, t);
#undef P2
#undef P6
    o[n++] = MEGLER_GFX_PATH_CLOSE;
    return n;
}

static void MEGLER_CB s_round(void *user, void *canvas, float l, float t, float r, float b, float rx, float ry, const megler_gfx_paint *paint, void *shader)
{
    float path[PLAYER_ROUND_FLOATS];
    if (!(r > l) || !(b > t) || !shape(canvas, path, player_smooth_round(path, l, t, r, b, rx, ry), MEGLER_GFX_WINDING, paint, shader))
        g_base.draw_round_rect(user, canvas, l, t, r, b, rx, ry, paint, shader);
}

static void MEGLER_CB s_oval(void *user, void *canvas, float l, float t, float r, float b, const megler_gfx_paint *paint, void *shader)
{
    float path[PLAYER_ROUND_FLOATS];
    if (!(r > l) || !(b > t) || !shape(canvas, path, player_smooth_round(path, l, t, r, b, (r - l) / 2, (b - t) / 2), MEGLER_GFX_WINDING, paint, shader))
        g_base.draw_oval(user, canvas, l, t, r, b, paint, shader);
}

static bool whole(float v) { return fabsf(v - floorf(v + 0.5f)) < 1.0f / 64; }

static void MEGLER_CB s_rect(void *user, void *canvas, float l, float t, float r, float b, const megler_gfx_paint *paint, void *shader)
{
    float m[6];
    if ((paint->flags & MEGLER_GFX_ANTI_ALIAS) && r > l && b > t && mg_gfx_standin_matrix(canvas, m)) {
        const bool upright = m[1] == 0 && m[3] == 0;
        if (paint->style != MEGLER_GFX_FILL || !upright || !whole(m[0] * l + m[2]) || !whole(m[0] * r + m[2]) || !whole(m[4] * t + m[5]) || !whole(m[4] * b + m[5])) {
            float path[PLAYER_ROUND_FLOATS];
            if (shape(canvas, path, player_smooth_round(path, l, t, r, b, 0, 0), MEGLER_GFX_WINDING, paint, shader)) return;
        }
    }
    g_base.draw_rect(user, canvas, l, t, r, b, paint, shader);
}

/* A clip's coverage (mg_gfx_standin_smooth_clips). */
static bool cover(const float *path, int count, int fill, const float *m, const int *box, uint8_t *out, int stride, float *bounds)
{
    if (!out) {
        player_raster_bounds(path, count, NULL, m, bounds);
        return true;
    }
    return player_raster_mask(path, count, fill, NULL, m, box, out, stride);
}

/* ----------------------------------------------------------------------------------------------------------- pictures */

/* Between a and b, `f` 256ths of the way: two channels at a time. */
static inline uint32_t between(uint32_t a, uint32_t b, uint32_t f)
{
    const uint32_t rb = ((a & 0x00FF00FFu) * (256 - f) + (b & 0x00FF00FFu) * f + 0x00800080u) >> 8 & 0x00FF00FFu;
    const uint32_t ag = ((a >> 8 & 0x00FF00FFu) * (256 - f) + (b >> 8 & 0x00FF00FFu) * f + 0x00800080u) & 0xFF00FF00u;
    return rb | ag;
}

/*
 * `n` pixels from the point (u, v) of the picture on, by (du, dv) each, in 65536ths of its pixels from the first one's middle: each between the four nearest,
 * none of them outside `part` (left, top, right, bottom, the last ones within).
 */
static void filtered(const megler_gfx_image *im, const int *part, long long u, long long v, long long du, long long dv, int n, uint32_t *out)
{
    const uint8_t *px = (const uint8_t *)im->pixels;
    const size_t stride = (size_t)im->stride;
    int i;
    if (!dv) {
        /* (Upright: two rows of the picture's for all of them, and the first few and last few apart from those that need no look at the edges.) */
        const int y = (int)(v >> 16), y1 = y < part[1] ? part[1] : y > part[3] ? part[3] : y, y2 = y + 1 < part[1] ? part[1] : y + 1 > part[3] ? part[3] : y + 1;
        const uint32_t *a = (const uint32_t *)(const void *)(px + (size_t)y1 * stride), *b = (const uint32_t *)(const void *)(px + (size_t)y2 * stride);
        const uint32_t wy = (uint32_t)(v >> 8 & 255);
        for (i = 0; i < n; i++, u += du) {
            const int x = (int)(u >> 16);
            const uint32_t wx = (uint32_t)(u >> 8 & 255);
            const int x1 = x < part[0] ? part[0] : x > part[2] ? part[2] : x, x2 = x + 1 < part[0] ? part[0] : x + 1 > part[2] ? part[2] : x + 1;
            const uint32_t p = a[x1], q = a[x2], r = b[x1], s = b[x2];
            /* (Four of one colour, as a picture's empty parts and its flat ones are.) */
            out[i] = p == q && p == r && p == s ? p : between(between(p, q, wx), between(r, s, wx), wy);
        }
        return;
    }
    for (i = 0; i < n; i++, u += du, v += dv) {
        const int x = (int)(u >> 16), y = (int)(v >> 16);
        const uint32_t wx = (uint32_t)(u >> 8 & 255), wy = (uint32_t)(v >> 8 & 255);
        const int x1 = x < part[0] ? part[0] : x > part[2] ? part[2] : x, x2 = x + 1 < part[0] ? part[0] : x + 1 > part[2] ? part[2] : x + 1;
        const int y1 = y < part[1] ? part[1] : y > part[3] ? part[3] : y, y2 = y + 1 < part[1] ? part[1] : y + 1 > part[3] ? part[3] : y + 1;
        const uint32_t *a = (const uint32_t *)(const void *)(px + (size_t)y1 * stride), *b = (const uint32_t *)(const void *)(px + (size_t)y2 * stride);
        out[i] = between(between(a[x1], a[x2], wx), between(b[x1], b[x2], wx), wy);
    }
}

static void MEGLER_CB s_bitmap(void *user, void *canvas, const megler_gfx_image *im, const float *src, const float *dst, const megler_gfx_paint *paint)
{
    float m[6];
    int clip[4], part[4], y;
    double det, ix, iy, ex, ey, ux, uy, vx, vy, x[4], y4[4], bx0 = 1e30, by0 = 1e30, bx1 = -1e30, by1 = -1e30;
    uint32_t row[512];
    int k;
    if (!im || !im->pixels || !(paint->flags & MEGLER_GFX_FILTER_BITMAP) || !(dst[2] > dst[0]) || !(dst[3] > dst[1]) || !(src[2] > src[0]) || !(src[3] > src[1]) ||
        !mg_gfx_standin_matrix(canvas, m) || ((uintptr_t)im->pixels | (unsigned)im->stride) & 3) goto plain;
    det = (double)m[0] * m[4] - (double)m[1] * m[3];
    if (!(fabs(det) > 1e-30)) return;
    /* A picture put on whole pixels at its own size is the stand-in's: a copy. */
    if (m[1] == 0 && m[3] == 0 && m[0] > 0 && m[4] > 0 && fabs((dst[2] - dst[0]) * m[0] - (src[2] - src[0])) < 1.0 / 64 && fabs((dst[3] - dst[1]) * m[4] - (src[3] - src[1])) < 1.0 / 64 &&
        whole(m[0] * dst[0] + m[2] - src[0]) && whole(m[4] * dst[1] + m[5] - src[1])) goto plain;
    if (!mg_gfx_standin_clip(canvas, clip)) return;
    part[0] = src[0] > 0 ? (int)floorf(src[0]) : 0;
    part[1] = src[1] > 0 ? (int)floorf(src[1]) : 0;
    part[2] = (src[2] < im->width ? (int)ceilf(src[2]) : im->width) - 1;
    part[3] = (src[3] < im->height ? (int)ceilf(src[3]) : im->height) - 1;
    if (part[2] < part[0] || part[3] < part[1]) return;
    /* The picture's place of a pixel's middle: affine in its x and y, so a step each way. */
    ix = ((double)src[2] - src[0]) / ((double)dst[2] - dst[0]);
    iy = ((double)src[3] - src[1]) / ((double)dst[3] - dst[1]);
    ux = m[4] / det * ix, uy = -m[1] / det * ix, vx = -m[3] / det * iy, vy = m[0] / det * iy;
    ex = src[0] + ((m[4] * (0.5 - m[2]) - m[1] * (0.5 - m[5])) / det - dst[0]) * ix;
    ey = src[1] + ((m[0] * (0.5 - m[5]) - m[3] * (0.5 - m[2])) / det - dst[1]) * iy;
    for (k = 0; k < 4; k++) {
        const double px = k & 1 ? dst[2] : dst[0], py = k & 2 ? dst[3] : dst[1];
        x[k] = m[0] * px + m[1] * py + m[2];
        y4[k] = m[3] * px + m[4] * py + m[5];
        bx0 = fmin(bx0, x[k]), bx1 = fmax(bx1, x[k]), by0 = fmin(by0, y4[k]), by1 = fmax(by1, y4[k]);
    }
    /* And so is one turned by a quarter or a half, or mirrored, each pixel of it in the middle of one of the source's: a photo stood upright. */
#define ONE(a) (fabs(fabs(a) - 1) < 1e-5)
#define NONE(a) (fabs(a) < 1e-5)
    if (((ONE(ux) && ONE(vy) && NONE(uy) && NONE(vx)) || (ONE(uy) && ONE(vx) && NONE(ux) && NONE(vy))) && whole((float)(ex - 0.5)) && whole((float)(ey - 0.5))) goto plain;
#undef ONE
#undef NONE
    if (bx0 > clip[0]) clip[0] = bx0 > 1e8 ? clip[2] : (int)ceil(bx0 - 0.5);
    if (by0 > clip[1]) clip[1] = by0 > 1e8 ? clip[3] : (int)ceil(by0 - 0.5);
    if (bx1 < clip[2]) clip[2] = bx1 < -1e8 ? clip[0] : (int)ceil(bx1 - 0.5);
    if (by1 < clip[3]) clip[3] = by1 < -1e8 ? clip[1] : (int)ceil(by1 - 0.5);
    for (y = clip[1]; y < clip[3]; y++) {
        const double u0 = ex + uy * y, v0 = ey + vy * y;
        int from = clip[0], to = clip[2];
        /* (Of the row, the pixels whose middles are in the picture's part: all of an upright one's, a stretch of a turned one's.) */
#define WITHIN(a, step, lo, hi)                                                                                        \
        do {                                                                                                           \
            if (fabs(step) < 1e-12) {                                                                                  \
                if (!((a) >= (lo) && (a) < (hi))) to = from;                                                           \
            } else {                                                                                                   \
                double p = ((lo) - (a)) / (step), q = ((hi) - (a)) / (step), swap;                                     \
                if (p > q) swap = p, p = q, q = swap;                                                                  \
                if (p > from) from = p > to ? to : (int)ceil(p - 1e-9);                                                \
                if (q < to) to = q < from ? from : (int)ceil(q - 1e-9);                                                \
            }                                                                                                          \
        } while (0)
        WITHIN(u0, ux, src[0], src[2]);
        WITHIN(v0, vx, src[1], src[3]);
#undef WITHIN
        for (; from < to; from += 512) {
            const int n = to - from < 512 ? to - from : 512;
            /* (The 128: to the nearest 256th between two pixels.) */
            filtered(im, part, (long long)floor((u0 + ux * from - 0.5) * 65536) + 128, (long long)floor((v0 + vx * from - 0.5) * 65536) + 128, (long long)floor(ux * 65536 + 0.5),
                     (long long)floor(vx * 65536 + 0.5), n, row);
            mg_gfx_standin_row(canvas, y, from, n, row, paint);
        }
    }
    return;
plain:
    g_base.draw_bitmap(user, canvas, im, src, dst, paint);
}

void player_smooth_host(megler_gfx_host *h)
{
    g_base = *h;
    h->draw_path = s_path;
    h->draw_round_rect = s_round;
    h->draw_oval = s_oval;
    h->draw_rect = s_rect;
    h->draw_bitmap = s_bitmap;
    mg_gfx_standin_smooth_clips(cover);
}
