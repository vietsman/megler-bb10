/*
 * The window host (megler_window_host): an app that draws with OpenGL ES draws into the Screen window itself (egl.c) and
 * its frame is shown by a swap at present; a Java app's picture comes as pixels, copied into one of the window's own
 * buffers and posted. And the flag files of unattended runs: shot.
 */
#include "player.h"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <pthread.h>
#include <time.h>
#include <arm_neon.h>
#include <unistd.h>

bool mg_gfx_write_bmp(const char *host_path, const void *pixels, int width, int height, int stride);

static volatile int g_shot_wanted;
static int g_shots;
/* The last picture of a Java app, kept for a shot asked for while nothing changes on the screen. */
static unsigned char *g_last;
static int g_last_w, g_last_h, g_last_stride;
static pthread_mutex_t g_last_lock = PTHREAD_MUTEX_INITIALIZER;
static EGLBoolean (*real_swap)(EGLDisplay, EGLSurface);
static EGLDisplay (*real_current_display)(void);
static EGLSurface (*real_current_surface)(EGLint);
static void (*real_read_pixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);

/* -------------------------------------------------------------------------------------------------------- shots */

void player_window_flags(void)
{
    char path[1100];
    snprintf(path, sizeof(path), "%s/flags/shot", g_player.data_dir);
    if (access(path, F_OK) == 0) {
        unlink(path);
        g_shot_wanted = 1;
        /* A Java app's page drawn anew, for the GPU's next frame to be written (gpu.c, w_present). */
        if (player_gpu_shows()) {
            megler_redraw();
            return;
        }
        /* One drawn by base is kept: written now, whether or not another comes. */
        pthread_mutex_lock(&g_last_lock);
        if (g_last) player_shot_pixels(g_last, g_last_w, g_last_h, g_last_stride, false, false);
        pthread_mutex_unlock(&g_last_lock);
    }
}

bool player_shot_wanted(void) { return g_shot_wanted != 0; }

/*
 * Pixels copied 64 bytes at a time with NEON, the next ones fetched ahead (pld): QNX's memcpy took 6 ms for a 720x1280
 * picture on the Leap and this 1 -- and a Java app's every frame is copied twice, into the shadow and onto the screen.
 */
static void copy_pixels(void *to, const void *from, size_t n)
{
    unsigned char *d = (unsigned char *)to;
    const unsigned char *s = (const unsigned char *)from;
    for (; n >= 64; n -= 64, s += 64, d += 64) {
        __builtin_prefetch(s + 512);
        vst1q_u8(d, vld1q_u8(s));
        vst1q_u8(d + 16, vld1q_u8(s + 16));
        vst1q_u8(d + 32, vld1q_u8(s + 32));
        vst1q_u8(d + 48, vld1q_u8(s + 48));
    }
    if (n) memcpy(d, s, n);
}

/* A picture as a BMP in <data>/shots: `rgba` R,G,B,A bytes (OpenGL ES's), else B,G,R,A; `bottom_up` row 0 the bottom. */
void player_shot_pixels(const void *pixels, int width, int height, int stride, bool bottom_up, bool rgba)
{
    char dir[1100], path[1200];
    unsigned char *copy;
    int y, x;
    g_shot_wanted = 0;
    copy = (unsigned char *)malloc((size_t)width * (size_t)height * 4);
    if (!copy) return;
    for (y = 0; y < height; y++) {
        const unsigned char *from = (const unsigned char *)pixels + (size_t)(bottom_up ? height - 1 - y : y) * (size_t)stride;
        unsigned char *to = copy + (size_t)y * (size_t)width * 4;
        if (!rgba) {
            memcpy(to, from, (size_t)width * 4);
            continue;
        }
        for (x = 0; x < width; x++) {
            to[x * 4 + 0] = from[x * 4 + 2];
            to[x * 4 + 1] = from[x * 4 + 1];
            to[x * 4 + 2] = from[x * 4 + 0];
            to[x * 4 + 3] = 255;
        }
    }
    snprintf(dir, sizeof(dir), "%s/shots", g_player.data_dir);
    mkdir(dir, 0755);
    snprintf(path, sizeof(path), "%s/shot-%03d.bmp", dir, ++g_shots);
    player_log("shot: %s %s", path, mg_gfx_write_bmp(path, copy, width, height, width * 4) ? "written" : "NOT written");
    free(copy);
}

