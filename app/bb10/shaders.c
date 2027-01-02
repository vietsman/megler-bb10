/*
 * Megler on BlackBerry 10: gradients as the contract's SHADERS say them (core/include/megler.h), drawn through the
 * stand-in (core/tests/mg_gfx_standin.c), whose own gradient is its first colour only: TikTok Lite's shade over its videos
 * was a flat dark 720x840 box over the upper two thirds of every video instead of a fade, and every app's gradient
 * buttons, scrims and fades were flat. The stand-in asks a shader of the shell's own for its colour at each point of the
 * drawing (mg_gfx_standin_shader.at), a row at a time where it is the same along x (a vertical gradient).
 *
 *   linear  along the line from (x0, y0) to (x1, y1);
 *   radial  by the distance from the centre, 1 at the radius;
 *   sweep   by the angle round the centre, clockwise on screen from three o'clock.
 * Between stops the colours are interpolated as they stand and premultiplied afterwards; before the first and after the
 * last, by the tile (clamp, repeat, mirror). Each gradient is a table of 256 premultiplied colours over its 0..1, as
 * Skia's are. Its matrix (shader_matrix: shader coordinates to the drawing's) is kept inverted. A bitmap shader (an image as
 * the pattern) is here too: the stand-in's is its first pixel's colour.
 */
#include "player.h"
#include "../../core/tests/mg_gfx_standin.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { G_LINEAR, G_RADIAL, G_SWEEP, G_BITMAP, G_PROGRAM };

typedef struct gradient {
    mg_gfx_standin_shader base;        /* first: the stand-in reads it */
    int kind, tile;
    double a, b, c, d;                 /* linear: from (a, b) to (c, d); radial and sweep: centre (a, b), radius c */
    double inv[6];                     /* the drawing's coordinates to the shader's (identity at first) */
    uint32_t table[256];               /* premultiplied colours over 0..1 */
    unsigned serial;                   /* this gradient's number of its own (gpu.c keeps its table by it) */
    unsigned placed;                   /* and one for each matrix it has been given (player_shader_number) */
    /* A bitmap's: its pixels as they were when the shader was made, w x h, premultiplied B, G, R, A, and which bitmap's they are. */
    uint32_t *px;
    int w, h;
    uint32_t id, version;
    /* A program's: which of gpu.c's, its uniforms' values, and the core's own way to its colours. */
    int number;
    float *values;
    void (*pixels)(void *data, uint32_t *out, int count, const float *m);
    void (*done)(void *data);
    void *data;
} gradient;

static megler_gfx_host g_base;

/* Each shader's number, and another as its matrix is given: never the same twice, which its address may be. */
static unsigned next_serial(void)
{
    static unsigned serials;
    return __sync_add_and_fetch(&serials, 1);
}

static uint32_t premul(uint32_t c)
{
    uint32_t a = c >> 24;
    if (a == 255) return c;
    return a << 24 | ((((c >> 16) & 255) * a + 127) / 255) << 16 | ((((c >> 8) & 255) * a + 127) / 255) << 8 | (((c & 255) * a + 127) / 255);
}

static void make_table(gradient *g, const uint32_t *colors, const float *positions, int count)
{
    int i, k = 0;
    for (i = 0; i < 256; i++) {
        double t = i / 255.0, p0, p1, f;
        uint32_t c0, c1, out = 0;
        int ch;
        while (k + 1 < count - 1 && t > (positions ? positions[k + 1] : (double)(k + 1) / (count - 1))) k++;
        p0 = positions ? positions[k] : (double)k / (count - 1);
        p1 = positions ? positions[k + 1 < count ? k + 1 : k] : (double)(k + 1) / (count - 1);
        c0 = colors[k];
        c1 = colors[k + 1 < count ? k + 1 : k];
        f = p1 > p0 ? (t - p0) / (p1 - p0) : t >= p1 ? 1 : 0;
        if (f < 0) f = 0;
        if (f > 1) f = 1;
        for (ch = 0; ch < 32; ch += 8) {
            double v = ((c0 >> ch) & 255) * (1 - f) + ((c1 >> ch) & 255) * f;
            out |= (uint32_t)(v + 0.5) << ch;
        }
        g->table[i] = premul(out);
    }
}

/* t by the tile into 0..1, then the table's colour. */
static uint32_t colour_at(const gradient *g, double t)
{
    if (!(t == t)) t = 0;
    if (g->tile == MEGLER_GFX_TILE_REPEAT) t -= floor(t);
    else if (g->tile == MEGLER_GFX_TILE_MIRROR) {
        t = fmod(fabs(t), 2.0);
        if (t > 1) t = 2 - t;
    }
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    return g->table[(int)(t * 255 + 0.5)];
}

