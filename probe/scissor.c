/*
 * Where BlackBerry 10's OpenGL ES draws with a scissor box given before the viewport, after another framebuffer was drawn to: a big texture (256x256) is
 * drawn all over, with the box 200x180, after a small one (64x64), in several orders of the calls; how much of it was drawn is read back. No window.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>

static GLuint tex[2], fb[2], prog;
static const int size[2] = { 64, 256 };
static unsigned char px[256 * 256 * 4];

static void quad(float r) { static const float v[] = { -1, -1, 1, -1, -1, 1, 1, 1 }; glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, v); glUniform1f(0, r); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }
static GLuint shader(GLenum t, const char *s) { GLuint n = glCreateShader(t); glShaderSource(n, 1, &s, NULL); glCompileShader(n); return n; }

static void said(const char *what)
{
    int x, y, w = 0, h = 0;
    GLint box[4];
    glGetIntegerv(GL_SCISSOR_BOX, box);
    memset(px, 0, sizeof(px));
    glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (y = 0; y < 256; y++)
        for (x = 0; x < 256; x++)
            if (px[(y * 256 + x) * 4] > 128) { if (x >= w) w = x + 1; if (y >= h) h = y + 1; }
    printf("%s %3dx%-3d  %s (the box is said to be %dx%d; error %x)\n", w == 200 && h == 180 ? "right" : "WRONG", w, h, what, box[2], box[3], glGetError());
}

/* The big one black, then the small one drawn, its viewport vw wide. */
static void before(int vw)
{
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, fb[1]); glViewport(0, 0, 256, 256); glClear(GL_COLOR_BUFFER_BIT); quad(0);
    glBindFramebuffer(GL_FRAMEBUFFER, fb[0]); glViewport(0, 0, vw, vw); quad(1);
}
static void box(void) { glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 200, 180); }

int main(void)
{
    static const EGLint want[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_NONE }, two[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE }, small[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig c; EGLint n = 0; EGLContext x; EGLSurface s; int i;
    if (!eglInitialize(d, NULL, NULL) || !eglChooseConfig(d, want, &c, 1, &n) || !n) { printf("no EGL\n"); return 1; }
    x = eglCreateContext(d, c, EGL_NO_CONTEXT, two); s = eglCreatePbufferSurface(d, c, small);
    if (!eglMakeCurrent(d, s, s, x)) { printf("not current: %x\n", eglGetError()); return 1; }
    printf("%s, %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    prog = glCreateProgram();
    glAttachShader(prog, shader(GL_VERTEX_SHADER, "attribute vec2 p; void main() { gl_Position = vec4(p, 0.0, 1.0); }"));
    glAttachShader(prog, shader(GL_FRAGMENT_SHADER, "precision mediump float; uniform float r; void main() { gl_FragColor = vec4(r, 0.0, 0.0, 1.0); }"));
    glBindAttribLocation(prog, 0, "p"); glLinkProgram(prog); glUseProgram(prog); glEnableVertexAttribArray(0);
    glGenTextures(2, tex); glGenFramebuffers(2, fb);
    for (i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, tex[i]); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size[i], size[i], 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, fb[i]); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[i], 0);
    }
    glBindTexture(GL_TEXTURE_2D, 0); glClearColor(0, 0, 0, 1);
#define TO_BIG glBindFramebuffer(GL_FRAMEBUFFER, fb[1])
#define VIEW glViewport(0, 0, 256, 256)
    before(64); TO_BIG; VIEW; box(); quad(1); said("bound, viewport, box");
    before(64); TO_BIG; box(); VIEW; quad(1); said("bound, box, viewport (Skia's order)");
    before(64); TO_BIG; box(); VIEW; quad(1); quad(1); said("the same, drawn twice");
    before(64); TO_BIG; box(); VIEW; glScissor(0, 0, 200, 180); quad(1); said("the same, and the box again");
    before(64); TO_BIG; box(); VIEW; glScissor(0, 0, 1, 1); glScissor(0, 0, 200, 180); quad(1); said("the same, and another box and that one again");
    before(64); TO_BIG; box(); VIEW; glDisable(GL_SCISSOR_TEST); glEnable(GL_SCISSOR_TEST); quad(1); said("the same, and the test off and on");
    before(64); TO_BIG; box(); VIEW; VIEW; quad(1); said("the same, and the viewport again");
    before(64); box(); TO_BIG; VIEW; quad(1); said("box, bound, viewport");
    before(64); glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 200, 180); quad(1); TO_BIG; VIEW; quad(1); said("box, the small one drawn, bound, viewport");
    before(256); TO_BIG; box(); quad(1); said("the small one's viewport was the big one's: bound, box");
    before(256); TO_BIG; box(); VIEW; quad(1); said("the small one's viewport was the big one's: bound, box, viewport");
    before(64); TO_BIG; VIEW; quad(0); box(); quad(1); said("bound, viewport, drawn, box");
    before(64); TO_BIG; box(); VIEW; glClearColor(1, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); glClearColor(0, 0, 0, 1); said("Skia's order, cleared and not drawn");
    /* What has the driver know the new framebuffer, drawing nothing. */
