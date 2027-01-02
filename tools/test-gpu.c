/*
 * tools/test-gpu.py's: the player's drawing on the graphics processor (app/bb10/gpu.c, whole) on a PC, by its OpenGL ES (Mesa's, in software too), the window a surface that
 * nobody sees; and the same calls to its canvases in memory (smooth.c), to compare the two. What of the player is not here does nothing.
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <dlfcn.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "player.h"
#include "smooth.h"
#include "video.h"
#include "../core/tests/mg_gfx_standin.h"

void *mg_alloc(size_t n) { return calloc(1, n ? n : 1); }
void *mg_realloc(void *p, size_t n) { return realloc(p, n ? n : 1); }
bool mg_file_write_all(const char *path, const void *data, size_t size) { (void)path; (void)data; (void)size; return false; }
bool mg_mcodec_render(const megler_codec_picture *p, void *bgra, int32_t width, int32_t height, int32_t stride) { (void)p; (void)bgra; (void)width; (void)height; (void)stride; return false; }

player g_player;
static char g_said[4096];
void player_log(const char *fmt, ...)
{
    va_list a;
    const size_t n = strlen(g_said);
    va_start(a, fmt);
    if (n + 200 < sizeof(g_said)) vsnprintf(g_said + n, sizeof(g_said) - n - 2, fmt, a), strcat(g_said, "\n");
    va_end(a);
}
const char *t_said(void) { return g_said; }
void player_turn_shown(void) { }
void player_window_covered(void) { }
void *mg_java_webview_context(void) { return NULL; }
void *mg_java_webview_fence(int id) { (void)id; return NULL; }
bool player_shot_wanted(void) { return false; }
void player_shot_pixels(const void *p, int w, int h, int s, bool b, bool r) { (void)p; (void)w; (void)h; (void)s; (void)b; (void)r; }
player_vframe *player_video_newest(int texture_id) { (void)texture_id; return NULL; }
void player_video_forget(int texture_id) { (void)texture_id; }
bool player_video_under(int texture_id, const int *place) { (void)texture_id; (void)place; return false; }
bool player_video_placed(int texture_id) { (void)texture_id; return false; }
void player_video_not_under(int texture_id, bool but_newest) { (void)texture_id; (void)but_newest; }
void player_video_settle(void (*del)(unsigned tex)) { (void)del; }
void player_video_release(player_vframe *f) { (void)f; }
void player_video_read(player_vframe *f, megler_codec_picture *out) { (void)f; (void)out; }
bool player_gfx_text_masks(const uint16_t *text, int count, float x, float y, const megler_gfx_paint *paint, void *tf, const float *m, player_glyph_fn fn, player_picture_fn pictures, void *user)
{ (void)text; (void)count; (void)x; (void)y; (void)paint; (void)tf; (void)m; (void)fn; (void)pictures; (void)user; return false; }

/* A window of Screen's: what was last said of it, two numbers of each property. */
typedef struct my_window { bool there; int said[64][2]; } my_window;
static my_window g_wins[256];
int screen_create_window_type(screen_window_t *w, screen_context_t c, int type)
{
    static int next;
    my_window *m = &g_wins[next++ % 256];
    (void)c;
    (void)type;
    memset(m, 0, sizeof(*m));
    m->there = true;
    *w = m;
    return 0;
}
int screen_flush_context(screen_context_t c, int flags) { (void)c; (void)flags; return 0; }
int t_window_there(void *w) { return ((my_window *)w)->there; }
/* What a window was told: 0 whether it is seen, 1 where, 2 its size, 3 its height among the others, 4 whether it is seen through, 5 its buffers' size, 6 their format (0: 565, 1: with alpha, 2: without). */
int t_window(void *w, int what, int which)
{
    static const int names[] = { SCREEN_PROPERTY_VISIBLE, SCREEN_PROPERTY_POSITION, SCREEN_PROPERTY_SIZE, SCREEN_PROPERTY_ZORDER, SCREEN_PROPERTY_TRANSPARENCY, SCREEN_PROPERTY_BUFFER_SIZE,
                                 SCREEN_PROPERTY_FORMAT };
    const int v = ((my_window *)w)->said[names[what]][which];
    if (what == 4) return v == SCREEN_TRANSPARENCY_SOURCE_OVER;
    if (what == 6) return v == SCREEN_FORMAT_RGB565 ? 0 : v == SCREEN_FORMAT_RGBA8888 ? 1 : 2;
    return v;
}
int screen_create_window_buffers(screen_window_t w, int n) { (void)w; (void)n; return 0; }
int screen_destroy_window_buffers(screen_window_t w) { (void)w; return 0; }
int screen_destroy_window(screen_window_t w) { ((my_window *)w)->there = false; return 0; }
/* What Shift and Alt are at (capsule.c): a picture of one colour for each; the phone's own, once they are there, larger and of another. */
static int g_capsule, g_capsule_phone;
void t_capsule_phone(void) { g_capsule_phone++; }
int player_capsule_phone(void) { return g_capsule_phone; }
void t_capsule(int state) { g_capsule = state; }
bool player_capsule_picture(int state, uint32_t *px, int *w, int *h)
{
    int i;
    *w = g_capsule_phone ? PLAYER_CAPSULE_PHONE_W : PLAYER_CAPSULE_SIDE;
    *h = g_capsule_phone ? PLAYER_CAPSULE_PHONE_H : PLAYER_CAPSULE_SIDE;
    for (i = 0; i < *w * *h; i++) px[i] = g_capsule_phone ? 0xFF0000FFu : state == 1 ? 0xFF00FF00u : 0xFFFF0000u;
    return true;
}
int player_capsule_wanted(void) { return g_capsule; }
static int g_redraws;
void megler_redraw(void) { g_redraws++; }
int t_redraws(void) { return g_redraws; }
int screen_join_window_group(screen_window_t w, const char *name) { (void)w; (void)name; return 0; }
int screen_set_window_property_iv(screen_window_t w, int name, const int *value)
{
    const bool two = name == SCREEN_PROPERTY_POSITION || name == SCREEN_PROPERTY_SIZE || name == SCREEN_PROPERTY_BUFFER_SIZE || name == SCREEN_PROPERTY_SOURCE_SIZE;
    ((my_window *)w)->said[name][0] = value[0];
    if (two) ((my_window *)w)->said[name][1] = value[1];
    return 0;
}
/* A pixmap: its memory, rows of a multiple of 32 pixels as the phone's are. */
typedef struct my_pixmap { int w, h, stride; void *px; } my_pixmap;
int screen_create_pixmap(screen_pixmap_t *p, screen_context_t c) { (void)c; return (*p = calloc(1, sizeof(my_pixmap))) ? 0 : -1; }
int screen_set_pixmap_property_iv(screen_pixmap_t p, int name, const int *v)
{
    if (name == SCREEN_PROPERTY_BUFFER_SIZE) ((my_pixmap *)p)->w = v[0], ((my_pixmap *)p)->h = v[1], ((my_pixmap *)p)->stride = ((v[0] + 31) & ~31) * 4;
    return 0;
}
int screen_create_pixmap_buffer(screen_pixmap_t p) { return (((my_pixmap *)p)->px = calloc((size_t)((my_pixmap *)p)->h, (size_t)((my_pixmap *)p)->stride)) ? 0 : -1; }
int screen_get_pixmap_property_pv(screen_pixmap_t p, int name, void **v) { (void)name; *v = p; return 0; }
int screen_get_buffer_property_pv(screen_buffer_t b, int name, void **v) { (void)name; *v = ((my_pixmap *)b)->px; return 0; }
int screen_get_buffer_property_iv(screen_buffer_t b, int name, int *v) { (void)name; *v = ((my_pixmap *)b)->stride; return 0; }
int screen_destroy_pixmap(screen_pixmap_t p) { free(((my_pixmap *)p)->px); free(p); return 0; }
static int g_w, g_h;
static void *g_views;
void *t_views_window(void) { return g_views; }
bool player_window_shape(screen_window_t win, const int size[2]) { g_views = win; g_w = g_player.surface_w = size[0]; g_h = g_player.surface_h = size[1]; return true; }