/* A pixel's number past the bitmap's edges, by the tile. */
static int tiled(int i, int n, int tile)
{
    if (i >= 0 && i < n) return i;
    if (tile == MEGLER_GFX_TILE_REPEAT) {
        i %= n;
        return i < 0 ? i + n : i;
    }
    if (tile == MEGLER_GFX_TILE_MIRROR) {
        i %= 2 * n;
        if (i < 0) i += 2 * n;
        return i < n ? i : 2 * n - 1 - i;
    }
    return i < 0 ? 0 : n - 1;
}

/* Between a and b, `f` 256ths of the way: two channels at a time. */
static inline uint32_t between(uint32_t a, uint32_t b, uint32_t f)
{
    const uint32_t rb = ((a & 0x00FF00FFu) * (256 - f) + (b & 0x00FF00FFu) * f + 0x00800080u) >> 8 & 0x00FF00FFu;
    const uint32_t ag = ((a >> 8 & 0x00FF00FFu) * (256 - f) + (b >> 8 & 0x00FF00FFu) * f + 0x00800080u) & 0xFF00FF00u;
    return rb | ag;
}

/*
 * A bitmap's colours at n points from (u, v) by (du, dv), in its own pixels, whose centres are at the halves: each between the four nearest. (The stand-in does
 * not say whether the paint filters: at a pixel's centre, as every pixel of an unscaled one is, that is the pixel itself.)
 */
static void bitmap_span(const gradient *g, double u, double v, double du, double dv, int n, uint32_t *out)
{
    const int w = g->w, h = g->h, tile = g->tile;
    int i, fu, fv, su, sv;
    /* (In 65536ths of a pixel, stepped by whole numbers; a bitmap is no larger than the 15 bits left for its pixels' numbers. The 128: to the nearest 256th.) */
    u -= 0.5;
    v -= 0.5;
    if (!(fabs(u) < 30000 && fabs(v) < 30000 && fabs(u + n * du) < 30000 && fabs(v + n * dv) < 30000)) {
        for (i = 0; i < n; i++) out[i] = g->px[(size_t)tiled((int)fmax(-1e9, fmin(1e9, v + i * dv + 0.5)), h, tile) * (size_t)w + (size_t)tiled((int)fmax(-1e9, fmin(1e9, u + i * du + 0.5)), w, tile)];
        return;
    }
    fu = (int)floor(u * 65536) + 128;
    fv = (int)floor(v * 65536) + 128;
    su = (int)floor(du * 65536 + 0.5);
    sv = (int)floor(dv * 65536 + 0.5);
    for (i = 0; i < n; i++, fu += su, fv += sv) {
        const int x = fu >> 16, y = fv >> 16;
        const uint32_t *a, *b, wx = (uint32_t)(fu >> 8 & 255), wy = (uint32_t)(fv >> 8 & 255);
        int x1, y1, x2, y2;
        if (x >= 0 && y >= 0 && x + 1 < w && y + 1 < h) {
            x1 = x, x2 = x + 1, y1 = y, y2 = y + 1;
        } else {
            x1 = tiled(x, w, tile), x2 = tiled(x + 1, w, tile), y1 = tiled(y, h, tile), y2 = tiled(y + 1, h, tile);
        }
        a = g->px + (size_t)y1 * (size_t)w;
        if (!wx && !wy) {
            out[i] = a[x1];
            continue;
        }
        b = g->px + (size_t)y2 * (size_t)w;
        out[i] = between(between(a[x1], a[x2], wx), between(b[x1], b[x2], wx), wy);
    }
}

/* A row of a program's colours, by the core. */
static void program_span(const gradient *g, double u, double v, double du, double dv, int n, uint32_t *out)
{
    const float m[6] = { (float)du, 0, (float)(u - du / 2), (float)dv, 0, (float)(v - dv / 2) };
    g->pixels(g->data, out, n, m);
}