#define AGAIN glScissor(0, 0, 1, 1); glScissor(0, 0, 200, 180)
    before(64); TO_BIG; VIEW; glClear(0); box(); quad(1); said("a clear of nothing, box");
    before(64); TO_BIG; VIEW; glCheckFramebufferStatus(GL_FRAMEBUFFER); box(); quad(1); said("its status asked, box");
    before(64); TO_BIG; VIEW; glFlush(); box(); quad(1); said("a flush, box");
    before(64); TO_BIG; VIEW; glDrawArrays(GL_TRIANGLES, 0, 0); box(); quad(1); said("a draw of no vertices, box");
    before(64); TO_BIG; VIEW; glColorMask(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); glColorMask(1, 1, 1, 1); box(); quad(1); said("a clear with every colour masked, box");
    before(64); TO_BIG; box(); VIEW; glColorMask(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); glColorMask(1, 1, 1, 1); quad(1); said("box, a masked clear");
    before(64); TO_BIG; box(); VIEW; glColorMask(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); glColorMask(1, 1, 1, 1); glScissor(0, 0, 200, 180); quad(1); said("box, a masked clear, the same box");
    before(64); TO_BIG; box(); VIEW; glColorMask(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); glColorMask(1, 1, 1, 1); AGAIN; quad(1); said("box, a masked clear, another box and that one");
    before(64); TO_BIG; box(); VIEW; glClear(GL_STENCIL_BUFFER_BIT); AGAIN; quad(1); said("box, a clear of the stencil it has not, another box and that one");
    before(64); TO_BIG; box(); VIEW; glClear(0); AGAIN; quad(1); said("box, a clear of nothing, another box and that one");
    before(64); TO_BIG; box(); VIEW; glScissor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); glScissor(0, 0, 200, 180); quad(1); said("box, a clear in a box of nothing, box");
    before(64); TO_BIG; box(); VIEW; glScissor(0, 0, 0, 0); quad(0); glScissor(0, 0, 200, 180); quad(1); said("box, a draw in a box of nothing, box");
    before(64); glScissor(0, 0, 200, 180); TO_BIG; VIEW; quad(0); glEnable(GL_SCISSOR_TEST); quad(1); said("box while the small one, the big one drawn without, the test on");
    before(64); TO_BIG; VIEW; glScissor(0, 0, 200, 180); quad(0); glEnable(GL_SCISSOR_TEST); quad(1); said("bound, box, drawn without the test, the test on");
    before(64); box(); TO_BIG; VIEW; glDisable(GL_SCISSOR_TEST); quad(1); glEnable(GL_SCISSOR_TEST); { memset(px, 0, 4); glReadPixels(255, 255, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); printf("without the test the far corner is %s\n", px[0] > 128 ? "drawn: right" : "not drawn: WRONG"); }
    before(64); TO_BIG; box(); VIEW; glCheckFramebufferStatus(GL_FRAMEBUFFER); quad(1); said("box, its status asked");
    before(64); TO_BIG; box(); VIEW; glCheckFramebufferStatus(GL_FRAMEBUFFER); glScissor(0, 0, 200, 180); quad(1); said("box, its status asked, the same box");
    before(64); box(); TO_BIG; glCheckFramebufferStatus(GL_FRAMEBUFFER); glScissor(0, 0, 200, 180); VIEW; quad(1); said("box, bound, its status asked, the same box, viewport");
    /* What the way round costs. */
    {
        struct timespec a, b; int k, way; GLint sc[4];
        for (way = 0; way < 3; way++) {
            clock_gettime(CLOCK_MONOTONIC, &a);
            for (k = 0; k < 600; k++) {
                glBindFramebuffer(GL_FRAMEBUFFER, fb[k & 1]);
                if (way == 1) glCheckFramebufferStatus(GL_FRAMEBUFFER);
                if (way == 2) glClear(0);
                if (way) { glGetIntegerv(GL_SCISSOR_BOX, sc); glScissor(sc[0], sc[1], sc[2], sc[3]); }
                quad(1);
            }
            glFinish();
            clock_gettime(CLOCK_MONOTONIC, &b); printf("a target bound and drawn to, %s: %.1f us, the chip's time in it\n", way == 0 ? "as it is" : way == 1 ? "its status asked and the box again" : "a clear of nothing and the box again", ((b.tv_sec - a.tv_sec) * 1e6 + (b.tv_nsec - a.tv_nsec) / 1e3) / 600);
        }
    }
    {
        struct timespec a, b; int k;
        clock_gettime(CLOCK_MONOTONIC, &a);
        for (k = 0; k < 1000; k++) { glColorMask(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); glColorMask(1, 1, 1, 1); AGAIN; }
        clock_gettime(CLOCK_MONOTONIC, &b); printf("a masked clear and the box again: %.1f us of the caller's\n", ((b.tv_sec - a.tv_sec) * 1e6 + (b.tv_nsec - a.tv_nsec) / 1e3) / 1000);
        glFinish();
    }
    return 0;
}