/* ------------------------------------------------------------------------------------------------ OpenGL ES frames */

static bool MEGLER_CB w_attach(void *user, void *device)
{
    (void)user;
    (void)device;
    return true;
}

/* The "texture" the core makes the app's window surface of: this player (egl.c knows it by its address). */
static void *MEGLER_CB w_acquire(void *user, int width, int height)
{
    (void)user;
    if (width != g_player.surface_w || height != g_player.surface_h)
        player_log("window: the app's surface is %dx%d, the window's %dx%d", width, height, g_player.surface_w, g_player.surface_h);
    return &g_player;
}

static void MEGLER_CB w_present(void *user)
{
    EGLDisplay d;
    EGLSurface s;
    (void)user;
    /* (Through the EGL the core was given: libEGL is opened at run time, once GRAPHICS_ROOT is set.) */
    if (!real_swap) {
        real_swap = (EGLBoolean(*)(EGLDisplay, EGLSurface))player_egl_resolve("eglSwapBuffers");
        real_current_display = (EGLDisplay(*)(void))player_egl_resolve("eglGetCurrentDisplay");
        real_current_surface = (EGLSurface(*)(EGLint))player_egl_resolve("eglGetCurrentSurface");
        real_read_pixels = (void (*)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *))player_egl_resolve("glReadPixels");
    }
    if (!real_swap || !real_current_display || !real_current_surface) return;
    d = real_current_display();
    s = real_current_surface(EGL_DRAW);
    if (g_shot_wanted && real_read_pixels) {
        void *px = malloc((size_t)g_player.surface_w * (size_t)g_player.surface_h * 4);
        if (px) {
            real_read_pixels(0, 0, g_player.surface_w, g_player.surface_h, GL_RGBA, GL_UNSIGNED_BYTE, px);
            player_shot_pixels(px, g_player.surface_w, g_player.surface_h, g_player.surface_w * 4, true, true);
            free(px);
        }
    }
    if (d != EGL_NO_DISPLAY && s != EGL_NO_SURFACE) real_swap(d, s);
    player_turn_shown();
}

static void MEGLER_CB w_release(void *user) { (void)user; }

/* ---------------------------------------------------------------------------------------------- a Java app's pixels */

/*
 * BlackBerry 10 turns the display under an app whose window is the turned one's size (probe/turnprobe.c): the app's window is the whole screen as it is turned, and no
 * window has a rotation of its own. (One with SCREEN_PROPERTY_ROTATION set, its size the upright one's, is right only where it was upright at first; an app
 * started on its side was squeezed into the upright screen.) A child's size is in the pixels of its parent's buffer.
 */
bool player_window_shape(screen_window_t win, const int size[2])
{
    const bool side = g_player.angle == 90 || g_player.angle == 270;
    const int whole[2] = { side ? g_player.screen_h : g_player.screen_w, side ? g_player.screen_w : g_player.screen_h };
    return screen_set_window_property_iv(win, SCREEN_PROPERTY_BUFFER_SIZE, size) == 0 && screen_set_window_property_iv(win, SCREEN_PROPERTY_SOURCE_SIZE, size) == 0 &&
           screen_set_window_property_iv(win, SCREEN_PROPERTY_SIZE, win == g_player.win ? whole : size) == 0;
}

static bool pixels_window(void)
{
    int usage = SCREEN_USAGE_WRITE | SCREEN_USAGE_NATIVE, format = SCREEN_FORMAT_RGBA8888, size[2];
    if (g_player.mode == 2) return true;
    if (g_player.mode == 1) return false;
    size[0] = g_player.surface_w;
    size[1] = g_player.surface_h;
    if (screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_USAGE, &usage) != 0 ||
        screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_FORMAT, &format) != 0 || !player_window_shape(g_player.win, size) ||
        screen_create_window_buffers(g_player.win, 1) != 0) {
        player_log("window: the window's buffer for pictures was refused (errno %d)", errno);
        return false;
    }
    g_player.mode = 2;
    player_log("window: pictures shown as the window's own buffers, %dx%d", size[0], size[1]);
    return true;
}

