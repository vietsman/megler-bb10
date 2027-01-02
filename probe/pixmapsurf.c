/*
 * A pixmap of Screen's as the surface OpenGL ES draws on, and the same pixmap as another context's texture: what it costs beside glReadPixels, whether what was drawn is in its memory, and whether the
 * texture has it. For a TextureView's frames, which are read back (152 ms for 720 x 720 on a Leap).
 *
 *   pixmapsurf [side, 720]
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <screen/screen.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static screen_context_t scr;
static screen_pixmap_t pixmap(int w, int h, int usage, int format, unsigned char **mem, int *stride)
{
    screen_pixmap_t p = NULL;
    screen_buffer_t b = NULL;
    const int size[2] = { w, h };
    if (screen_create_pixmap(&p, scr)) { printf("no pixmap: %s\n", strerror(errno)); return NULL; }
    screen_set_pixmap_property_iv(p, SCREEN_PROPERTY_USAGE, &usage);
    screen_set_pixmap_property_iv(p, SCREEN_PROPERTY_FORMAT, &format);
    screen_set_pixmap_property_iv(p, SCREEN_PROPERTY_BUFFER_SIZE, size);
    if (screen_create_pixmap_buffer(p)) { printf("no buffer: %s\n", strerror(errno)); return NULL; }
    screen_get_pixmap_property_pv(p, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)&b);
    *mem = NULL;
    screen_get_buffer_property_pv(b, SCREEN_PROPERTY_POINTER, (void **)mem);
    screen_get_buffer_property_iv(b, SCREEN_PROPERTY_STRIDE, stride);
    return p;
}
static GLuint prog(void)
{
    static const char *const src[2] = { "attribute vec2 p; varying vec2 t; void main() { t = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }",
                                        "precision mediump float; varying vec2 t; uniform sampler2D s; uniform float k; void main() { gl_FragColor = k > 0.5 ? texture2D(s, t) : vec4(t, 1.0, 1.0); }" };
    GLuint g = glCreateProgram();
    int i;
    for (i = 0; i < 2; i++) { GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER); glShaderSource(s, 1, &src[i], NULL); glCompileShader(s); glAttachShader(g, s); }
    glBindAttribLocation(g, 0, "p");
    glLinkProgram(g);
    glUseProgram(g);
    return g;
}
static void quad(void)
{
    static const float q[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q);
    glEnableVertexAttribArray(0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
int main(int argc, char **argv)
{
    const int n = argc > 1 ? atoi(argv[1]) : 720;
    static const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLint at[] = { EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_SURFACE_TYPE, EGL_PIXMAP_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE }, pb[] = { EGL_WIDTH, n, EGL_HEIGHT, n, EGL_NONE };
    PFNEGLCREATEIMAGEKHRPROC image = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC target = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    EGLDisplay d;
    EGLConfig c, cp;
    EGLint k = 0, kp = 0, types = 0;
    EGLContext x, y;
    EGLSurface s[2], bs;
    screen_pixmap_t p[2];
    unsigned char *mem[2], *px = malloc((size_t)n * n * 4);
    int stride[2], i, usages[] = { SCREEN_USAGE_OPENGL_ES2 | SCREEN_USAGE_NATIVE, SCREEN_USAGE_OPENGL_ES2 | SCREEN_USAGE_NATIVE | SCREEN_USAGE_READ | SCREEN_USAGE_WRITE }, u;
    double t;
    if (screen_create_context(&scr, SCREEN_APPLICATION_CONTEXT)) { printf("no Screen: %s\n", strerror(errno)); return 1; }
    d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    { EGLint a = 0, b = 0; EGLBoolean r = eglInitialize(d, &a, &b); printf("display %p, initialised %d, %d.%d (0x%x)\n", (void *)d, (int)r, (int)a, (int)b, eglGetError()); }
    eglChooseConfig(d, at, &c, 1, &k);
    printf("configurations for pixmaps: %d (error 0x%x)\n", (int)k, eglGetError());
    if (!k) return 1;
    eglGetConfigAttrib(d, c, EGL_SURFACE_TYPE, &types);
    at[9] = EGL_PBUFFER_BIT;
    eglChooseConfig(d, at, &cp, 1, &kp);
    x = eglCreateContext(d, c, EGL_NO_CONTEXT, ca);
    y = eglCreateContext(d, c, EGL_NO_CONTEXT, ca);
    printf("surface types 0x%x, extensions with image: %s\n", (int)types, strstr(eglQueryString(d, EGL_EXTENSIONS), "image_pixmap") ? "pixmap" : strstr(eglQueryString(d, EGL_EXTENSIONS), "KHR_image") ? "KHR_image" : "none");
    for (u = 0; u < 2; u++) {
        GLuint tex, g;
        EGLImageKHR im;
        double draw = 0, fin = 0, cur = 0, copy = 0, other = 0;
        int right = 0, seen = 0;
        for (i = 0; i < 2; i++) {
            if (!(p[i] = pixmap(n, n, usages[u], SCREEN_FORMAT_RGBA8888, &mem[i], &stride[i]))) return 1;
            s[i] = eglCreatePixmapSurface(d, c, p[i], NULL);
            printf("usage 0x%x: surface %s (0x%x), memory %p, rows of %d\n", usages[u], s[i] == EGL_NO_SURFACE ? "refused" : "made", eglGetError(), mem[i], stride[i]);
            if (s[i] == EGL_NO_SURFACE) return 1;
        }
        eglMakeCurrent(d, s[0], s[0], x);
        g = prog();
        glViewport(0, 0, n, n);
        for (i = 0; i < 40; i++) {
            t = ms(); eglMakeCurrent(d, s[i & 1], s[i & 1], x); cur += ms() - t;
            t = ms(); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); quad(); draw += ms() - t;
            t = ms(); glFinish(); fin += ms() - t;
            t = ms(); if (mem[i & 1]) { int r; for (r = 0; r < n; r++) memcpy(px + r * n * 4, mem[i & 1] + r * stride[i & 1], n * 4); } copy += ms() - t;
            right += px[(n - 1) * n * 4 + 4 * 2 + 2] < 20 && px[(n / 2) * n * 4 + 4 * (n / 2)] > 240;
        }
        printf("  a frame's ms: %.2f made current, %.2f drawn, %.2f finished, %.2f copied out of its memory; right in memory %d of 40; bytes at the first row's middle %d %d %d %d, the last's %d %d %d %d\n", cur / 40, draw / 40,
               fin / 40, copy / 40, right, px[4 * (n / 2)], px[4 * (n / 2) + 1], px[4 * (n / 2) + 2], px[4 * (n / 2) + 3], px[(n - 1) * n * 4 + 4 * (n / 2)], px[(n - 1) * n * 4 + 4 * (n / 2) + 1],
               px[(n - 1) * n * 4 + 4 * (n / 2) + 2], px[(n - 1) * n * 4 + 4 * (n / 2) + 3]);
        (void)g;
        /* The other context, not of its group: the pixmap as a texture, drawn on a small surface and read. */
        { EGLint small[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE }; bs = eglCreatePbufferSurface(d, kp ? cp : c, small); }
        printf("  a pbuffer: 0x%x\n", eglGetError());
        eglMakeCurrent(d, bs, bs, y);
        im = image ? image(d, EGL_NO_CONTEXT, EGL_NATIVE_PIXMAP_KHR, (EGLClientBuffer)p[0], NULL) : EGL_NO_IMAGE_KHR;
        printf("  an image of it: %s (0x%x)\n", im == EGL_NO_IMAGE_KHR ? "refused" : "made", eglGetError());
        if (im != EGL_NO_IMAGE_KHR) {
            unsigned char small[4];
            g = prog();
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D, tex);
            target(GL_TEXTURE_2D, im);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glUniform1f(glGetUniformLocation(g, "k"), 1);
            glViewport(0, 0, 64, 64);
            for (i = 0; i < 10; i++) {
                /* Drawn anew by the first, another colour each time, and looked at by the second, which binds nothing anew. */
                eglMakeCurrent(d, s[0], s[0], x);
                glClearColor(i / 10.0f, 0.5f, 0, 1); glClear(GL_COLOR_BUFFER_BIT); glFinish();
                eglMakeCurrent(d, bs, bs, y);
                t = ms(); quad(); glFinish(); other += ms() - t;
                glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, small);
                seen += abs(small[0] - i * 255 / 10) < 3 && abs(small[1] - 127) < 3;
            }
            printf("  the texture has what was drawn: %d of 10 (%.2f ms each); GL error 0x%x\n", seen, other / 10, glGetError());
        }
        eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        for (i = 0; i < 2; i++) { eglDestroySurface(d, s[i]); screen_destroy_pixmap(p[i]); }
    }
    bs = eglCreatePbufferSurface(d, kp ? cp : c, pb);
    eglMakeCurrent(d, bs, bs, x);
    glViewport(0, 0, n, n);
    { double fin = 0, rd = 0; for (i = 0; i < 6; i++) { glClear(GL_COLOR_BUFFER_BIT); quad(); t = ms(); glFinish(); fin += ms() - t; t = ms(); glReadPixels(0, 0, n, n, GL_RGBA, GL_UNSIGNED_BYTE, px); rd += ms() - t; }
      printf("as now, a pbuffer: %.2f ms finished, %.2f ms glReadPixels\n", fin / 6, rd / 6); }
    return 0;
}