static uint32_t at(const mg_gfx_standin_shader *self, double x, double y)
{
    const gradient *g = (const gradient *)self;
    double u = g->inv[0] * x + g->inv[1] * y + g->inv[2], v = g->inv[3] * x + g->inv[4] * y + g->inv[5], t;
    if (g->kind == G_PROGRAM) {
        uint32_t one = 0;
        program_span(g, u, v, 0, 0, 1, &one);
        return one;
    }
    if (g->kind == G_BITMAP) {
        uint32_t one;
        bitmap_span(g, u, v, 0, 0, 1, &one);
        return one;
    }
    if (g->kind == G_LINEAR) {
        double dx = g->c - g->a, dy = g->d - g->b, len2 = dx * dx + dy * dy;
        t = len2 > 0 ? ((u - g->a) * dx + (v - g->b) * dy) / len2 : 0;
    } else if (g->kind == G_RADIAL) {
        t = g->c > 0 ? hypot(u - g->a, v - g->b) / g->c : 0;
    } else {
        t = atan2(v - g->b, u - g->a) / (2 * M_PI);
        if (t < 0) t += 1;
    }
    return colour_at(g, t);
}

/*
 * A row of colours at once (mg_gfx_standin_shader.span): t of a linear gradient changes by the same step from one point to
 * the next, a radial's distance is taken in floats; the tile and the table as colour_at. A sweep asks at() for each.
 */
static int tile_index(const gradient *g, float t)
{
    if (!(t == t)) t = 0;
    if (g->tile == MEGLER_GFX_TILE_REPEAT) t -= floorf(t);
    else if (g->tile == MEGLER_GFX_TILE_MIRROR) {
        t = fmodf(fabsf(t), 2.0f);
        if (t > 1) t = 2 - t;
    }
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    return (int)(t * 255 + 0.5f);
}

static void span(const mg_gfx_standin_shader *self, double x, double y, double dx, double dy, int n, uint32_t *out)
{
    const gradient *g = (const gradient *)self;
    double u = g->inv[0] * x + g->inv[1] * y + g->inv[2], v = g->inv[3] * x + g->inv[4] * y + g->inv[5];
    double du = g->inv[0] * dx + g->inv[1] * dy, dv = g->inv[3] * dx + g->inv[4] * dy;
    int i;
    if (g->kind == G_PROGRAM) {
        program_span(g, u, v, du, dv, n, out);
        return;
    }
    if (g->kind == G_BITMAP) {
        bitmap_span(g, u, v, du, dv, n, out);
        return;
    }
    if (g->kind == G_LINEAR) {
        double ldx = g->c - g->a, ldy = g->d - g->b, len2 = ldx * ldx + ldy * ldy, t0, dt;
        if (!(len2 > 0)) {
            for (i = 0; i < n; i++) out[i] = g->table[0];
            return;
        }
        t0 = ((u - g->a) * ldx + (v - g->b) * ldy) / len2;
        dt = (du * ldx + dv * ldy) / len2;
        if (g->tile == MEGLER_GFX_TILE_CLAMP) {
            /*
             * (The common case: a clamp. The table's index in 16.16 fixed point, stepped by whole numbers: a float made a
             * whole number at every pixel was a full-screen gradient of TikTok Lite's in 25 ms on the Leap, every frame.)
             */
            double t = t0 * 255 + 0.5, st = dt * 255;
            if (t > -30000 && t < 30000 && st > -30000.0 / (n + 1) && st < 30000.0 / (n + 1)) {
                int32_t f = (int32_t)floor(t * 65536), sf = (int32_t)(st * 65536);
                for (i = 0; i < n; i++, f += sf) out[i] = g->table[f <= 0 ? 0 : f >= (255 << 16) ? 255 : f >> 16];
                return;
            }
            for (i = 0; i < n; i++) {
                double ti = t + i * st;
                out[i] = g->table[ti <= 0 ? 0 : ti >= 255 ? 255 : (int)ti];
            }
            return;
        }
        for (i = 0; i < n; i++) out[i] = g->table[tile_index(g, (float)(t0 + i * dt))];
        return;
    }
    if (g->kind == G_RADIAL && g->c > 0) {
        float px = (float)(u - g->a), py = (float)(v - g->b), sx = (float)du, sy = (float)dv, r = (float)(1.0 / g->c);
        for (i = 0; i < n; i++, px += sx, py += sy) out[i] = g->table[tile_index(g, sqrtf(px * px + py * py) * r)];
        return;
    }
    for (i = 0; i < n; i++) out[i] = at(self, x + i * dx, y + i * dy);
}

/* Whether the colour is the same along the drawing's x: a linear gradient whose t does not change with x. */
static void along_x(gradient *g)
{
    double dx = g->c - g->a, dy = g->d - g->b;
    g->base.same_along_x = g->kind == G_LINEAR && fabs(g->inv[0] * dx + g->inv[3] * dy) < 1e-12;
}