/* EGL with no window to draw into: a surface in memory for it. */
static EGLDisplay my_display(EGLNativeDisplayType d)
{
    PFNEGLGETPLATFORMDISPLAYEXTPROC get = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    (void)d;
    return get ? get(0x31DD /* EGL_PLATFORM_SURFACELESS_MESA */, NULL, NULL) : eglGetDisplay(EGL_DEFAULT_DISPLAY);
}
static EGLBoolean my_choose(EGLDisplay d, const EGLint *a, EGLConfig *c, EGLint size, EGLint *n)
{
    static const EGLint mine[] = { EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
    (void)a;
    return eglChooseConfig(d, mine, c, size, n);
}
static EGLSurface my_surface(EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint *a)
{
    const EGLint size[] = { EGL_WIDTH, g_w, EGL_HEIGHT, g_h, EGL_NONE };
    (void)w;
    (void)a;
    return eglCreatePbufferSurface(d, c, size);
}
/* How often the views' window was shown anew. */
static int g_swaps;
int t_swaps(void) { return g_swaps; }
static EGLBoolean my_swap(EGLDisplay d, EGLSurface s)
{
    g_swaps++;
    return eglSwapBuffers(d, s);
}
void *player_egl_resolve(const char *name)
{
    void *p;
    if (!strcmp(name, "eglSwapBuffers")) return (void *)my_swap;
    if (!strcmp(name, "eglGetDisplay")) return (void *)my_display;
    if (!strcmp(name, "eglChooseConfig")) return (void *)my_choose;
    if (!strcmp(name, "eglCreateWindowSurface")) return (void *)my_surface;
    if (strstr(name, "QCOM") || strstr(name, "EGLImage")) return NULL;
    p = dlsym(RTLD_DEFAULT, name);
    return p ? p : (void *)eglGetProcAddress(name);
}

static megler_gfx_host H[2];
megler_gfx_host player_gpu_host(megler_gfx_host base);
void player_shaders_host(megler_gfx_host *h);

void t_init(void)
{
    H[0] = *mg_gfx_standin();
    player_smooth_host(&H[0]);
    player_shaders_host(&H[0]);
    H[1] = player_gpu_host(H[0]);
}
static void paint_of(megler_gfx_paint *p, uint32_t color, int style, float width, int cap, int join, int blend, int filter)
{
    memset(p, 0, sizeof(*p));
    p->color = color;
    p->style = style;
    p->stroke_width = width;
    p->cap = cap;
    p->join = join;
    p->miter_limit = 4;
    p->blend = blend;
    p->filter_mode = filter & 1 ? MEGLER_GFX_BLEND_SRC_IN : -1;
    p->filter_color = 0xFF2080C0u;
    p->flags = MEGLER_GFX_ANTI_ALIAS | MEGLER_GFX_FILTER_BITMAP;
}
/* `gpu`: 0 in memory, 1 on the graphics processor: shown once, which moves it there, its picture then what the memory held. False: it did not go. */
void *t_canvas(int gpu, void *px, int w, int h)
{
    void *c = H[gpu].canvas_new(NULL, px, w, h, w * 4);
    if (gpu && !H[1].present(NULL, c, 0, 0, 0, 0)) return NULL;
    return c;
}
/* As an app out of sight gives its pictures back (hidden.c), the canvas the window's: the thread that draws is this one. */
static bool g_out_of_sight;
bool player_is_hidden(void) { return g_out_of_sight; }
bool megler_between_frames(void (MEGLER_CB *fn)(void *user), void *user) { fn(user); return true; }
bool player_gpu_give(void);
void t_give(void)
{
    g_out_of_sight = true;
    player_gpu_give();
    g_out_of_sight = false;
}
int t_discard(void *p, size_t n, int how) { (void)how; memset(p, 0, n); return 0; }
/* The page meant from here on, one of several. */
static int g_page = 0x40000007;
void t_page_use(int n) { g_page = 0x40000007 + n; }
/* A page in a window of its own (gpu.c, gpage): it has a frame of w x h in it; and drawn in the views, where the window is to be seen. False: it has no such window just now. */
int t_page_drawn(int w, int h)
{
    if (!H[1].webview_window || !H[1].webview_window(NULL, g_page, w, h)) return 0;
    H[1].webview_window_shown(NULL, g_page);
    return 1;
}
/* Its frame in a texture instead: 16 x 16 of one colour (R, G, B, A). */
int t_page_texture(const void *px)
{
    void (*gen)(int, unsigned *) = (void (*)(int, unsigned *))player_egl_resolve("glGenTextures");
    void (*bind)(unsigned, unsigned) = (void (*)(unsigned, unsigned))player_egl_resolve("glBindTexture");
    void (*unit)(unsigned) = (void (*)(unsigned))player_egl_resolve("glActiveTexture");
    void (*get)(unsigned, int *) = (void (*)(unsigned, int *))player_egl_resolve("glGetIntegerv");
    void (*param)(unsigned, unsigned, int) = (void (*)(unsigned, unsigned, int))player_egl_resolve("glTexParameteri");
    void (*image)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *) =
        (void (*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *))player_egl_resolve("glTexImage2D");
    unsigned tex = 0;
    int active = 0, was = 0;
    get(0x84E0, &active);
    unit(0x84C0);
    get(0x8069, &was);
    gen(1, &tex);
    bind(0x0DE1, tex);
    param(0x0DE1, 0x2801, 0x2600), param(0x0DE1, 0x2800, 0x2600), param(0x0DE1, 0x2802, 0x812F), param(0x0DE1, 0x2803, 0x812F);
    image(0x0DE1, 0, 0x1908, 16, 16, 0, 0x1908, 0x1401, px);
    bind(0x0DE1, (unsigned)was);
    unit((unsigned)active);
    return H[1].texture_frame(NULL, g_page, (void *)(size_t)tex, 16, 16);
}
void t_page(void *c, float l, float t, float r, float b, int alpha) { H[1].draw_texture(NULL, c, g_page, l, t, r, b, alpha); }
int t_show(void *c, int x, int y, int w, int h) { return H[1].present(NULL, c, x, y, w, h); }
/* OpenGL views (gpu.c, w_gl_window and the rest). */
void *t_gl_window(int layer, int w, int h, int red, int alpha) { return H[1].gl_window ? H[1].gl_window(NULL, layer, w, h, red, alpha) : NULL; }
void t_gl_shown(int layer, void *win) { H[1].gl_window_shown(NULL, layer, win); }
void t_gl_gone(void *win) { H[1].gl_window_gone(NULL, win); }
void t_gl_place(int layer, int x, int y, int w, int h, int flags) { H[1].gl_place(NULL, layer, x, y, w, h, flags); }
/* The views' window as it was last shown, rows from the bottom. */
void t_shown(void *px, int w, int h)
{
    void (*bind)(unsigned, unsigned) = (void (*)(unsigned, unsigned))player_egl_resolve("glBindFramebuffer");
    void (*get)(unsigned, int *) = (void (*)(unsigned, int *))player_egl_resolve("glGetIntegerv");
    void (*read)(int, int, int, int, unsigned, unsigned, void *) = (void (*)(int, int, int, int, unsigned, unsigned, void *))player_egl_resolve("glReadPixels");
    int was = 0;
    get(0x8CA6, &was);
    bind(0x8D40, 0);
    read(0, 0, w, h, 0x1908, 0x1401, px);
    bind(0x8D40, (unsigned)was);
}
void t_page_gone(void) { H[1].webview_window_gone(NULL, g_page); }
void t_end(int gpu, void *c) { H[gpu].flush(NULL, c); H[gpu].canvas_free(NULL, c); }
void t_save(int g, void *c) { H[g].save(NULL, c); }
void t_layer(int g, void *c, int alpha, int blend) { H[g].save_layer(NULL, c, NULL, alpha, blend); }
void t_layer_blur(int g, void *c, const float *bounds, int alpha, float rx, float ry, int clamp) { H[g].save_layer_blur(NULL, c, bounds, alpha, rx, ry, clamp != 0); }
void t_restore(int g, void *c) { H[g].restore(NULL, c); }
void t_matrix(int g, void *c, const float *m) { H[g].set_matrix(NULL, c, m); }
void t_clip_rect(int g, void *c, float l, float t, float r, float b) { H[g].clip_rect(NULL, c, l, t, r, b, MEGLER_GFX_CLIP_INTERSECT); }
void t_clip(int g, void *c, const float *path, int n, int fill, int op) { H[g].clip_path(NULL, c, path, n, fill, op); }
void t_color(int g, void *c, uint32_t color, int blend) { H[g].draw_color(NULL, c, color, blend); }
void t_path_blend(int g, void *c, const float *path, int n, int fill, uint32_t color, int style, float width, int blend)
{
    megler_gfx_paint p;
    paint_of(&p, color, style, width, 0, 0, blend, 0);
    H[g].draw_path(NULL, c, path, n, fill, &p, NULL);
}
/* An app's own program (shader_program): a ring of light in two inks, in AGSL and the same worked out here; how many of its shaders are the graphics processor's. */
typedef struct ring { float at[2], r, ink[6]; } ring;
static const char *const k_ring = "uniform float2 uAt;\nuniform half uR;  // the ring's\nuniform half3 uInk[2];\nlayout(color) uniform half4 uBack;\nuniform int uOn;\n"
    "half4 main(float2 p) {\n  float d = abs(length(p - uAt) - uR);\n  float a = saturate(1.0 - d / 12.0);\n  float3 ink = mix(uInk[0], uInk[1], step(uAt.x, p.x));\n"
    "  return uOn == 1 ? half4(half3(ink) * a, a) * uBack.a : half4(0.0);\n}\n";
