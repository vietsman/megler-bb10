/*
 * The core's EGL and OpenGL ES on BlackBerry 10: the phone's own libEGL and libGLESv2, of Android's soft-float calls like
 * the core's own adapters (ndk/mg_egl.c's w_* functions), so nothing is converted on the way -- but for what the core asks
 * of ANGLE to reach a shell's window:
 *
 *   eglQueryDisplayAttribEXT(EGL_DEVICE_EXT) and eglQueryDeviceAttribEXT(EGL_D3D11_DEVICE_ANGLE): a device that is a token,
 *     so that the core takes the shell's window (window.c: attach_device, acquire_target);
 *   eglCreatePbufferFromClientBuffer(EGL_D3D_TEXTURE_ANGLE, <the shell's target>): the target is this player's Screen
 *     window, and a window surface of it is made -- the app draws straight into the window, and present swaps it.
 *
 * As on iOS, where the same three are done over EAGL (megler-ios app/ios/MGEGL.m).
 */
#include "player.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>

#define EGL_DEVICE_EXT 0x322C
#define EGL_D3D11_DEVICE_ANGLE 0x33A1
#define EGL_D3D_TEXTURE_ANGLE 0x33A3

typedef intptr_t attrib_t;

static void *g_egl, *g_gles;
static int g_device_token, g_d3d_token;
static EGLSurface (*real_from_client)(EGLDisplay, EGLenum, EGLClientBuffer, EGLConfig, const EGLint *);
static EGLSurface (*real_window_surface)(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *);
static EGLBoolean (*real_config_attrib)(EGLDisplay, EGLConfig, EGLint, EGLint *);

/*
 * OpenGL ES called by a thread that has no context current. Android's library does nothing then and gives 0. BlackBerry 10's calls through the table of a context of its own (libEGL.so.1's
 * _egl_default_context, the table 24 bytes into it), every one of whose 188 entries is the same function, eglFaultHandler: it looks who called, and goes on to what the display has under that name.
 * Where the display has no OpenGL ES yet, for no context was ever made, that is nothing, and the look or the call ends the app: Telegram did so in its first seconds, 13.4 on a Passport at the call
 * (host/mg_gl_lost.h goes on behind that one), 13.0 on a Leap in the look. So the entries are a function that does nothing (probe/nocontext.c). One whose thread has a context never comes by there.
 */
static int with_no_context(void)
{
    static int said;
    if (!__sync_lock_test_and_set(&said, 1)) player_log("egl: OpenGL ES called by a thread with no context current: nothing is done, as on Android (said once)");
    return 0;
}

static void no_context_begin(void)
{
    enum { AT = 24, LEAST = 100, MOST = 4096 };
    uint8_t *context = g_egl ? (uint8_t *)dlsym(g_egl, "_egl_default_context") : NULL;
    uint32_t *table = NULL, was = 0;
    Dl_info in;
    int n = 0, i;
    memset(&in, 0, sizeof(in));
    if (context) table = *(uint32_t **)(context + AT);
    if (table && (was = table[0]) != 0) while (n < MOST && table[n] == was) n++;
    /* (Of another make than the one that is known, it is left alone.) */
    if (n < LEAST || !dladdr((void *)(uintptr_t)was, &in) || !in.dli_fname || !strstr(in.dli_fname, "libEGL")) {
        player_log("egl: what OpenGL ES does with no context current is not known here (%d entries): left as it is", n);
        return;
    }
    for (i = 0; i < n; i++) table[i] = (uint32_t)(uintptr_t)with_no_context;
}

static void libraries_open(void)
{
    g_egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!g_egl) g_egl = dlopen("libEGL.so", RTLD_NOW | RTLD_GLOBAL);
    g_gles = dlopen("libGLESv2.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!g_gles) g_gles = dlopen("libGLESv2.so", RTLD_NOW | RTLD_GLOBAL);
    if (!g_egl || !g_gles) player_log("egl: libEGL %s, libGLESv2 %s (%s)", g_egl ? "loaded" : "NOT loaded", g_gles ? "loaded" : "NOT loaded", dlerror());
    no_context_begin();
}