static gradient *gradient_new(int kind, double a, double b, double c, double d, const uint32_t *colors, const float *positions, int count, int tile)
{
    gradient *g;
    if (count < 1 || !colors) return NULL;
    g = (gradient *)calloc(1, sizeof(*g));
    if (!g) return NULL;
    g->kind = kind;
    g->tile = tile;
    g->serial = next_serial();
    g->a = a;
    g->b = b;
    g->c = c;
    g->d = d;
    g->inv[0] = g->inv[4] = 1;
    if (count == 1) {
        uint32_t two[2] = { colors[0], colors[0] };
        make_table(g, two, NULL, 2);
    } else {
        make_table(g, colors, positions, count);
    }
    g->base.color = g->table[0];
    g->base.at = at;
    g->base.span = span;
    along_x(g);
    return g;
}

static MEGLER_CB void *s_linear(void *user, float x0, float y0, float x1, float y1, const uint32_t *colors, const float *positions, int count, int tile)
{
    (void)user;
    return gradient_new(G_LINEAR, x0, y0, x1, y1, colors, positions, count, tile);
}

static MEGLER_CB void *s_radial(void *user, float cx, float cy, float radius, const uint32_t *colors, const float *positions, int count, int tile)
{
    (void)user;
    return gradient_new(G_RADIAL, cx, cy, radius, 0, colors, positions, count, tile);
}

static MEGLER_CB void *s_sweep(void *user, float cx, float cy, const uint32_t *colors, const float *positions, int count)
{
    (void)user;
    return gradient_new(G_SWEEP, cx, cy, 0, 0, colors, positions, count, MEGLER_GFX_TILE_CLAMP);
}

/* An image as the pattern, its pixels copied. (The stand-in's own is its first pixel's colour everywhere: every round picture an app draws so -- TikTok's
   faces, whatever Glide and Fresco make round -- was a disc of one colour.) */
static MEGLER_CB void *s_bitmap(void *user, const megler_gfx_image *image, int tile)
{
    gradient *g;
    int y;
    (void)user;
    if (!image || !image->pixels || image->width <= 0 || image->height <= 0) return NULL;
    g = (gradient *)calloc(1, sizeof(*g));
    if (!g) return NULL;
    g->px = (uint32_t *)malloc((size_t)image->width * (size_t)image->height * 4);
    if (!g->px) {
        free(g);
        return NULL;
    }
    for (y = 0; y < image->height; y++)
        memcpy(g->px + (size_t)y * (size_t)image->width, (const uint8_t *)image->pixels + (size_t)y * (size_t)image->stride, (size_t)image->width * 4);
    g->kind = G_BITMAP;
    g->serial = next_serial();
    g->tile = tile;
    g->w = image->width;
    g->h = image->height;
    g->id = image->id;
    g->version = image->version;
    g->inv[0] = g->inv[4] = 1;
    g->base.color = g->px[0];
    g->base.at = at;
    g->base.span = span;
    return g;
}

void *player_shader_program_new(const megler_gfx_program *p, int number)
{
    gradient *g = (gradient *)calloc(1, sizeof(*g));
    size_t n = 0, k = 0;
    int i;
    for (i = 0; i < p->count; i++) n += (size_t)p->uniforms[i].rows * (size_t)p->uniforms[i].columns * (size_t)(p->uniforms[i].count ? p->uniforms[i].count : 1);
    if (!g || !(g->values = (float *)malloc((n ? n : 1) * sizeof(float)))) {
        free(g);
        return NULL;
    }
    for (i = 0; i < p->count; i++) {
        const size_t of = (size_t)p->uniforms[i].rows * (size_t)p->uniforms[i].columns * (size_t)(p->uniforms[i].count ? p->uniforms[i].count : 1);
        memcpy(g->values + k, p->uniforms[i].values, of * sizeof(float));
        k += of;
    }
    g->kind = G_PROGRAM;
    g->serial = next_serial();
    g->number = number;
    g->pixels = p->pixels;
    g->done = p->done;
    g->data = p->data;
    g->inv[0] = g->inv[4] = 1;
    g->base.at = at;
    g->base.span = span;
    return g;
}

static bool ours(const void *shader) { return shader && ((const mg_gfx_standin_shader *)shader)->at == at; }

