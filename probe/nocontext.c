/*
 * nocontext: what BlackBerry 10's OpenGL ES does for a thread with no context current, and where: libGLESv2 calls through the table of libEGL's _egl_default_context (24 bytes into it) then, every entry of
 * which is eglFaultHandler, and that looks for what was meant. The table before and after EGL is begun, then calls made with every entry a function that does nothing, by itself and with a context elsewhere.
 */
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static int nothing(void) { return 0; }
static int look(const char *when, int change)
{
    uint8_t *c = (uint8_t *)dlsym(RTLD_DEFAULT, "_egl_default_context");
    uint32_t *t, h;
    Dl_info in;
    int n = 0;
    if (!c) { printf("%s: no _egl_default_context\n", when); return 0; }
    t = *(uint32_t **)(c + 24);
    printf("%s: the context %p, its words:", when, (void *)c);
    for (n = 0; n < 12; n++) printf(" %x", ((uint32_t *)c)[n]);
    printf("\n");
    if (!t) return 0;
    h = t[0];
    for (n = 0; n < 4096 && t[n] == h; n++) {}
    memset(&in, 0, sizeof(in));
    dladdr((void *)(uintptr_t)h, &in);
    printf("  its table %p: %d entries the same, %x (%s %s +%x), then %x %x\n", (void *)t, n, h, in.dli_fname ? in.dli_fname : "?", in.dli_sname ? in.dli_sname : "?", (unsigned)(h - (uintptr_t)in.dli_fbase), t[n], t[n + 1]);
    if (change) { int i; for (i = 0; i < n; i++) t[i] = (uint32_t)(uintptr_t)nothing; }
    fflush(stdout);
    return n;
}
static void *calls(void *arg)
{
    GLuint t = 5;
    printf("  calls with no context, %s:", (const char *)arg); fflush(stdout);
    glDeleteTextures(1, &t); printf(" deleted"); fflush(stdout);
    glGenTextures(1, &t); printf(" made %u", t);
    glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT);
    printf(" shader %u, error %x, string %p, uniform %d\n", glCreateShader(GL_VERTEX_SHADER), glGetError(), (const void *)glGetString(GL_RENDERER), glGetUniformLocation(1, "x")); fflush(stdout);
    return NULL;
}
int main(int argc, char **argv)
{
    const int change = argc < 2;            /* (with an argument the table stays as it is, and nothing is called without a context) */
    static const EGLint want[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE }, two[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE }, size[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    EGLDisplay d;
    EGLConfig c;
    EGLContext x;
    EGLSurface s;
    EGLint n = 0;
    pthread_t t;
    (void)argv;
    look("before EGL", 0);
    d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    look("a display", 0);
    eglInitialize(d, NULL, NULL);
    look("begun", change);
    if (change) calls("in the first thread");
    printf("a configuration: %d of %d\n", eglChooseConfig(d, want, &c, 1, &n), n);
    x = eglCreateContext(d, c, EGL_NO_CONTEXT, two);
    printf("the context %p, error %x\n", x, eglGetError());
    s = eglCreatePbufferSurface(d, c, size);
    printf("the surface %p, error %x\n", s, eglGetError());
    { const int r = eglMakeCurrent(d, s, s, x); printf("current: %d, error %x\n", r, eglGetError()); }
    look("a context current", 0);
    if (change) pthread_create(&t, NULL, calls, (void *)"in another thread, a context current in the first");
    if (change) pthread_join(t, NULL);
    { GLuint tex = 0; glGenTextures(1, &tex); printf("with a context: texture %u, %s, error %x\n", tex, glGetString(GL_RENDERER) ? (const char *)glGetString(GL_RENDERER) : "no name", glGetError()); }
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (change) calls("in the first again, its context let go of");
    eglTerminate(d);
    look("ended", 0);
    if (change) calls("after the end");
    return 0;
}