static void *native(const char *name)
{
    /* (Once, whichever thread comes first: the window's, ahead of the first frame, or the app's own EGL.) */
    static player_once_t once = PLAYER_ONCE;
    void *p = NULL;
    player_once(&once, libraries_open);
    if (g_egl) p = dlsym(g_egl, name);
    if (!p && g_gles) p = dlsym(g_gles, name);
    /*
     * An extension's function is not among the libraries' symbols: the driver hands it out by eglGetProcAddress alone
     * (glGetGraphicsResetStatusEXT of EXT_robustness, which Chromium's WebView called through a null pointer, on the Leap
     * 2026-12-16). What neither has is said once.
     */
    if (!p && g_egl) {
        static void *(*gpa)(const char *);
        if (!gpa) gpa = (void *(*)(const char *))dlsym(g_egl, "eglGetProcAddress");
        if (gpa) p = gpa(name);
        if (!p) {
            static char said[32][48];
            static int nsaid;
            static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
            int i, known = 0;
            pthread_mutex_lock(&lock);
            for (i = 0; i < nsaid; i++)
                if (!strcmp(said[i], name)) { known = 1; break; }
            if (!known && nsaid < 32) {
                strncpy(said[nsaid], name, sizeof(said[0]) - 1);
                said[nsaid][sizeof(said[0]) - 1] = 0;
                nsaid++;
            }
            pthread_mutex_unlock(&lock);
            if (!known) player_log("egl: %s is not BB10's: NULL to whoever asks", name);
        }
    }
    return p;
}

static EGLBoolean p_query_display_attrib(EGLDisplay d, EGLint attribute, attrib_t *value)
{
    (void)d;
    if (attribute != EGL_DEVICE_EXT || !value) return EGL_FALSE;
    *value = (attrib_t)&g_device_token;
    return EGL_TRUE;
}

static EGLBoolean p_query_device_attrib(void *device, EGLint attribute, attrib_t *value)
{
    if (device != &g_device_token || attribute != EGL_D3D11_DEVICE_ANGLE || !value) return EGL_FALSE;
    *value = (attrib_t)&g_d3d_token;
    return EGL_TRUE;
}

static EGLSurface p_from_client_buffer(EGLDisplay d, EGLenum type, EGLClientBuffer buffer, EGLConfig config, const EGLint *attribs)
{
    if (type == EGL_D3D_TEXTURE_ANGLE && buffer == (EGLClientBuffer)&g_player) {
        EGLint surface_type = 0, red = 8, alpha = 8;
        EGLSurface s;
        if (!real_window_surface) real_window_surface = native("eglCreateWindowSurface");
        if (!real_config_attrib) real_config_attrib = native("eglGetConfigAttrib");
        if (real_config_attrib) {
            real_config_attrib(d, config, EGL_SURFACE_TYPE, &surface_type);
            real_config_attrib(d, config, EGL_RED_SIZE, &red);
            real_config_attrib(d, config, EGL_ALPHA_SIZE, &alpha);
            /* (Only a configuration for windows makes one; the core tries its candidates in turn.) */
            if (!(surface_type & EGL_WINDOW_BIT)) return EGL_NO_SURFACE;
        }
        if (!real_window_surface || !player_window_gl(g_player.surface_w, g_player.surface_h)) return EGL_NO_SURFACE;
        s = real_window_surface(d, config, (EGLNativeWindowType)g_player.win, NULL);
        player_log("egl: the app's window surface on the Screen window: %s (config R%d A%d)", s != EGL_NO_SURFACE ? "made" : "refused", red, alpha);
        return s;
    }
    if (!real_from_client) real_from_client = native("eglCreatePbufferFromClientBuffer");
    return real_from_client ? real_from_client(d, type, buffer, config, attribs) : EGL_NO_SURFACE;
}

/* ANGLE's display of a platform (Direct3D 11, with ANGLE's attributes): the phone's one display, whatever was asked. */
static EGLDisplay p_platform_display(EGLenum platform, void *native_display, const void *attribs)
{
    static EGLDisplay (*get)(EGLNativeDisplayType);
    (void)platform;
    (void)native_display;
    (void)attribs;
    if (!get) get = (EGLDisplay(*)(EGLNativeDisplayType))native("eglGetDisplay");
    return get ? get(EGL_DEFAULT_DISPLAY) : EGL_NO_DISPLAY;
}

/*
 * glGetInternalformativ, which BB10's libGLESv2 has and which ends whoever calls it: every other function of OpenGL ES 3 there takes the
 * driver's out of the table at +36, this one out of the extensions' at +40, which is long over at 748, and calls the NULL it finds (10.3.1's
 * library and a Passport's 10.3.3, at the same address). A Leap's graphics processor, of OpenGL ES 2, is never asked; ANGLE, by which the
 * WebView draws, asks it of each format as it begins with OpenGL ES 3: Google's sign-in page ended Play Store so on a Passport (issue 1 of
 * megler-bb10, 2026-12-28). So the answer is made here of what OpenGL ES 3.0 promises (6.1.15): as many samples as GL_MAX_SAMPLES for the
 * formats of colour, depth and stencil, none for whole numbers -- and none for floating point, which an extension brings and promises nothing of.
 */