/*
 * Screen's RGBA8888 is B, G, R, A in memory: the core's picture as it is. The window has one buffer, which keeps the
 * picture: of each new one only the part that changed goes in. Posting a buffer waits for the compositor to be done with the
 * last post (18.6 ms a picture on the Leap, on the app's render thread, which the main thread then waited for): so the
 * picture's changed part is copied into a picture of the player's own and the render thread goes on at once, and a thread
 * of the player's (poster) carries what changed since its last post into the window's buffer and posts it -- the latest
 * picture, however many came meanwhile. A shot reads the player's picture.
 */
static unsigned char *g_shadow;
static int g_shadow_w, g_shadow_h;               /* its size, the surface's as it was made */
static pthread_mutex_t g_post_lock = PTHREAD_MUTEX_INITIALIZER;   /* the window's buffer, over a post; taken before the other */
static bool g_buffer_new = true;                 /* ... is another than the poster has */
static int g_dirty[4];                           /* left, top, right, bottom of what changed since the last post; empty when right <= left */
static pthread_cond_t g_post_cond = PTHREAD_COND_INITIALIZER;
static bool g_poster;
static bool g_dropped;                           /* the player's picture went as the GPU's window came over this one (player_window_covered) */

static void *poster_main(void *arg)
{
    screen_buffer_t buf = NULL;
    unsigned char *to = NULL;
    int to_stride = 0, w, rect[4], y;
    long long n = 0, posted_us = 0;
    (void)arg;
    for (;;) {
        struct timespec t0, t1;
        pthread_mutex_lock(&g_last_lock);
        while (g_dirty[2] <= g_dirty[0]) pthread_cond_wait(&g_post_cond, &g_last_lock);
        pthread_mutex_unlock(&g_last_lock);
        pthread_mutex_lock(&g_post_lock);
        pthread_mutex_lock(&g_last_lock);
        if (g_buffer_new) {
            to = NULL;
            if (screen_get_window_property_pv(g_player.win, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)&buf) == 0) {
                screen_get_buffer_property_pv(buf, SCREEN_PROPERTY_POINTER, (void **)&to);
                screen_get_buffer_property_iv(buf, SCREEN_PROPERTY_STRIDE, &to_stride);
            }
            g_buffer_new = false;
        }
        /* (The window was turned meanwhile, and nothing drawn since; or it has no buffer.) */
        if (g_dirty[2] <= g_dirty[0] || !g_shadow || !to) {
            g_dirty[0] = g_dirty[1] = g_dirty[2] = g_dirty[3] = 0;
            pthread_mutex_unlock(&g_last_lock);
            pthread_mutex_unlock(&g_post_lock);
            continue;
        }
        w = g_shadow_w;
        rect[0] = g_dirty[0];
        rect[1] = g_dirty[1];
        rect[2] = g_dirty[2] - g_dirty[0];
        rect[3] = g_dirty[3] - g_dirty[1];
        g_dirty[0] = g_dirty[1] = g_dirty[2] = g_dirty[3] = 0;
        for (y = rect[1]; y < rect[1] + rect[3]; y++)
            copy_pixels(to + (size_t)y * (size_t)to_stride + (size_t)rect[0] * 4, g_shadow + ((size_t)y * (size_t)w + (size_t)rect[0]) * 4, (size_t)rect[2] * 4);
        pthread_mutex_unlock(&g_last_lock);
        clock_gettime(CLOCK_MONOTONIC, &t0);
        screen_post_window(g_player.win, buf, 1, rect, 0);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        pthread_mutex_unlock(&g_post_lock);
        posted_us += (t1.tv_sec - t0.tv_sec) * 1000000ll + (t1.tv_nsec - t0.tv_nsec) / 1000;
        if (++n % 300 == 0) player_log("window: 300 posts, %lld us each", posted_us / 300), posted_us = 0;
    }
    return NULL;
}

/* Under g_last_lock. */
static void poster_start(void)
{
    pthread_t t;
    if (!g_poster) g_poster = pthread_create(&t, NULL, poster_main, NULL) == 0;
}

/*
 * The surface is turned (turn.c): the window's buffer another, of the new size, and the player's picture. An app that draws with OpenGL ES
 * makes its window surface again itself, and the buffers with it (egl.c).
 */
static void splash_over(void);