/* The shader's matrix (shader coordinates to the drawing's, row-major a b c / d e f), kept inverted; NULL the identity. */
static MEGLER_CB void s_matrix(void *user, void *shader, const float *m)
{
    gradient *g = (gradient *)shader;
    double det;
    if (!ours(shader)) {
        if (g_base.shader_matrix) g_base.shader_matrix(user, shader, m);
        return;
    }
    g->placed = next_serial();
    memset(g->inv, 0, sizeof(g->inv));
    g->inv[0] = g->inv[4] = 1;
    if (m) {
        det = (double)m[0] * m[4] - (double)m[1] * m[3];
        if (fabs(det) > 1e-30) {
            g->inv[0] = m[4] / det;
            g->inv[1] = -m[1] / det;
            g->inv[3] = -m[3] / det;
            g->inv[4] = m[0] / det;
            g->inv[2] = -(g->inv[0] * m[2] + g->inv[1] * m[5]);
            g->inv[5] = -(g->inv[3] * m[2] + g->inv[4] * m[5]);
        }
    }
    along_x(g);
}

static MEGLER_CB void s_free(void *user, void *shader)
{
    if (ours(shader)) {
        if (((gradient *)shader)->done) ((gradient *)shader)->done(((gradient *)shader)->data);
        free(((gradient *)shader)->values);
        free(((gradient *)shader)->px);
        free(shader);
    } else if (g_base.shader_free) g_base.shader_free(user, shader);
}

/* What a shader is, for the drawing times' log (gfx-dump): its kind, tile, ends and first and last colours. */
const char *player_shader_kind(const void *shader)
{
    static __thread char said[96];
    const gradient *g = (const gradient *)shader;
    if (!ours(shader)) return "the stand-in's";
    if (g->kind == G_PROGRAM) return "program";
    if (g->kind == G_BITMAP) {
        snprintf(said, sizeof(said), "bitmap %dx%d tile %d", g->w, g->h, g->tile);
        return said;
    }
    snprintf(said, sizeof(said), "%s tile %d (%.0f,%.0f %.0f,%.0f) %08x..%08x", g->kind == G_LINEAR ? "linear" : g->kind == G_RADIAL ? "radial" : "sweep",
             g->tile, g->a, g->b, g->c, g->d, g->table[0], g->table[255]);
    return said;
}

/* A gradient of ours as it stands, for the GPU's drawing of it (gpu.c): false for any other shader. */
bool player_shader_gradient(const void *shader, player_gradient *out)
{
    const gradient *g = (const gradient *)shader;
    if (!ours(shader) || g->kind == G_BITMAP || g->kind == G_PROGRAM) return false;
    out->kind = g->kind == G_LINEAR ? PLAYER_GRADIENT_LINEAR : g->kind == G_RADIAL ? PLAYER_GRADIENT_RADIAL : PLAYER_GRADIENT_SWEEP;
    out->tile = g->tile;
    out->a = g->a, out->b = g->b, out->c = g->c, out->d = g->d;
    memcpy(out->inv, g->inv, sizeof(out->inv));
    out->table = g->table;
    out->serial = g->serial;
    return true;
}

uint64_t player_shader_number(const void *shader)
{
    const gradient *g = (const gradient *)shader;
    return ours(shader) ? (uint64_t)g->serial << 32 | g->placed : 0;
}

bool player_shader_program(const void *shader, player_program *out)
{
    const gradient *g = (const gradient *)shader;
    if (!ours(shader) || g->kind != G_PROGRAM) return false;
    out->number = g->number;
    memcpy(out->inv, g->inv, sizeof(out->inv));
    out->values = g->values;
    return true;
}

/* A bitmap's, likewise: which bitmap's pixels, its size, its tile and its matrix, which say all of how it looks. */
bool player_shader_bitmap(const void *shader, player_bitmap_shader *out)
{
    const gradient *g = (const gradient *)shader;
    if (!ours(shader) || g->kind != G_BITMAP) return false;
    memset(out, 0, sizeof(*out));
    out->id = g->id;
    out->version = g->version;
    out->w = g->w;
    out->h = g->h;
    out->tile = g->tile;
    memcpy(out->inv, g->inv, sizeof(out->inv));
    return true;
}

/* That bitmap, for a texture of it: the shader's own copy of its pixels, by the number and the version it had. */
bool player_shader_image(const void *shader, megler_gfx_image *out)
{
    const gradient *g = (const gradient *)shader;
    if (!ours(shader) || g->kind != G_BITMAP) return false;
    memset(out, 0, sizeof(*out));
    out->pixels = g->px;
    out->width = g->w;
    out->height = g->h;
    out->stride = g->w * 4;
    out->id = g->id;
    out->version = g->version;
    return true;
}

void player_shaders_host(megler_gfx_host *h)
{
    g_base = *h;
    h->shader_linear = s_linear;
    h->shader_radial = s_radial;
    h->shader_sweep = s_sweep;
    h->shader_bitmap = s_bitmap;
    h->shader_matrix = s_matrix;
    h->shader_free = s_free;
}