static void ring_pixels(void *data, uint32_t *out, int n, const float *m)
{
    const ring *g = (const ring *)data;
    int i, k;
    for (i = 0; i < n; i++) {
        const float x = m[0] * ((float)i + 0.5f) + m[2], y = m[3] * ((float)i + 0.5f) + m[5], d = fabsf(hypotf(x - g->at[0], y - g->at[1]) - g->r), a = d > 12 ? 0 : 1 - d / 12;
        const float *ink = g->ink + (x >= g->at[0] ? 3 : 0);
        out[i] = (uint32_t)(a * 255 + 0.5f) << 24;
        for (k = 0; k < 3; k++) out[i] |= (uint32_t)(ink[k] * a * 255 + 0.5f) << (16 - 8 * k);
    }
}
static int g_rings;
static void ring_done(void *data) { g_rings--; free(data); }
int t_rings(void) { return g_rings; }
int t_program(int g, void *c, float l, float t, float r, float b, float x, float y, float rad, uint32_t color, const float *local)
{
    static const float back[4] = { 0, 0, 0, 1 }, on = 1;
    ring *d = (ring *)calloc(1, sizeof(*d));
    megler_gfx_uniform u[5];
    megler_gfx_program p;
    megler_gfx_paint paint;
    void *sh = NULL;
    memset(u, 0, sizeof(u));
    d->at[0] = x, d->at[1] = y, d->r = rad;
    d->ink[0] = 1, d->ink[1] = 0.25f, d->ink[4] = 0.5f, d->ink[5] = 1;
    u[0].name = "uAt", u[0].values = d->at, u[0].rows = 2, u[0].columns = 1;
    u[1].name = "uR", u[1].values = &d->r, u[1].rows = 1, u[1].columns = 1;
    u[2].name = "uInk", u[2].values = d->ink, u[2].rows = 3, u[2].columns = 1, u[2].count = 2;
    u[3].name = "uBack", u[3].values = back, u[3].rows = 4, u[3].columns = 1;
    u[4].name = "uOn", u[4].values = &on, u[4].rows = 1, u[4].columns = 1, u[4].whole = true;
    p.source = k_ring, p.uniforms = u, p.count = 5, p.pixels = ring_pixels, p.done = ring_done, p.data = d;
    paint_of(&paint, color, 0, 0, 0, 0, 3, 0);
    if (g && H[1].shader_program) sh = H[1].shader_program(NULL, &p);
    if (g && !sh) {
        free(d);
        return 0;
    }
    if (!g) sh = player_shader_program_new(&p, 0);
    g_rings++;
    H[g].shader_matrix(NULL, sh, local);
    H[g].draw_rect(NULL, c, l, t, r, b, &paint, sh);
    H[g].shader_free(NULL, sh);
    return 1;
}
/* A frame's memory for OpenGL ES (gl_memory): its row's bytes, 0 where there is none. */
int t_memory(int w, int h, int alpha)
{
    const void *px = NULL;
    int stride = 0;
    void *m = H[1].gl_memory ? H[1].gl_memory(NULL, w, h, alpha, &px, &stride) : NULL;
    if (m) H[1].gl_memory_gone(NULL, m);
    return m && px ? stride : 0;
}
void t_path(int g, void *c, const float *path, int n, int fill, uint32_t color, int style, float width, int cap, int join)
{
    megler_gfx_paint p;
    paint_of(&p, color, style, width, cap, join, 3, 0);
    H[g].draw_path(NULL, c, path, n, fill, &p, NULL);
}
void t_round(int g, void *c, float l, float t, float r, float b, float q, uint32_t color, int style, float width, int blend, int gradient)
{
    static const uint32_t colors[2] = { 0xFFFF4020u, 0xFF2040FFu };
    void *sh = gradient ? H[g].shader_linear(NULL, l, t, r, b, colors, NULL, 2, MEGLER_GFX_TILE_CLAMP) : NULL;
    megler_gfx_paint p;
    paint_of(&p, color, style, width, 0, 0, blend, 0);
    if (q < 0) H[g].draw_oval(NULL, c, l, t, r, b, &p, sh);
    else if (q == 0) H[g].draw_rect(NULL, c, l, t, r, b, &p, sh);
    else H[g].draw_round_rect(NULL, c, l, t, r, b, q, q, &p, sh);
    if (sh) H[g].shader_free(NULL, sh);
}
/* A shape filled with a picture (Android's BitmapShader), by its tile and its matrix: a rectangle (q 0), a round one, an oval (q < 0); or, `path`, the round one as a path. */
void t_pattern(int g, void *c, float l, float t, float r, float b, float q, int path, const void *px, int w, int h, unsigned id, int tile, const float *m, uint32_t color, int filter)
{
    megler_gfx_image im;
    megler_gfx_paint p;
    void *sh;
    memset(&im, 0, sizeof(im));
    im.pixels = px;
    im.width = w;
    im.height = h;
    im.stride = w * 4;
    im.id = id;
    im.version = 1;
    sh = H[g].shader_bitmap(NULL, &im, tile);
    if (m) H[g].shader_matrix(NULL, sh, m);
    paint_of(&p, color, 0, 0, 0, 0, 3, filter);
    if (path) {
        float o[PLAYER_ROUND_FLOATS];
        H[g].draw_path(NULL, c, o, player_smooth_round(o, l, t, r, b, q < 0 ? (r - l) / 2 : q, q < 0 ? (b - t) / 2 : q), MEGLER_GFX_WINDING, &p, sh);
    } else if (q < 0) {
        H[g].draw_oval(NULL, c, l, t, r, b, &p, sh);
    } else if (q == 0) {
        H[g].draw_rect(NULL, c, l, t, r, b, &p, sh);
    } else {
        H[g].draw_round_rect(NULL, c, l, t, r, b, q, q, &p, sh);
    }
    H[g].shader_free(NULL, sh);
}
void t_bitmap(int g, void *c, const void *px, int w, int h, unsigned id, const float *src, const float *dst, uint32_t color, int filter)
{
    megler_gfx_image im;
    megler_gfx_paint p;
    memset(&im, 0, sizeof(im));
    im.pixels = px;
    im.width = w;
    im.height = h;
    im.stride = w * 4;
    im.id = id;
    im.version = 1;
    paint_of(&p, color, 0, 0, 0, 0, 3, filter);
    /* (2: with a shadow.) */
    if (filter & 2) {
        p.shadow_radius = 3;
        p.shadow_dx = 1;
        p.shadow_dy = 2;
        p.shadow_color = 0xC0000000u;
    }
    H[g].draw_bitmap(NULL, c, &im, src, dst, &p);
}
int t_round_path(float *o, float l, float t, float r, float b, float q) { return player_smooth_round(o, l, t, r, b, q, q); }