void player_window_turned(void)
{
    int size[2] = { g_player.surface_w, g_player.surface_h };
    splash_over();
    if (g_player.mode != 2) return;
    pthread_mutex_lock(&g_post_lock);
    pthread_mutex_lock(&g_last_lock);
    if (size[0] != g_shadow_w || size[1] != g_shadow_h) {
        g_dropped = false;
        screen_destroy_window_buffers(g_player.win);
        if (!player_window_shape(g_player.win, size) || screen_create_window_buffers(g_player.win, 1) != 0)
            player_log("window: no buffer of %dx%d for the window turned (errno %d)", size[0], size[1], errno);
        free(g_shadow);
        g_last = NULL;
        g_buffer_new = true;
        /* Black until the app's next picture: a window that has shown nothing hides the GPU's over it as well (gpu.c). */
        g_shadow_w = size[0];
        g_shadow_h = size[1];
        g_shadow = (unsigned char *)calloc((size_t)g_shadow_w * (size_t)g_shadow_h, 4);
        g_dirty[0] = g_dirty[1] = 0;
        g_dirty[2] = g_shadow ? g_shadow_w : 0;
        g_dirty[3] = g_shadow ? g_shadow_h : 0;
        poster_start();
        pthread_cond_signal(&g_post_cond);
    }
    pthread_mutex_unlock(&g_last_lock);
    pthread_mutex_unlock(&g_post_lock);
}

static void post_pixels(const void *pixels, int width, int height, int stride, int x0, int y0, int pw, int ph)
{
    int y, w;
    if (!pixels_window()) return;
    pthread_mutex_lock(&g_last_lock);
    if (!g_shadow) {
        g_shadow_w = g_player.surface_w;
        g_shadow_h = g_player.surface_h;
        g_shadow = (unsigned char *)calloc((size_t)g_shadow_w * (size_t)g_shadow_h, 4);
        if (!g_shadow) {
            pthread_mutex_unlock(&g_last_lock);
            return;
        }
        /* (Of one that was let go of nothing is left: all of what is shown now goes in, not the part that changed.) */
        if (g_dropped) {
            x0 = y0 = 0;
            pw = width;
            ph = height;
            g_dropped = false;
        }
    }
    /* (A picture on its way as the window was turned may be of the size before: what of it is in the new one.) */
    w = g_shadow_w;
    if (width > w) width = w;
    if (height > g_shadow_h) height = g_shadow_h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x0 + pw > width) pw = width - x0;
    if (y0 + ph > height) ph = height - y0;
    if (pw <= 0 || ph <= 0) {
        pthread_mutex_unlock(&g_last_lock);
        return;
    }
    poster_start();
    for (y = y0; y < y0 + ph; y++)
        copy_pixels(g_shadow + ((size_t)y * (size_t)w + (size_t)x0) * 4, (const unsigned char *)pixels + (size_t)y * (size_t)stride + (size_t)x0 * 4, (size_t)pw * 4);
    if (g_dirty[2] <= g_dirty[0]) {
        g_dirty[0] = x0;
        g_dirty[1] = y0;
        g_dirty[2] = x0 + pw;
        g_dirty[3] = y0 + ph;
    } else {
        if (x0 < g_dirty[0]) g_dirty[0] = x0;
        if (y0 < g_dirty[1]) g_dirty[1] = y0;
        if (x0 + pw > g_dirty[2]) g_dirty[2] = x0 + pw;
        if (y0 + ph > g_dirty[3]) g_dirty[3] = y0 + ph;
    }
    g_last = g_shadow;
    g_last_w = width;
    g_last_h = height;
    g_last_stride = w * 4;
    if (g_shot_wanted) player_shot_pixels(g_shadow, width, height, w * 4, false, false);
    pthread_cond_signal(&g_post_cond);
    pthread_mutex_unlock(&g_last_lock);
    player_turn_shown();
}

static void splash_over(void);

/*
 * The GPU's window is over this one from now on (gpu.c): the player's picture of what this one shows, which had the app's icon while it started, goes -- one of the screen's size, 8.3 MB on a
 * Passport, that nobody saw from the app's first frame on. It is made again where this window is to show something after all (post_pixels).
 */
void player_window_covered(void)
{
    splash_over();
    pthread_mutex_lock(&g_last_lock);
    if (g_shadow) {
        free(g_shadow);
        g_shadow = NULL;
        g_last = NULL;
        g_dirty[0] = g_dirty[1] = g_dirty[2] = g_dirty[3] = 0;
        g_dropped = true;
    }
    pthread_mutex_unlock(&g_last_lock);
}