static void p_internal_format(GLenum target, GLenum format, GLenum what, GLsizei room, GLint *out)
{
    static void (*integer)(GLenum, GLint *);
    static void (*enable)(GLenum);
    GLint most = 0, count = 0;
    if (!integer) integer = (void (*)(GLenum, GLint *))native("glGetIntegerv");
    if (!enable) enable = (void (*)(GLenum))native("glEnable");
    switch (format) {
    case GL_R8: case GL_RG8: case GL_RGB8: case GL_RGB565: case GL_RGBA4: case GL_RGB5_A1: case GL_RGBA8: case GL_RGB10_A2:
    case GL_SRGB8_ALPHA8: case 0x93A1: /* GL_BGRA8_EXT */ case GL_DEPTH_COMPONENT16: case GL_DEPTH_COMPONENT24: case GL_DEPTH_COMPONENT32F:
    case GL_DEPTH24_STENCIL8: case GL_DEPTH32F_STENCIL8: case GL_STENCIL_INDEX8:
        if (integer) integer(GL_MAX_SAMPLES, &most);
        break;
    case GL_R8I: case GL_R8UI: case GL_R16I: case GL_R16UI: case GL_R32I: case GL_R32UI: case GL_RG8I: case GL_RG8UI: case GL_RG16I:
    case GL_RG16UI: case GL_RG32I: case GL_RG32UI: case GL_RGBA8I: case GL_RGBA8UI: case GL_RGBA16I: case GL_RGBA16UI: case GL_RGBA32I:
    case GL_RGBA32UI: case GL_RGB10_A2UI:
    case GL_R16F: case GL_RG16F: case GL_RGB16F: case GL_RGBA16F: case GL_R32F: case GL_RG32F: case GL_RGBA32F: case GL_R11F_G11F_B10F:
        break;
    default: target = 0;           /* nothing is drawn into such a format */
    }
    if (target != GL_RENDERBUFFER || (what != GL_NUM_SAMPLE_COUNTS && what != GL_SAMPLES)) {
        if (what == GL_NUM_SAMPLE_COUNTS && room > 0 && out) *out = 0;       /* (Skia reads it without a look at the error.) */
        if (enable) enable(0);     /* GL_INVALID_ENUM, as its own answer would be */
        return;
    }
    /* The greatest first: 4, 2. */
    for (; most > 1; most >>= 1, count++) {
        if (what == GL_SAMPLES && count < room && out) out[count] = most;
    }
    if (what == GL_NUM_SAMPLE_COUNTS && room > 0 && out) *out = count;
}

void *player_egl_resolve(const char *name)
{
    if (!strcmp(name, "eglGetPlatformDisplayEXT") || !strcmp(name, "eglGetPlatformDisplay")) return (void *)p_platform_display;
    if (!strcmp(name, "eglQueryDisplayAttribEXT")) return (void *)p_query_display_attrib;
    if (!strcmp(name, "eglQueryDeviceAttribEXT")) return (void *)p_query_device_attrib;
    if (!strcmp(name, "eglCreatePbufferFromClientBuffer")) return (void *)p_from_client_buffer;
    if (!strcmp(name, "glGetInternalformativ")) return (void *)p_internal_format;
    return native(name);
}

/* The window's buffers for OpenGL ES: once, before EGL makes its surface on it (as the graphics probe did, probe/mg_gfx.c). */
bool player_window_gl(int width, int height)
{
    static int had[3];
    int usage = SCREEN_USAGE_OPENGL_ES2, format = SCREEN_FORMAT_RGBA8888, size[2];
    if (g_player.mode == 1) {
        if (had[0] == width && had[1] == height && had[2] == g_player.angle) return true;
        /* (The surface is another since: the app has let go of its last one, and makes it anew.) */
        screen_destroy_window_buffers(g_player.win);
        player_log("egl: the window's buffers again, %dx%d turned %d", width, height, g_player.angle);
    }
    if (g_player.mode == 2) {
        player_log("egl: the window already shows pixels: no OpenGL ES surface on it");
        return false;
    }
    size[0] = width;
    size[1] = height;
    if (screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_USAGE, &usage) != 0 ||
        screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_FORMAT, &format) != 0 || !player_window_shape(g_player.win, size) ||
        screen_create_window_buffers(g_player.win, 2) != 0) {
        player_log("egl: the window's buffers for OpenGL ES were refused (errno %d)", errno);
        return false;
    }
    g_player.mode = 1;
    had[0] = width;
    had[1] = height;
    had[2] = g_player.angle;
    return true;
}
