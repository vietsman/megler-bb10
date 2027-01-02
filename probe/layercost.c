/*
 * What a layer costs on the Leap's Adreno 225: a picture of 720 x 1280 with a depth and stencil buffer, and in the middle of its drawing N layers, each drawn into a texture of its own and put on. The layer's
 * box is `h` rows of the 720; its texture as large as the picture or as the box; with the stencil buffer tied to it or without; the box cleared by the scissor or the whole; the picture's own drawing cut in
 * two by each, or all layers made first. Each finished (glFinish), ms a frame.
 */
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <screen/screen.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static GLint u_k;
static GLuint prog(void)
{
    static const char *const src[2] = { "attribute vec2 p; attribute vec2 t; varying vec2 v; void main() { v = t; gl_Position = vec4(p, 0.0, 1.0); }",
                                        "precision mediump float; varying vec2 v; uniform sampler2D s; uniform float k; void main() { gl_FragColor = k > 0.5 ? texture2D(s, v) : vec4(v, 1.0, 1.0) * 0.5; }" };
    GLuint g = glCreateProgram();
    int i;
    for (i = 0; i < 2; i++) { GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER); glShaderSource(s, 1, &src[i], NULL); glCompileShader(s); glAttachShader(g, s); }
    glBindAttribLocation(g, 0, "p"); glBindAttribLocation(g, 1, "t");
    glLinkProgram(g); glUseProgram(g);
    u_k = glGetUniformLocation(g, "k");
    return g;
}
static void quad(int w, int h, int x, int y, int qw, int qh, float u, float v)
{
    const float l = 2.0f * x / w - 1, r = 2.0f * (x + qw) / w - 1, t = 2.0f * y / h - 1, b = 2.0f * (y + qh) / h - 1;
    const float p[16] = { l, t, 0, 0, r, t, u, 0, l, b, 0, v, r, b, u, v };
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, p); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, p + 2);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
typedef struct { GLuint tex, fbo; int w, h; } tgt;
static void target(tgt *t, int w, int h, GLuint ds)
{
    glGenTextures(1, &t->tex); glBindTexture(GL_TEXTURE_2D, t->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &t->fbo); glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
    if (ds) { glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, ds); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, ds); }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) printf("not complete\n");
    t->w = w; t->h = h;
}
int main(void)
{
    static const EGLint at[] = { EGL_RED_SIZE, 8, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE }, ca[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE }, pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    enum { W = 720, H = 1280 };
    screen_context_t scr;
    EGLDisplay d; EGLConfig c; EGLint n; EGLContext x; EGLSurface s;
    GLuint ds, dsmall;
    tgt pic, bare, big[2], bigd[2], small[2], smalld[2];
    int i, k, j, rows, box;
    const char *names[] = { "full texture, stencil (as now)", "full texture, no stencil", "box's texture, no stencil", "box's texture, its own small stencil", "as now, all layers made before the picture", "box's texture, no stencil, made before", "as now, the picture without a stencil", "box's, none, the picture without a stencil" };
    screen_create_context(&scr, SCREEN_APPLICATION_CONTEXT);
    d = eglGetDisplay(EGL_DEFAULT_DISPLAY); eglInitialize(d, NULL, NULL); eglChooseConfig(d, at, &c, 1, &n);
    x = eglCreateContext(d, c, EGL_NO_CONTEXT, ca); s = eglCreatePbufferSurface(d, c, pb); eglMakeCurrent(d, s, s, x);
    prog(); glDisable(GL_DEPTH_TEST); glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); glEnable(GL_SCISSOR_TEST);
    glGenRenderbuffers(1, &ds); glBindRenderbuffer(GL_RENDERBUFFER, ds); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES, W, H);
    target(&pic, W, H, ds); target(&bare, W, H, 0);
    for (box = 0; box < 2; box++) {
        rows = box ? 800 : 96;
        glGenRenderbuffers(1, &dsmall); glBindRenderbuffer(GL_RENDERBUFFER, dsmall); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES, W, rows);
        for (i = 0; i < 2; i++) { target(&bigd[i], W, H, ds); target(&big[i], W, H, 0); target(&small[i], W, rows, 0); target(&smalld[i], W, rows, dsmall); }
        printf("layers of 720 x %d:\n", rows);
        for (k = 0; k < 8; k++) {
            double t[3] = { 0, 0, 0 };
            int m;
            for (m = 0; m < 3; m++) {
                const int layers = m * 4;
                double at0 = 0;
                for (i = 0; i < 12; i++) {
                    const bool first = k == 4 || k == 5, tiny = k == 2 || k == 3 || k == 5 || k == 7;
                    const tgt *p = k >= 6 ? &bare : &pic, *l = k == 0 || k == 4 || k == 6 ? bigd : k == 1 ? big : k == 3 ? smalld : small;
                    if (i == 2) { glFinish(); at0 = ms(); }
                    for (j = 0; j < layers && first; j++) {
                        glBindFramebuffer(GL_FRAMEBUFFER, l[j & 1].fbo); glViewport(0, 0, l[j & 1].w, l[j & 1].h); glScissor(0, tiny ? 0 : 200, W, rows);
                        glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); glUniform1f(u_k, 0); quad(l[j & 1].w, l[j & 1].h, 20, tiny ? 10 : 210, 600, rows - 20, 1, 1);
                    }
                    glBindFramebuffer(GL_FRAMEBUFFER, p->fbo); glViewport(0, 0, W, H); glScissor(0, 0, W, H);
                    glUniform1f(u_k, 0); quad(W, H, 0, 0, W, H, 1, 1);
                    for (j = 0; j < layers; j++) {
                        const tgt *q = &l[j & 1];
                        if (!first) {
                            glBindFramebuffer(GL_FRAMEBUFFER, q->fbo); glViewport(0, 0, q->w, q->h); glScissor(0, tiny ? 0 : 200, W, rows);
                            glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); glUniform1f(u_k, 0); quad(q->w, q->h, 20, tiny ? 10 : 210, 600, rows - 20, 1, 1);
                            glBindFramebuffer(GL_FRAMEBUFFER, p->fbo); glViewport(0, 0, W, H);
                        }
                        glScissor(0, 200, W, rows); glBindTexture(GL_TEXTURE_2D, q->tex); glUniform1f(u_k, 1); quad(W, H, 0, 200, W, rows, 1, tiny ? 1 : (float)rows / H);
                        glUniform1f(u_k, 0); glScissor(0, 0, W, H); quad(W, H, 40, 40 + j * 20, 200, 16, 1, 1);
                    }
                    glFinish();
                }
                t[m] = (ms() - at0) / 10;
            }
            printf("  %-46s none %5.1f  four %5.1f  eight %5.1f  -> %.1f a layer\n", names[k], t[0], t[1], t[2], (t[2] - t[0]) / 8);
        }
    }
    printf("error 0x%x\n", glGetError());
    return 0;
}