static void MEGLER_CB w_present_pixels(void *user, const void *pixels, int width, int height, int stride)
{
    (void)user;
    splash_over();
    if (pixels) post_pixels(pixels, width, height, stride, 0, 0, width, height);
}

static void MEGLER_CB w_present_part(void *user, const void *pixels, int width, int height, int stride, int x, int y, int pw, int ph)
{
    (void)user;
    splash_over();
    if (pixels) post_pixels(pixels, width, height, stride, x, y, pw, ph);
}

/*
 * The app's window posted once more as it is, from the player's own loop: the navigator wants a post within six seconds of an app that it brings back from its card, whatever the app has to draw.
 * Without one it gives up ("failed to re-post. Restore cancelled") and starts nothing more, no app of anybody's, until another card is opened: Kodi did so, whose main thread hung.
 */
void player_window_again(void)
{
    const int part[4] = { 0, 0, 16, 16 };
    screen_buffer_t buf = NULL;
    if (!g_player.win) return;
    pthread_mutex_lock(&g_post_lock);
    if (screen_get_window_property_pv(g_player.win, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)&buf) == 0 && buf) screen_post_window(g_player.win, buf, 1, part, 0);
    pthread_mutex_unlock(&g_post_lock);
}

void player_window_host(megler_window_host *host)
{
    memset(host, 0, sizeof(*host));
    host->attach_device = w_attach;
    host->acquire_target = w_acquire;
    host->present = w_present;
    host->release_target = w_release;
    host->present_pixels = w_present_pixels;
    host->present_pixels_part = w_present_part;
}

/*
 * What Android shows while an app starts (its starting window): here the app's icon on black, at once, for a Java app,
 * whose first picture comes seconds later. The icon is the APK's launcher icon, PNG through the drawing host or WebP.
 *
 * On a thread of its own: the icon looked up in the APK's resources, read, and the window's first buffer took 130 ms, which the core's start waited for. And the
 * icon as it is shown is kept in the app's folder ("splash", of that APK as it is) for its next start.
 */
#define SPLASH_KIND 0x31504c53u                  /* "SLP1" */
typedef struct splash_head { uint32_t kind, side; int64_t size, time; } splash_head;
typedef struct splash { char *apk; megler_gfx_host gfx; } splash;
static pthread_mutex_t g_splash_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_splash_done = PTHREAD_COND_INITIALIZER;
static volatile bool g_splashing;

/* The icon of `side` pixels each way, B, G, R, A premultiplied, malloc'd: as it was kept, or made of the APK's, and kept. NULL: it has none. */
static unsigned char *splash_icon(const splash *s, int side)
{
    char path[1100], part[1110];
    splash_head h, want;
    struct stat st;
    const size_t bytes = (size_t)side * (size_t)side * 4;
    unsigned char *out = (unsigned char *)malloc(bytes), *icon = NULL;
    uint8_t *data = NULL;
    size_t size = 0;
    int iw = 0, ih = 0, x, y, fd;
    memset(&want, 0, sizeof(want));
    if (!out || stat(s->apk, &st) != 0) {
        free(out);
        return NULL;
    }
    want.kind = SPLASH_KIND;
    want.side = (uint32_t)side;
    want.size = (int64_t)st.st_size;
    want.time = (int64_t)st.st_mtime;
    snprintf(path, sizeof(path), "%s/splash", g_player.data_dir);
    fd = open(path, O_RDONLY);
    if (fd >= 0) {
        const bool have = read(fd, &h, sizeof(h)) == (ssize_t)sizeof(h) && !memcmp(&h, &want, sizeof(h)) && read(fd, out, bytes) == (ssize_t)bytes;
        close(fd);
        if (have) return out;
    }
    if (megler_apk_icon(s->apk, &data, &size)) {
        const bool webp = size > 12 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4);
        const bool ok = webp ? megler_webp_size(data, size, &iw, &ih) : s->gfx.image_size && s->gfx.image_size(s->gfx.user, data, size, &iw, &ih);
        if (ok && iw > 0 && ih > 0 && iw <= 1024 && ih <= 1024) {
            icon = (unsigned char *)calloc((size_t)iw * (size_t)ih, 4);
            if (icon && !(webp ? megler_webp_decode(data, size, icon, iw, ih, iw * 4) : s->gfx.image_decode(s->gfx.user, data, size, icon, iw, ih, iw * 4))) {
                free(icon);
                icon = NULL;
            }
        }
        megler_free(data);
    }
    if (!icon) {
        free(out);
        return NULL;
    }
    /* (Sampled bilinearly, its alpha over black: premultiplied, it is the colour as it is.) */
    for (y = 0; y < side; y++) {
        const int fy = (2 * y + 1) * ih - side, y0 = fy <= 0 ? 0 : fy / (2 * side), wy = fy <= 0 || y0 >= ih - 1 ? 0 : (fy % (2 * side)) * 256 / (2 * side);
        const int y1 = y0 + 1 < ih ? y0 + 1 : y0;
        for (x = 0; x < side; x++) {
            const int fx = (2 * x + 1) * iw - side, x0 = fx <= 0 ? 0 : fx / (2 * side), wx = fx <= 0 || x0 >= iw - 1 ? 0 : (fx % (2 * side)) * 256 / (2 * side);
            const int x1 = x0 + 1 < iw ? x0 + 1 : x0;
            const unsigned char *p00 = icon + ((size_t)y0 * (size_t)iw + (size_t)x0) * 4, *p01 = icon + ((size_t)y0 * (size_t)iw + (size_t)x1) * 4;
            const unsigned char *p10 = icon + ((size_t)y1 * (size_t)iw + (size_t)x0) * 4, *p11 = icon + ((size_t)y1 * (size_t)iw + (size_t)x1) * 4;
            unsigned char *to = out + ((size_t)y * (size_t)side + (size_t)x) * 4;
            int c;
            for (c = 0; c < 4; c++) {
                const int top = p00[c] * (256 - wx) + p01[c] * wx, bot = p10[c] * (256 - wx) + p11[c] * wx;
                to[c] = (unsigned char)((top * (256 - wy) + bot * wy + 32768) >> 16);
            }
            to[3] = 255;
        }
    }
    free(icon);
    snprintf(part, sizeof(part), "%s.part", path);
    fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        const bool kept = write(fd, &want, sizeof(want)) == (ssize_t)sizeof(want) && write(fd, out, bytes) == (ssize_t)bytes;
        close(fd);
        if (!kept || rename(part, path) != 0) unlink(part);
    }
    return out;
}

static void splash_show(const splash *s)
{
    const int w = g_player.surface_w, h = g_player.surface_h, side = w * 3 / 10, ox = (w - side) / 2, oy = (h - side) / 2;      /* about 30% of the screen's width, centred */
    unsigned char *pic = (unsigned char *)malloc((size_t)w * (size_t)h * 4), *icon;
    int x, y;
    if (!pic) return;
    for (x = 0; x < w * h; x++) ((uint32_t *)pic)[x] = 0xFF000000u;
    icon = splash_icon(s, side);
    if (icon)
        for (y = 0; y < side; y++) memcpy(pic + ((size_t)(oy + y) * (size_t)w + (size_t)ox) * 4, icon + (size_t)y * (size_t)side * 4, (size_t)side * 4);
    post_pixels(pic, w, h, w * 4, 0, 0, w, h);
    free(pic);
    player_log("window: the starting picture shown (%s)", icon ? "the app's icon" : "no icon");
    free(icon);
}

static void *splash_main(void *arg)
{
    splash *s = (splash *)arg;
    splash_show(s);
    pthread_mutex_lock(&g_splash_lock);
    g_splashing = false;
    pthread_cond_broadcast(&g_splash_done);
    pthread_mutex_unlock(&g_splash_lock);
    free(s->apk);
    free(s);
    return NULL;
}

/* Before the app's first picture, and before the window is turned: the starting picture is there by then. */
static void splash_over(void)
{
    if (!g_splashing) return;
    pthread_mutex_lock(&g_splash_lock);
    while (g_splashing) pthread_cond_wait(&g_splash_done, &g_splash_lock);
    pthread_mutex_unlock(&g_splash_lock);
}

void player_splash(const char *apk, const megler_gfx_host *gfx)
{
    splash *s = (splash *)calloc(1, sizeof(*s));
    pthread_attr_t a;
    pthread_t t;
    if (!s || !(s->apk = strdup(apk))) {
        free(s);
        return;
    }
    s->gfx = *gfx;
    g_splashing = true;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, splash_main, s) != 0) splash_main(s);
    pthread_attr_destroy(&a);
}
