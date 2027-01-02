/*
 * The window of a Java app drawn on the graphics processor (megler_gfx_host over OpenGL ES 2.0), unless the flag gfx-soft
 * says otherwise: in Megler's shared folder (flags/) for every app, in an app's data folder (flags/) for that one. TikTok
 * Lite's feed on the Leap: a frame's lists 7 to 17 ms and its showing 2 to 4 ms, where the software's took 21 to 25 ms.
 * What draws every canvas otherwise is gfx.c's host over the core's software
 * stand-in (`base` here), and so does every canvas still: a bitmap's canvas, and the window's until its first present.
 *
 * The window's canvas, at its first present, moves to the graphics processor:
 *   - Its picture is a texture of the canvas's size behind a framebuffer, in the core's memory's order -- B, G, R, A
 *     premultiplied, row 0 the top, kept so by drawing row 0 at OpenGL's y 0 -- so that its pixels go to the memory
 *     (flush: glReadPixels) and come from it (touched: glTexSubImage2D) as they are.
 *   - It is shown (present) in a child window of the app's Screen window, over it, with an EGL window surface of its own:
 *     the texture drawn the right way up and in R, G, B, A, then swapped. The app's window under it keeps what it had (the
 *     starting picture), and the child is hidden if the GPU's drawing is given up.
 *   - Drawn on the processor: draw_color, filled rectangles, round rectangles and ovals with no shader (the round ones
 *     smoothed at their edges), the outlines of round ones (a ring: ring_native), paths filled or stroked with a colour (a mask
 *     of how much of each pixel they cover, made once by raster.c and kept in the glyphs' atlas: path_mask; one too large for
 *     that by the stencil, then a cover: either fill rule, its edges in steps), bitmaps (a texture kept for each id
 *     and version; the paint's alpha, filtering, and a colour filter of SRC_IN, Android's tint), text that is upright and
 *     filled with a colour (the masks gfx.c's FreeType makes, kept in an atlas), and layers (a texture each, put on at the
 *     restore by their alpha and blend mode: OpenGL's blending for Porter-Duff's, the others as SRC_OVER). A clip that is
 *     more than a rectangle of pixels (a path, a turned or cut-out rectangle) is the stencil's; the rectangle, the scissor's;
 *     and an upright one with round corners -- a card's, a button's, a round picture's: most of them -- every program's own
 *     (program, st_round): its edge smooth, no pass of the stencil, and the batch goes on where the clip is the same.
 *   - Drawings of a kind in a row are one draw (a batch): each vertex carries its colour and its shape; the glyphs' atlas
 *     on a texture unit of its own; an unturned drawing cut to the clip's rectangle here, so that the scissor stays the
 *     whole canvas. A batch ends at another kind, another bitmap, a clip more than a rectangle, a turned drawing, a layer.
 *     OpenGL's state is set only where it changes. On the Leap's Krait every call into the driver costs microseconds: a
 *     hundred drawings a frame, a dozen calls each, were 20 ms. A program each kind, plain (mediump, no branches) but the
 *     round shapes': one for every kind, in highp with a branch each, filled the screen in 54 ms where a plain one took 10
 *     (probe/gpubench.c). And the Adreno 225 is a tiler: each pass over a picture that is kept loads and stores all of it,
 *     9 to 12 ms at 720x1280, so what ends a pass in the middle of a frame (another target, a texture written that the
 *     frame read) is kept to the least, and a frame's pass over the picture is only the part the frame changes:
 *     QCOM_tiled_rendering's, its region the clip the core draws the frame within (a part of the window that changed),
 *     loaded and stored there alone.
 *   - Anything else is drawn by `base` into the canvas's memory, in the box it can touch, and that part put on the
 *     picture: drawn onto transparent pixels and laid over by SRC_OVER, or, for a blend that reads what is under it, onto
 *     the picture's own pixels read back, and put in their place. `base`'s canvas over the same memory follows the
 *     canvas's saves, matrix and clips (a layer is a save and a clip to its bounds there: the layer itself is a texture),
 *     so that it draws as it would have.
 *   - A blurred layer (save_layer_blur) is made small, blurred across and down, and put on large again (layer_blurred).
 *
 * One EGL context, current on the thread that draws the window (the render thread), and kept so: letting it go at every
 * present made the driver finish the frame's work there (20 to 50 ms a frame on the Leap). It is made, with the child window and the
 * programs, by a thread at the app's start (player_gpu_ahead), and taken up at the first present.
 */
#include "player.h"
#include "raster.h"
#include "smooth.h"
#include "video.h"
#include "../../core/tests/mg_gfx_standin.h"
bool mg_flag_state(const char *name);
void mg_app_flags_refresh(void);
bool mg_mcodec_render(const megler_codec_picture *p, void *bgra, int32_t width, int32_t height, int32_t stride);   /* core/src/drivers/mg_java_media.c */

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------------------------------------ OpenGL ES's calls */

/* Through the libraries egl.c opens (libEGL once GRAPHICS_ROOT is set): every call this file makes. */
#define GL_CALLS(X)                                                                                                    \
    X(EGLDisplay, eglGetDisplay, (EGLNativeDisplayType))                                                               \
    X(EGLBoolean, eglInitialize, (EGLDisplay, EGLint *, EGLint *))                                                     \
    X(EGLBoolean, eglChooseConfig, (EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *))                       \
    X(EGLContext, eglCreateContext, (EGLDisplay, EGLConfig, EGLContext, const EGLint *))                              \
    X(EGLSurface, eglCreateWindowSurface, (EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *))               \
    X(EGLBoolean, eglDestroySurface, (EGLDisplay, EGLSurface))                                                         \
    X(EGLBoolean, eglMakeCurrent, (EGLDisplay, EGLSurface, EGLSurface, EGLContext))                                    \
    X(EGLBoolean, eglSwapBuffers, (EGLDisplay, EGLSurface))                                                            \
    X(EGLBoolean, eglSwapInterval, (EGLDisplay, EGLint))                                                               \
    X(EGLContext, eglGetCurrentContext, (void))                                                                        \
    X(EGLint, eglGetError, (void))                                                                                     \
    X(void, glActiveTexture, (GLenum))                                                                                 \
    X(void, glAttachShader, (GLuint, GLuint))                                                                          \
    X(void, glBindAttribLocation, (GLuint, GLuint, const GLchar *))                                                    \
    X(void, glBindFramebuffer, (GLenum, GLuint))                                                                       \
    X(void, glBindTexture, (GLenum, GLuint))                                                                           \
    X(void, glBlendFunc, (GLenum, GLenum))                                                                             \
    X(GLenum, glCheckFramebufferStatus, (GLenum))                                                                      \
    X(void, glClear, (GLbitfield))                                                                                     \
    X(void, glClearColor, (GLclampf, GLclampf, GLclampf, GLclampf))                                                    \
    X(void, glCompileShader, (GLuint))                                                                                 \
    X(GLuint, glCreateProgram, (void))                                                                                 \
    X(GLuint, glCreateShader, (GLenum))                                                                                \
    X(void, glDeleteFramebuffers, (GLsizei, const GLuint *))                                                           \
    X(void, glDeleteRenderbuffers, (GLsizei, const GLuint *))                                                          \
    X(void, glDeleteTextures, (GLsizei, const GLuint *))                                                               \
    X(void, glDisable, (GLenum))                                                                                       \
    X(void, glDisableVertexAttribArray, (GLuint))                                                                      \
    X(void, glDrawArrays, (GLenum, GLint, GLsizei))                                                                    \
    X(void, glEnable, (GLenum))                                                                                        \
    X(void, glEnableVertexAttribArray, (GLuint))                                                                       \
    X(void, glFinish, (void))                                                                                          \
    X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))                                           \
    X(void, glGenFramebuffers, (GLsizei, GLuint *))                                                                    \
    X(void, glGenTextures, (GLsizei, GLuint *))                                                                        \
    X(GLenum, glGetError, (void))                                                                                      \
    X(void, glGetProgramiv, (GLuint, GLenum, GLint *))                                                                 \
    X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *))                                                \
    X(void, glGetShaderiv, (GLuint, GLenum, GLint *))                                                                  \
    X(GLint, glGetUniformLocation, (GLuint, const GLchar *))                                                           \
    X(void, glLinkProgram, (GLuint))                                                                                   \
    X(void, glPixelStorei, (GLenum, GLint))                                                                            \
    X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *))                                    \
    X(void, glScissor, (GLint, GLint, GLsizei, GLsizei))                                                               \
    X(void, glShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *))                                  \
    X(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *))               \
    X(const GLubyte *, glGetString, (GLenum))                                                                          \
    X(void, glTexParameteri, (GLenum, GLenum, GLint))                                                                  \
    X(void, glTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *))            \
    X(void, glUniform1i, (GLint, GLint))                                                                               \
    X(void, glUniform4fv, (GLint, GLsizei, const GLfloat *))                                                           \
    X(void, glUseProgram, (GLuint))                                                                                    \
    X(void, glVertexAttrib1f, (GLuint, GLfloat))                                                                       \
    X(void, glVertexAttrib4f, (GLuint, GLfloat, GLfloat, GLfloat, GLfloat))                                            \
    X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *))                          \
    X(void, glViewport, (GLint, GLint, GLsizei, GLsizei))                                                              \
    X(void, glGenRenderbuffers, (GLsizei, GLuint *))                                                                   \
    X(void, glBindRenderbuffer, (GLenum, GLuint))                                                                      \
    X(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))                                                 \
    X(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint))                                               \
    X(void, glStencilFunc, (GLenum, GLint, GLuint))                                                                    \
    X(void, glStencilOp, (GLenum, GLenum, GLenum))                                                                     \
    X(void, glStencilOpSeparate, (GLenum, GLenum, GLenum, GLenum))                                                     \
    X(void, glStencilMask, (GLuint))                                                                                   \
    X(void, glColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))                                                 \
    X(void, glClearStencil, (GLint))

#define GL_DECLARE(ret, name, args) static ret(*p_##name) args;
GL_CALLS(GL_DECLARE)
#undef GL_DECLARE
/* QCOM_tiled_rendering's, where the driver has it (the Adreno's). */
static void (*p_glStartTilingQCOM)(GLuint, GLuint, GLuint, GLuint, GLbitfield);
static void (*p_glEndTilingQCOM)(GLbitfield);
/* OES_EGL_image_external's: a texture that is an EGLImage (a decoder's picture, video.c). */
static void (*p_glEGLImageTargetTexture2DOES)(GLenum, GLeglImageOES);
/* EGL_KHR_fence_sync's, where the driver has it: the WebView's picture's fence, waited for before the texture is drawn. */
static EGLint (*p_eglClientWaitSyncKHR)(EGLDisplay, void *, EGLint, EGLTimeKHR);
static EGLBoolean (*p_eglDestroySyncKHR)(EGLDisplay, void *);
#define TILE_COLOR 0x00000001                 /* GL_COLOR_BUFFER_BIT0_QCOM */

/* ---------------------------------------------------------------------------------- a frame's drawing, put in order */

/*
 * A layer (save_layer) in the middle of the window's picture ends the graphics processor's pass over that picture: a tiled one (the Adreno 225) puts all of the picture in memory, draws the
 * layer, and takes the picture up again -- 13 to 15 ms for each layer on the Leap, 0.6 to 4 where the layers are made before the picture (probe/layercost.c), and Telegram's chats have eight
 * in a frame. So what is drawn into the picture, and into each layer, is written down as it comes, in a list for each; a layer's is done as the layer ends, into a texture of its own size, and
 * the picture's in one pass as it is shown. The calls of OpenGL that draw or set what a drawing goes by are written down where a framebuffer with a list is bound, and done at once where another
 * is; those that make, fill or read a texture are done at once -- after all the lists, where one of them still draws from that texture (rec_run_all). A list can be done at any time: what comes
 * after goes on from there. The flag gfx-gpu-inline: none of this, each call done as it comes.
 */
#define REC_CALLS(X)                                                                                                                                                                    \
    X(glActiveTexture) X(glBindFramebuffer) X(glBindTexture) X(glBlendFunc) X(glClear) X(glClearColor) X(glDeleteTextures) X(glDisable) X(glDisableVertexAttribArray) X(glDrawArrays)     \
    X(glEnable) X(glEnableVertexAttribArray) X(glFinish) X(glReadPixels) X(glScissor) X(glTexImage2D) X(glTexParameteri) X(glTexSubImage2D) X(glUniform1i) X(glUniform4fv)               \
    X(glUseProgram) X(glVertexAttrib1f) X(glVertexAttrib4f) X(glVertexAttribPointer) X(glViewport) X(glStencilFunc) X(glStencilOp) X(glStencilOpSeparate) X(glStencilMask) X(glColorMask) \
    X(glClearStencil) X(eglSwapBuffers)
#define REC_DECLARE(name) static __typeof__(p_##name) r_##name;
REC_CALLS(REC_DECLARE)
#undef REC_DECLARE

#define MAX_LAYERS 12
#define REC_LISTS (1 + MAX_LAYERS)            /* the picture's, and that of each layer open within another */
#define REC_USED 96
#define REC_MOST (512u * 1024u)               /* a list of so many words is done before it grows on */
enum { OP_ACTIVE = 1, OP_BIND, OP_BLEND, OP_CLEAR, OP_CLEAR_COLOR, OP_DISABLE, OP_ENABLE, OP_SCISSOR, OP_UNIFORM1I, OP_UNIFORM4FV, OP_PROGRAM, OP_ATTRIB1F, OP_ATTRIB4F, OP_VIEWPORT,
       OP_UNIFORM, OP_STENCIL_FUNC, OP_STENCIL_OP, OP_STENCIL_SIDE, OP_STENCIL_MASK, OP_COLOR_MASK, OP_CLEAR_STENCIL, OP_DRAW };

typedef struct reclist {
    uint32_t *w;                             /* each: OP_*, how many words follow, and they */
    size_t n, cap;
    GLuint fbo;                              /* 0: none */
    GLuint start;                            /* the texture unit 0 has as the list begins */
    bool fresh;                              /* a new layer's: its texture is cleared first */
    bool work;                               /* it draws or clears something: more than the state it begins with */
    GLuint used[REC_USED];                   /* the textures it draws from */
    int nused;
} reclist;
static reclist g_rec[REC_LISTS];
static bool g_rec_on;
static int g_rec_at = -1;                    /* the list what is drawn goes into; -1: done at once */
static GLuint g_rec_fbo;                     /* the framebuffer bound where it is done at once */
static GLuint g_rec_bound[3];                /* the texture each unit has, by the calls made */
static int g_rec_unit;
static unsigned g_rec_passes;
static struct { const uint8_t *p; int size, stride; } g_rec_ptr[8];
static unsigned g_rec_arrays, g_rec_real;    /* the vertices' arrays that are on: by the calls made; in OpenGL */
static void st_forget(void);
static void st_again(void);
static void pool_done(int list);             /* what the list drew from may be drawn into again */

/*
 * A uniform of any kind (an app's own program's, agsl_draw), its numbers floats or, a whole number's, int32_t: a vector of `rows`, or a square matrix (`columns` as many), `n` of them. These calls are
 * had by themselves: only such a program needs them, and there is none where one of them is missing.
 */
static void (*u_fv[5])(GLint, GLsizei, const GLfloat *), (*u_iv[5])(GLint, GLsizei, const GLint *), (*u_mat[5])(GLint, GLsizei, GLboolean, const GLfloat *);
static bool uniform_calls(void)
{
    static const char *const names[] = { "glUniform1fv", "glUniform2fv", "glUniform3fv", "glUniform4fv", "glUniform1iv", "glUniform2iv", "glUniform3iv", "glUniform4iv", "glUniformMatrix2fv",
                                         "glUniformMatrix3fv", "glUniformMatrix4fv" };
    void *f[11];
    int i;
    for (i = 0; i < 11; i++) if (!(f[i] = (void *)player_egl_resolve(names[i]))) return false;
    for (i = 0; i < 4; i++) {
        u_fv[1 + i] = (void (*)(GLint, GLsizei, const GLfloat *))f[i];
        u_iv[1 + i] = (void (*)(GLint, GLsizei, const GLint *))f[4 + i];
        if (i < 3) u_mat[2 + i] = (void (*)(GLint, GLsizei, GLboolean, const GLfloat *))f[8 + i];
    }
    return true;
}

static void uniform_now(GLint at, int rows, int columns, bool whole, int n, const void *v)
{
    if (columns > 1) u_mat[rows](at, n, GL_FALSE, (const GLfloat *)v);
    else if (whole) u_iv[rows](at, n, (const GLint *)v);
    else u_fv[rows](at, n, (const GLfloat *)v);
}

static void rec_arrays(unsigned want)
{
    unsigned i;
    for (i = 0; i < 8; i++) {
        if (!((want ^ g_rec_real) >> i & 1)) continue;
        if (want >> i & 1) r_glEnableVertexAttribArray(i);
        else r_glDisableVertexAttribArray(i);
    }
    g_rec_real = want;
}

static void rec_draw(const uint32_t *a)
{
    unsigned want = 0, i;
    const uint32_t *const data = a + 3 + 4 * a[2];
    for (i = 0; i < a[2]; i++) {
        const uint32_t *at = a + 3 + 4 * i;
        want |= 1u << at[0];
        r_glVertexAttribPointer(at[0], (GLint)at[1], GL_FLOAT, GL_FALSE, (GLsizei)at[2], (const uint8_t *)data + at[3]);
    }
    rec_arrays(want);
    r_glDrawArrays(a[0], 0, (GLsizei)a[1]);
}

/*
 * A framebuffer bound, and asked about: the driver cuts a scissor box to the size of the one drawn to before until it knows the
 * new one's (probe/scissor.c; core/src/ndk/mg_egl.c does it for the apps' own OpenGL ES).
 */
static void fb_bind(GLenum target, GLuint fbo)
{
    r_glBindFramebuffer(target, fbo);
    p_glCheckFramebufferStatus(target);
}

/* The list done: into its framebuffer, which stays bound. */
static void rec_run(int k)
{
    reclist *b = &g_rec[k];
    size_t i;
    if (!b->fbo || (!b->work && !b->fresh)) return;
    fb_bind(GL_FRAMEBUFFER, b->fbo);
    if (b->fresh) {
        r_glDisable(GL_SCISSOR_TEST);
        r_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        r_glClearColor(0, 0, 0, 0);
        r_glClear(GL_COLOR_BUFFER_BIT);
        b->fresh = false;
    }
    r_glActiveTexture(GL_TEXTURE0);
    r_glBindTexture(GL_TEXTURE_2D, b->start);
    for (i = 0; i < b->n; i += 1 + (b->w[i] >> 8)) {
        const uint32_t *a = b->w + i + 1;
        const float *f = (const float *)(const void *)a;
        switch (b->w[i] & 255) {
        case OP_ACTIVE: r_glActiveTexture(a[0]); break;
        case OP_BIND: r_glBindTexture(a[0], a[1]); break;
        case OP_BLEND: r_glBlendFunc(a[0], a[1]); break;
        case OP_CLEAR: r_glClear(a[0]); break;
        case OP_CLEAR_COLOR: r_glClearColor(f[0], f[1], f[2], f[3]); break;
        case OP_DISABLE: r_glDisable(a[0]); break;
        case OP_ENABLE: r_glEnable(a[0]); break;
        case OP_SCISSOR: r_glScissor((GLint)a[0], (GLint)a[1], (GLsizei)a[2], (GLsizei)a[3]); break;
        case OP_UNIFORM1I: r_glUniform1i((GLint)a[0], (GLint)a[1]); break;
        case OP_UNIFORM4FV: r_glUniform4fv((GLint)a[0], (GLsizei)a[1], f + 2); break;
        case OP_PROGRAM: r_glUseProgram(a[0]); break;
        case OP_UNIFORM: uniform_now((GLint)a[0], (int)(a[1] & 255), (int)(a[1] >> 8 & 255), a[1] >> 16 != 0, (int)a[2], a + 3); break;
        case OP_ATTRIB1F: r_glVertexAttrib1f(a[0], f[1]); break;
        case OP_ATTRIB4F: r_glVertexAttrib4f(a[0], f[1], f[2], f[3], f[4]); break;
        case OP_VIEWPORT: r_glViewport((GLint)a[0], (GLint)a[1], (GLsizei)a[2], (GLsizei)a[3]); break;
        case OP_STENCIL_FUNC: r_glStencilFunc(a[0], (GLint)a[1], a[2]); break;
        case OP_STENCIL_OP: r_glStencilOp(a[0], a[1], a[2]); break;
        case OP_STENCIL_SIDE: r_glStencilOpSeparate(a[0], a[1], a[2], a[3]); break;
        case OP_STENCIL_MASK: r_glStencilMask(a[0]); break;
        case OP_COLOR_MASK: r_glColorMask((GLboolean)a[0], (GLboolean)a[1], (GLboolean)a[2], (GLboolean)a[3]); break;
        case OP_CLEAR_STENCIL: r_glClearStencil((GLint)a[0]); break;
        case OP_DRAW: rec_draw(a); break;
        default: break;
        }
    }
    b->n = 0;
    b->nused = 0;
    b->work = false;
    b->start = g_rec_bound[0];
    r_glActiveTexture(GL_TEXTURE0);
    r_glBindTexture(GL_TEXTURE_2D, g_rec_bound[0]);
    if (g_rec_unit) r_glActiveTexture(GL_TEXTURE0 + (GLenum)g_rec_unit);
    pool_done(k);
    g_rec_passes++;
}

/*
 * All the lists done, the one that is being written last: what OpenGL's state is then is what that list left it at, as whoever writes it goes by (S). That is written down as its new beginning
 * (st_again), for a layer's list may be done before the rest of it is, and leaves another. (The others have nothing written after their being done until their framebuffer is bound again, and
 * that forgets the state: st_fbo.)
 */
static void rec_run_all(void)
{
    const unsigned before = g_rec_passes;
    int k;
    if (!g_rec_on) return;
    for (k = 0; k < REC_LISTS; k++) if (k != g_rec_at) rec_run(k);
    if (g_rec_at >= 0) {
        const unsigned own = g_rec_passes;
        rec_run(g_rec_at);
        fb_bind(GL_FRAMEBUFFER, g_rec[g_rec_at].fbo);
        if (g_rec_passes != own) st_again();
    } else if (g_rec_passes != before) {
        fb_bind(GL_FRAMEBUFFER, g_rec_fbo);
        st_forget();
    }
}

/* What is written down let go of, undone: its framebuffers are gone. */
static void rec_drop(void)
{
    int k;
    for (k = 0; k < REC_LISTS; k++) {
        g_rec[k].n = 0;
        g_rec[k].nused = 0;
        g_rec[k].work = false;
        g_rec[k].fbo = 0;
        g_rec[k].fresh = false;
        pool_done(k);
    }
    g_rec_at = -1;
}

/* Whether a list still draws from the texture. */
static bool rec_uses(GLuint tex)
{
    int k, i;
    if (!g_rec_on || !tex) return false;
    for (k = 0; k < REC_LISTS; k++)
        for (i = 0; i < g_rec[k].nused; i++) if (g_rec[k].used[i] == tex) return true;
    return false;
}

static uint32_t *rec_put(int op, size_t words)
{
    static uint32_t nowhere[256];
    reclist *b = &g_rec[g_rec_at];
    if (b->n + words + 1 > b->cap) {
        const size_t cap = (b->n + words + 1) * 2 + 4096;
        uint32_t *w = (uint32_t *)realloc(b->w, cap * 4);
        if (!w) {
            /* (No memory for more: what is written is done, and there is room.) */
            rec_run_all();
            if (words + 1 > b->cap) return words <= 256 ? nowhere : NULL;
        } else {
            b->w = w;
            b->cap = cap;
        }
    }
    if (op == OP_DRAW || op == OP_CLEAR) b->work = true;
    b->w[b->n] = (uint32_t)op | (uint32_t)words << 8;
    b->n += words + 1;
    return b->w + b->n - words;
}

static void rec_words(int op, uint32_t a, uint32_t b, uint32_t c, uint32_t d, size_t n)
{
    const uint32_t v[4] = { a, b, c, d };
    memcpy(rec_put(op, n), v, n * 4);
}

static void rec_floats(int op, size_t lead, uint32_t a, const float *f, size_t n)
{
    uint32_t *w = rec_put(op, lead + n);
    if (lead) w[0] = a;
    memcpy(w + lead, f, n * 4);
}

static void rec_glActiveTexture(GLenum t)
{
    g_rec_unit = (int)(t - GL_TEXTURE0);
    r_glActiveTexture(t);
    if (g_rec_at >= 0) rec_words(OP_ACTIVE, t, 0, 0, 0, 1);
}

static void rec_glBindTexture(GLenum target, GLuint tex)
{
    if (g_rec_unit < 3) g_rec_bound[g_rec_unit] = tex;
    r_glBindTexture(target, tex);
    if (g_rec_at >= 0) rec_words(OP_BIND, target, tex, 0, 0, 2);
}

static void rec_glBindFramebuffer(GLenum target, GLuint fbo)
{
    int k;
    for (k = 0; g_rec_on && fbo && k < REC_LISTS; k++) {
        if (g_rec[k].fbo != fbo) continue;
        if (g_rec_at != k && !g_rec[k].work) g_rec[k].n = 0, g_rec[k].start = g_rec_bound[0];
        g_rec_at = k;
        return;
    }
    g_rec_at = -1;
    g_rec_fbo = fbo;
    fb_bind(target, fbo);
}

#define REC_SAME(name, op, params, args, a, b, c, d, n)                                                                                                                                 \
    static void rec_##name params                                                                                                                                                      \
    {                                                                                                                                                                                  \
        if (g_rec_at < 0) r_##name args;                                                                                                                                               \
        else rec_words(op, (uint32_t)(a), (uint32_t)(b), (uint32_t)(c), (uint32_t)(d), n);                                                                                             \
    }
REC_SAME(glBlendFunc, OP_BLEND, (GLenum s, GLenum d), (s, d), s, d, 0, 0, 2)
REC_SAME(glClear, OP_CLEAR, (GLbitfield m), (m), m, 0, 0, 0, 1)
REC_SAME(glDisable, OP_DISABLE, (GLenum c), (c), c, 0, 0, 0, 1)
REC_SAME(glEnable, OP_ENABLE, (GLenum c), (c), c, 0, 0, 0, 1)
REC_SAME(glScissor, OP_SCISSOR, (GLint x, GLint y, GLsizei w, GLsizei h), (x, y, w, h), x, y, w, h, 4)
REC_SAME(glUniform1i, OP_UNIFORM1I, (GLint at, GLint v), (at, v), at, v, 0, 0, 2)
REC_SAME(glUseProgram, OP_PROGRAM, (GLuint p), (p), p, 0, 0, 0, 1)
REC_SAME(glViewport, OP_VIEWPORT, (GLint x, GLint y, GLsizei w, GLsizei h), (x, y, w, h), x, y, w, h, 4)
REC_SAME(glStencilFunc, OP_STENCIL_FUNC, (GLenum f, GLint r, GLuint m), (f, r, m), f, r, m, 0, 3)
REC_SAME(glStencilOp, OP_STENCIL_OP, (GLenum a, GLenum b, GLenum c), (a, b, c), a, b, c, 0, 3)
REC_SAME(glStencilOpSeparate, OP_STENCIL_SIDE, (GLenum s, GLenum a, GLenum b, GLenum c), (s, a, b, c), s, a, b, c, 4)
REC_SAME(glStencilMask, OP_STENCIL_MASK, (GLuint m), (m), m, 0, 0, 0, 1)
REC_SAME(glColorMask, OP_COLOR_MASK, (GLboolean r, GLboolean g, GLboolean b, GLboolean a), (r, g, b, a), r, g, b, a, 4)
REC_SAME(glClearStencil, OP_CLEAR_STENCIL, (GLint s), (s), s, 0, 0, 0, 1)
#undef REC_SAME

static void rec_glClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a)
{
    const float f[4] = { r, g, b, a };
    if (g_rec_at < 0) r_glClearColor(r, g, b, a);
    else rec_floats(OP_CLEAR_COLOR, 0, 0, f, 4);
}

static void rec_glUniform4fv(GLint at, GLsizei n, const GLfloat *f)
{
    uint32_t *w;
    if (g_rec_at < 0) {
        r_glUniform4fv(at, n, f);
        return;
    }
    w = rec_put(OP_UNIFORM4FV, 2 + 4 * (size_t)n);
    w[0] = (uint32_t)at;
    w[1] = (uint32_t)n;
    memcpy(w + 2, f, 16 * (size_t)n);
}

static void say_uniform(GLint at, int rows, int columns, bool whole, int n, const void *v)
{
    const size_t words = (size_t)rows * (size_t)columns * (size_t)n;
    uint32_t *w;
    if (at < 0) return;
    if (g_rec_at < 0) {
        uniform_now(at, rows, columns, whole, n, v);
        return;
    }
    if (!(w = rec_put(OP_UNIFORM, 3 + words))) return;
    w[0] = (uint32_t)at;
    w[1] = (uint32_t)rows | (uint32_t)columns << 8 | (whole ? 1u << 16 : 0);
    w[2] = (uint32_t)n;
    memcpy(w + 3, v, words * 4);
}

static void rec_glVertexAttrib1f(GLuint i, GLfloat x)
{
    if (g_rec_at < 0) r_glVertexAttrib1f(i, x);
    else rec_floats(OP_ATTRIB1F, 1, i, &x, 1);
}

static void rec_glVertexAttrib4f(GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    const float f[4] = { x, y, z, w };
    if (g_rec_at < 0) r_glVertexAttrib4f(i, x, y, z, w);
    else rec_floats(OP_ATTRIB4F, 1, i, f, 4);
}

static void rec_glEnableVertexAttribArray(GLuint i) { g_rec_arrays |= 1u << i; }
static void rec_glDisableVertexAttribArray(GLuint i) { g_rec_arrays &= ~(1u << i); }

/* (Of floats all: the arrays are the caller's until the drawing, which takes them along.) */
static void rec_glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *p)
{
    if (i < 8) g_rec_ptr[i].p = (const uint8_t *)p, g_rec_ptr[i].size = size, g_rec_ptr[i].stride = stride ? stride : size * 4;
    if (g_rec_at < 0) r_glVertexAttribPointer(i, size, type, norm, stride, p);
}

static void rec_use(GLuint tex)
{
    reclist *b = &g_rec[g_rec_at];
    int i;
    for (i = b->nused - 1; tex && i >= 0; i--) if (b->used[i] == tex) return;
    if (tex && b->nused < REC_USED) b->used[b->nused++] = tex;
}

static void rec_glDrawArrays(GLenum mode, GLint first, GLsizei n)
{
    const uint8_t *low = NULL;
    size_t bytes = 0, at = 0;
    uint32_t *w;
    int i, k = 0;
    bool one = true;
    if (g_rec_at < 0) {
        rec_arrays(g_rec_arrays);
        r_glDrawArrays(mode, first, n);
        return;
    }
    if (n <= 0) return;
    for (i = 0; i < 8; i++) {
        if (!(g_rec_arrays >> i & 1)) continue;
        if (!low || g_rec_ptr[i].p < low) low = g_rec_ptr[i].p;
        k++;
    }
    for (i = 0; i < 8; i++) {
        /* One block of whole vertices, as the batches': or each array by itself. */
        if (!(g_rec_arrays >> i & 1)) continue;
        if (g_rec_ptr[i].p + g_rec_ptr[i].size * 4 > low + g_rec_ptr[i].stride) one = false;
        if (at && at != (size_t)g_rec_ptr[i].stride) one = false;
        at = (size_t)g_rec_ptr[i].stride;
        bytes += (size_t)g_rec_ptr[i].size * 4 * (size_t)n;
    }
    if (one) bytes = at * (size_t)n;
    if (!(w = rec_put(OP_DRAW, 3 + 4 * (size_t)k + bytes / 4))) return;
    w[0] = mode;
    w[1] = (uint32_t)n;
    w[2] = (uint32_t)k;
    if (one) memcpy(w + 3 + 4 * k, low + (size_t)first * at, bytes);
    for (i = 0, k = 0, at = 0; i < 8; i++) {
        uint32_t *a = w + 3 + 4 * k;
        if (!(g_rec_arrays >> i & 1)) continue;
        a[0] = (uint32_t)i;
        a[1] = (uint32_t)g_rec_ptr[i].size;
        if (one) {
            a[2] = (uint32_t)g_rec_ptr[i].stride;
            a[3] = (uint32_t)(g_rec_ptr[i].p - low);
        } else {
            const size_t each = (size_t)g_rec_ptr[i].size * 4;
            uint8_t *to = (uint8_t *)(w + 3 + 4 * w[2]) + at;
            int v;
            a[2] = (uint32_t)each;
            a[3] = (uint32_t)at;
            for (v = 0; v < n; v++) memcpy(to + (size_t)v * each, g_rec_ptr[i].p + (size_t)(first + v) * (size_t)g_rec_ptr[i].stride, each);
            at += each * (size_t)n;
        }
        k++;
    }
    rec_use(g_rec_bound[0]);
    rec_use(g_rec_bound[2]);
    if (g_rec[g_rec_at].n > REC_MOST || g_rec[g_rec_at].nused >= REC_USED - 2) rec_run_all();
}

/* The unit's texture is to be another than it is: after what is still to be drawn from it. (Unit 1's is the glyphs': added where none in use is, and begun again after rec_run_all.) */
static void rec_changes(void)
{
    if (g_rec_unit != 1 && g_rec_unit < 3 && rec_uses(g_rec_bound[g_rec_unit])) rec_run_all();
}

static void rec_glTexImage2D(GLenum t, GLint level, GLint inside, GLsizei w, GLsizei h, GLint border, GLenum format, GLenum type, const void *p)
{
    rec_changes();
    r_glTexImage2D(t, level, inside, w, h, border, format, type, p);
}

static void rec_glTexSubImage2D(GLenum t, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const void *p)
{
    rec_changes();
    r_glTexSubImage2D(t, level, x, y, w, h, format, type, p);
}

static void rec_glTexParameteri(GLenum t, GLenum what, GLint v)
{
    rec_changes();
    r_glTexParameteri(t, what, v);
}

static void rec_glDeleteTextures(GLsizei n, const GLuint *t)
{
    int i, k;
    for (i = 0; i < n; i++) if (rec_uses(t[i])) rec_run_all();
    r_glDeleteTextures(n, t);
    for (i = 0; i < n; i++) {
        for (k = 0; k < 3; k++) if (g_rec_bound[k] == t[i]) g_rec_bound[k] = 0;
        for (k = 0; k < REC_LISTS; k++) if (g_rec[k].start == t[i]) g_rec[k].start = 0;
    }
}

static void rec_glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void *p)
{
    if (g_rec_at >= 0) rec_run_all();
    r_glReadPixels(x, y, w, h, format, type, p);
}

static void rec_glFinish(void)
{
    rec_run_all();
    r_glFinish();
}

static EGLBoolean rec_eglSwapBuffers(EGLDisplay d, EGLSurface s)
{
    rec_run_all();
    return r_eglSwapBuffers(d, s);
}

/* (Before the first call of any of them: what the arrays are is followed from there.) */
static void rec_load(void)
{
#define REC_TAKE(name) r_##name = p_##name; p_##name = rec_##name;
    REC_CALLS(REC_TAKE)
#undef REC_TAKE
}

static bool gl_load(void)
{
    bool ok = true;
#define GL_LOAD(ret, name, args)                                                                                       \
    p_##name = (ret(*) args)player_egl_resolve(#name);                                                                 \
    if (!p_##name) {                                                                                                   \
        player_log("gpu: %s is not to be had", #name);                                                                 \
        ok = false;                                                                                                    \
    }
    GL_CALLS(GL_LOAD)
#undef GL_LOAD
    if (ok) rec_load();
    p_eglClientWaitSyncKHR = (EGLint(*)(EGLDisplay, void *, EGLint, EGLTimeKHR))player_egl_resolve("eglClientWaitSyncKHR");
    p_eglDestroySyncKHR = (EGLBoolean(*)(EGLDisplay, void *))player_egl_resolve("eglDestroySyncKHR");
    return ok;
}

/* QCOM_tiled_rendering's calls: asked with the context current (the driver hands an extension's out only then). */
static void tiling_load(void)
{
    struct stat st;
    /* (Only with the flag gfx-gpu-tiling: on the Leap a frame's lists took 165 to 727 ms with it, 10 to 40 without.) */
    if (stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-tiling", &st) == 0) {
        p_glStartTilingQCOM = (void (*)(GLuint, GLuint, GLuint, GLuint, GLbitfield))player_egl_resolve("glStartTilingQCOM");
        p_glEndTilingQCOM = (void (*)(GLbitfield))player_egl_resolve("glEndTilingQCOM");
        if (!p_glStartTilingQCOM || !p_glEndTilingQCOM) p_glStartTilingQCOM = NULL, p_glEndTilingQCOM = NULL;
    }
    player_log("gpu: a frame's pass over the picture %s", p_glStartTilingQCOM ? "is the part it changes (QCOM_tiled_rendering)" : "is all of it");
}

/* ---------------------------------------------------------------------------------------------------------- state */

static megler_gfx_host B;                    /* the drawing of every canvas not on the GPU, and of what the GPU does not do */

typedef struct gtarget {
    GLuint tex, fbo;
} gtarget;

typedef struct gstate {
    float m[6];
    int clip[4];                             /* left, top, right, bottom, in pixels within the canvas */
    bool complex;                            /* the clip is more than that rectangle (a path, a cut, a turn): the stencil's */
    int nclips;                              /* the clip operations in force (g_clips[from, nclips)) */
    int from;                                /* ... those before are of what a blurred layer is put on, and cut that */
    bool rounded;                            /* the clip is less than all that by an upright rectangle with round corners too: */
    float rc[8];                             /* ... its centre, half its size, and its corners' radii: bottom right, top right, bottom left, top left */
    int layer;                               /* the layer this save opened, -1 none */
    int target;                              /* what is drawn into: 0 the canvas's picture, n the layer n - 1 */
} gstate;

/*
 * A clip that is more than a rectangle of pixels is kept in the stencil: its top bit set where the clip lets a drawing
 * through (the low seven count a path's windings as it is filled). Each such clip (a path, a turned or cut-out rectangle)
 * is an operation of the canvas's: its triangles (a fan of each figure, in OpenGL's coordinates), its fill rule, and
 * whether it intersects or cuts out, with the box of pixels it was made in. The stencil holds those of them from
 * g_clips_from up to g_clips_made; a restore to fewer has it made again, from nothing, at the next drawing that needs it.
 */
typedef struct clipop {
    float *tri;
    int nverts, fill, op;
    int box[4];
} clipop;
static clipop *g_clips;
static int g_nclips, g_clips_cap, g_clips_made = -1, g_clips_from;

/*
 * A paint's colour filter as the programs k_fs_matrix and k_fs_filter take it (filter_of): a colour matrix (its four rows of
 * four and, in 255ths, the numbers added), or a colour put on by a blend mode (the colour, and what it and the texel
 * under it are multiplied by).
 */
enum { FILTER_NONE = 0, FILTER_MATRIX, FILTER_COLOUR };
typedef struct gfilter {
    int kind;
    float v[20];
} gfilter;

typedef struct glayer {
    gtarget t;
    int pool, ox, oy, tw, th;                /* which of the pool's that is, where in the canvas its first pixel lies, and how large it is */
    int clips_made, clips_from;              /* what the stencil of what it is put on holds (g_clips_made): its own is another */
    int box[4];
    int alpha, blend;
    gfilter filter;                          /* what its pixels go through as it is put on (save_layer_paint) */
    float sx, sy;                            /* its blur (save_layer_blur): the standard deviation in pixels, both ways; 0: none */
    bool clamp;                              /* ... and what lies outside its box is the box's edge, not nothing */
} glayer;

#define MAX_DEPTH 256

typedef struct gpu_canvas {
    gtarget pic;
    gstate st[MAX_DEPTH];
    int depth;
    glayer layers[MAX_LAYERS];
    int nlayers;
    int lost;                                /* saves past what is kept: only base draws until they are restored */
} gpu_canvas;

typedef struct gcan {
    void *soft;                              /* base's canvas over the memory */
    uint8_t *px;
    int w, h, stride;
    gpu_canvas *g;                           /* non-NULL: on the GPU */
    bool tried;                              /* its move to the GPU was tried */
} gcan;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static EGLDisplay g_dpy = EGL_NO_DISPLAY;
static EGLContext g_ctx = EGL_NO_CONTEXT;
static EGLSurface g_surf = EGL_NO_SURFACE;
static EGLConfig g_config;
static screen_window_t g_child;
static int g_cw, g_ch;                       /* the window surface's size */
static bool g_failed;                        /* the GPU's drawing given up for this process */
static gcan *g_window;                       /* the canvas on the GPU */
static bool g_shared;                        /* the window's context shares with the WebView's render thread's (textures by name) */

/* Programs: a colour; a bitmap (the paint's alpha); a tinted bitmap; a glyph; a round shape; the window's present. */
static GLuint g_prog_color, g_prog_tex, g_prog_tex_bgra, g_prog_pattern, g_prog_pattern_tint, g_prog_tint, g_prog_mask, g_prog_round, g_prog_ring, g_prog_present, g_prog_radial, g_prog_matrix, g_prog_filter;
static GLuint g_prog_video, g_prog_present_holes;   /* 0: the driver has no such texture, and videos are bitmaps */
#define PATCHES 16
static GLuint g_patch[PATCHES];              /* what base drew, uploaded: a ring, each upload a new texture of its size */
static int g_patch_at;
static GLuint g_stencil;                     /* one stencil of the canvas's size, every target's */
static bool g_stencil_packed;                /* OES_packed_depth_stencil's, attached as both */
static uint8_t *g_rows;                      /* rows packed for an upload or a read */
static size_t g_rows_cap;

/* What the GPU did and what base did for it, said every 10 s. */
static struct {
    unsigned native, programs, patched, kept, read_back, layers, bitmaps_made, bitmaps_gone, glyphs_made, masks_made, frames, draws;
    double base_ms, show_ms, swap_ms, gpu_ms, blit_ms, layer_pixels;
} g_said;
static size_t g_bitmap_bytes;                /* of the bitmaps made textures (bitmap_tex) */
static bool g_frame_other;                   /* the views' frame going on drew something since a page's place was let through in it, or no page's was (page_let_through) */
static unsigned g_skipped, g_again;          /* frames of the views' not shown: the window had them already (page_alone; and of these, those that drew what was drawn before) */
static bool g_window_new = true;             /* the views' window's buffers are new ones, or its picture is: nothing is known of what it shows */
static int g_capsule_shown;                  /* what of Shift and Alt was in its corner when it was last shown (capsule_now) */
/* What is to be in the corner: which sign, and whose picture of it, the phone's own or ours (capsule.c). */
static int capsule_now(void) { return player_capsule_wanted() == PLAYER_CAPSULE_NONE ? 0 : player_capsule_wanted() + 16 * player_capsule_phone(); }
static int g_timing = -1;                    /* the flag gfx-gpu-timing: the GPU's work waited for, and timed */

/*
 * The flag gfx-gpu-timing-each: every step's GPU work waited for (glFinish) and its time counted by what it was -- the
 * pipeline is lost, so the times are each step's alone. Said with the 10 s line.
 */
enum { P_BATCH, P_STENCIL, P_CLEAR, P_LAYER, P_PATCH, P_UPLOAD, P_READ, P_COUNT };
static const char *const k_steps[P_COUNT] = { "batches", "stencil", "clears", "layers put on", "base's parts", "uploads", "reads" };
static long long now_us(void);
static int g_each = -1;
static double g_step_ms[P_COUNT];
static unsigned g_step_n[P_COUNT];
static long long g_step_t0;

static void step_begin(void)
{
    if (g_each < 0) {
        struct stat st;
        g_each = stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-timing-each", &st) == 0;
    }
    if (!g_each) return;
    p_glFinish();
    g_step_t0 = now_us();
}

static void step_end(int what)
{
    if (!g_each) return;
    p_glFinish();
    g_step_ms[what] += (double)(now_us() - g_step_t0) / 1000.0;
    g_step_n[what]++;
}
static long long g_said_at;

/* Why base drew for the GPU: a call's name and the reason, counted (said with the 10 s line). */
#define WHYS 24
static struct {
    char what[40];
    unsigned n;
} g_why[WHYS];

static void why(const char *what)
{
    int i;
    for (i = 0; i < WHYS; i++) {
        if (!g_why[i].what[0]) snprintf(g_why[i].what, sizeof(g_why[i].what), "%s", what);
        if (!strcmp(g_why[i].what, what)) {
            g_why[i].n++;
            return;
        }
    }
}

static long long now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

/* ------------------------------------------------------------------------------------------- OpenGL's state, kept */

/*
 * What OpenGL's state is, as this file last set it: each setter calls the driver only when it changes. A sequence that
 * sets the stencil's functions, the colour mask or the attributes itself ends with st_forget().
 */
static struct {
    GLuint fbo, prog, tex;
    int box[4];
    int blend;                               /* 0 none, 1 SRC_OVER, else 2 + a Porter-Duff mode */
    int stencil;                             /* 0 off, 1 the clip's test (the top bit) */
    bool scissor, valid;
    int ox, oy;                              /* where in the canvas the framebuffer's first pixel is (a layer's own texture) */
    int w, h;                                /* the canvas's size */
} S;

/*
 * The layers' textures: each as large as a layer needs, given back as the layer has been put on -- as the list it is put on in has been done --, and let go of when none has asked for it for
 * two seconds. Each with a stencil of its own once something in a layer asked for one.
 */
#define POOL 24
#define POOL_KEEP 2000000
typedef struct gpooled {
    gtarget t;
    GLuint stencil;
    int w, h, ox, oy;
    bool open, ready;                        /* a layer's now; its stencil is made ready for that one */
    int reader;                              /* the list that has yet to draw it, -1 none */
    long long used;
} gpooled;
static gpooled g_pool[POOL];

static void pool_done(int list)
{
    int i;
    for (i = 0; i < POOL; i++) if (g_pool[i].t.fbo && !g_pool[i].open && g_pool[i].reader == list) g_pool[i].reader = -1;
}

/* Each program as it is, and the same through a clip with round corners (g_round), with that clip as the program last had it. */
typedef struct gprog {
    GLuint plain, cut;
    GLint u_c, u_r, u_f, cut_f;              /* the clip's place and radii; a filter's numbers in the one and in the other */
    float rc[8];
} gprog;
static gprog g_progs[16];
static int g_nprogs;
static bool g_round_on, g_round_ok;          /* what is drawn goes through g_round; the programs for it are there */
static float g_round[8];

/* What is drawn from now on is cut to that rectangle with round corners (gstate.rc); NULL: is not. */
static void st_round(const float *rc)
{
    g_round_on = rc != NULL;
    if (rc) memcpy(g_round, rc, sizeof(g_round));
}

/* Nothing of it known: every setter calls the driver next time. */
/*
 * The tiled pass over the window's picture: open while drawing into it, its region the frame's (the clip the window's
 * canvas had at the frame's first drawing into the picture); ended before anything else is drawn into, read, or shown.
 */
static bool g_tiling, g_frame_new = true;
static int g_tile_box[4];
static GLuint g_tile_fbo;                    /* the picture's framebuffer, where the pass is */
static void tiling_end(void)
{
    if (!g_tiling) return;
    p_glEndTilingQCOM(TILE_COLOR);
    g_tiling = false;
}

static void st_forget(void)
{
    memset(&S, 0, sizeof(S));
    S.fbo = S.prog = S.tex = ~0u;
    S.blend = S.stencil = -1;
    S.box[0] = S.box[2] = -1;
    S.scissor = false;
    S.valid = true;
}

static void tiling_begin(void);
static void st_blend(int b);
static void st_stencil(int mode);

static void st_fbo(GLuint fbo, int w, int h)
{
    int i;
    if (!S.valid) st_forget();
    if (S.fbo == fbo) {
        if (fbo == g_tile_fbo && fbo) tiling_begin();
        return;
    }
    tiling_end();
    p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    /* (Another's list, or OpenGL itself: what this one's state is, nobody knows.) */
    st_forget();
    for (i = 0; i < g_nprogs; i++) memset(g_progs[i].rc, 0xFF, sizeof(g_progs[i].rc));
    for (i = 0; i < POOL && fbo; i++) if (g_pool[i].open && g_pool[i].t.fbo == fbo) S.ox = g_pool[i].ox, S.oy = g_pool[i].oy;
    p_glViewport(-S.ox, -S.oy, w, h);
    S.w = w;
    S.h = h;
    S.fbo = fbo;
    if (fbo == g_tile_fbo && fbo) tiling_begin();
}

static void st_box(const int *box)
{
    if (!S.scissor) {
        p_glEnable(GL_SCISSOR_TEST);
        S.scissor = true;
    }
    if (!memcmp(S.box, box, sizeof(S.box))) return;
    p_glScissor(box[0] - S.ox, box[1] - S.oy, box[2] - box[0], box[3] - box[1]);
    memcpy(S.box, box, sizeof(S.box));
}

/* The round clip told the program in use (by where a pixel is in the framebuffer). */
static void round_say(gprog *g, const float *rc)
{
    const float at[4] = { rc[0] - (float)S.ox, rc[1] - (float)S.oy, rc[2], rc[3] };
    p_glUniform4fv(g->u_c, 1, at);
    p_glUniform4fv(g->u_r, 1, rc + 4);
    memcpy(g->rc, rc, 8 * sizeof(float));
}

static void st_prog(GLuint p)
{
    gprog *g = NULL;
    int i;
    for (i = 0; g_round_on && !g && i < g_nprogs; i++) if (g_progs[i].plain == p && g_progs[i].cut) g = &g_progs[i], p = g->cut;
    if (S.prog != p) {
        p_glUseProgram(p);
        S.prog = p;
    }
    if (g && memcmp(g->rc, g_round, sizeof(g_round))) {
        round_say(g, g_round);
    }
}

/* What the state is said once more, into a list that begins anew (rec_run_all). */
static void st_again(void)
{
    const int blend = S.blend, stencil = S.stencil;
    const GLuint prog = S.prog;
    float rc[8];
    int box[4], i;
    bool cut = false;
    if (!S.valid || S.fbo == ~0u) return;
    p_glViewport(-S.ox, -S.oy, S.w, S.h);
    if (S.scissor) {
        memcpy(box, S.box, sizeof(box));
        S.scissor = false;
        S.box[0] = S.box[2] = -1;
        st_box(box);
    }
    S.blend = S.stencil = -1;
    if (blend >= 0) st_blend(blend);
    if (stencil >= 0) st_stencil(stencil);
    for (i = 0; i < g_nprogs; i++) {
        if (g_progs[i].cut && g_progs[i].cut == prog) {
            memcpy(rc, g_progs[i].rc, sizeof(rc));
            cut = true;
        }
        memset(g_progs[i].rc, 0xFF, sizeof(g_progs[i].rc));
    }
    if (prog == ~0u) return;
    p_glUseProgram(prog);
    for (i = 0; cut && i < g_nprogs; i++) if (g_progs[i].cut == prog) round_say(&g_progs[i], rc);
}

/* Where a filter's numbers go in the program in use, which is `p` or the same through a round clip. */
static GLint filter_at(GLuint p)
{
    int i;
    for (i = 0; i < g_nprogs; i++) if (g_progs[i].plain == p) return S.prog == p ? g_progs[i].u_f : g_progs[i].cut_f;
    return -1;
}

static void st_tex(GLuint t)
{
    if (S.tex == t) return;
    p_glBindTexture(GL_TEXTURE_2D, t);
    S.tex = t;
}

/* OpenGL's blending for a Porter-Duff mode of premultiplied colours; false for the others. */
static bool blend_funcs(int mode, GLenum *s, GLenum *d)
{
    switch (mode) {
    case MEGLER_GFX_BLEND_CLEAR: *s = GL_ZERO; *d = GL_ZERO; break;
    case MEGLER_GFX_BLEND_SRC: *s = GL_ONE; *d = GL_ZERO; break;
    case MEGLER_GFX_BLEND_DST: *s = GL_ZERO; *d = GL_ONE; break;
    case MEGLER_GFX_BLEND_SRC_OVER: *s = GL_ONE; *d = GL_ONE_MINUS_SRC_ALPHA; break;
    case MEGLER_GFX_BLEND_DST_OVER: *s = GL_ONE_MINUS_DST_ALPHA; *d = GL_ONE; break;
    case MEGLER_GFX_BLEND_SRC_IN: *s = GL_DST_ALPHA; *d = GL_ZERO; break;
    case MEGLER_GFX_BLEND_DST_IN: *s = GL_ZERO; *d = GL_SRC_ALPHA; break;
    case MEGLER_GFX_BLEND_SRC_OUT: *s = GL_ONE_MINUS_DST_ALPHA; *d = GL_ZERO; break;
    case MEGLER_GFX_BLEND_DST_OUT: *s = GL_ZERO; *d = GL_ONE_MINUS_SRC_ALPHA; break;
    case MEGLER_GFX_BLEND_SRC_ATOP: *s = GL_DST_ALPHA; *d = GL_ONE_MINUS_SRC_ALPHA; break;
    case MEGLER_GFX_BLEND_DST_ATOP: *s = GL_ONE_MINUS_DST_ALPHA; *d = GL_SRC_ALPHA; break;
    case MEGLER_GFX_BLEND_XOR: *s = GL_ONE_MINUS_DST_ALPHA; *d = GL_ONE_MINUS_SRC_ALPHA; break;
    case MEGLER_GFX_BLEND_PLUS: *s = GL_ONE; *d = GL_ONE; break;
    case MEGLER_GFX_BLEND_MODULATE: *s = GL_ZERO; *d = GL_SRC_COLOR; break;
    case MEGLER_GFX_BLEND_SCREEN: *s = GL_ONE; *d = GL_ONE_MINUS_SRC_COLOR; break;
    default: return false;
    }
    return true;
}

/* 0 none, 1 SRC_OVER, 2 + mode a Porter-Duff mode's. */
static void st_blend(int b)
{
    GLenum s = GL_ONE, d = GL_ONE_MINUS_SRC_ALPHA;
    if (S.blend == b) return;
    if (b == 0) {
        p_glDisable(GL_BLEND);
    } else {
        if (S.blend <= 0) p_glEnable(GL_BLEND);
        if (b >= 2) blend_funcs(b - 2, &s, &d);
        p_glBlendFunc(s, d);
    }
    S.blend = b;
}

static void st_stencil(int mode)
{
    if (S.stencil == mode) return;
    if (mode == 0) {
        p_glDisable(GL_STENCIL_TEST);
    } else {
        p_glEnable(GL_STENCIL_TEST);
        p_glStencilMask(0x00);
        p_glStencilFunc(GL_EQUAL, 0x80, 0x80);
        p_glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    }
    S.stencil = mode;
}

/* ------------------------------------------------------------------------------------------------------- programs */

/*
 * Every vertex: where (OpenGL's), uv, a colour (premultiplied, the memory's order), a shape's four numbers, a scale, and
 * what it is (K_*).
 */
#define VF 14
enum { A_POS, A_UV, A_COLOR, A_EXTRA, A_SCALE, A_KIND };
enum { K_COLOR = 0, K_BITMAP = 1, K_TINTED = 2, K_GLYPH = 3, K_ROUND = 4, K_RADIAL = 5, K_VIDEO = 6, K_RING = 7, K_BITMAP_BGRA = 8 };

static const char *k_vs =
    "attribute vec2 a_pos; attribute vec2 a_uv; attribute vec4 a_color; attribute vec4 a_extra; attribute float a_scale; attribute float a_kind;\n"
    "varying vec2 v_uv; varying vec4 v_color; varying vec4 v_extra; varying float v_scale; varying float v_kind;\n"
    "void main() { v_uv = a_uv; v_color = a_color; v_extra = a_extra; v_scale = a_scale; v_kind = a_kind; gl_Position = vec4(a_pos, 0.0, 1.0); }\n";

static const char *k_fs_color = "precision mediump float; varying vec4 v_color;\nvoid main() { gl_FragColor = v_color; }\n";

/* A bitmap (u_tex) by the paint's alpha. */
static const char *k_fs_tex =
    "precision mediump float; varying vec2 v_uv; varying vec4 v_color; uniform sampler2D u_tex;\n"
    "void main() { gl_FragColor = texture2D(u_tex, v_uv) * v_color.a; }\n";

/* A texture of R, G, B, A (the WebView's, Chromium's) into the canvas's B, G, R, A. */
static const char *k_fs_tex_bgra =
    "precision mediump float; varying vec2 v_uv; varying vec4 v_color; uniform sampler2D u_tex;\n"
    "void main() { gl_FragColor = texture2D(u_tex, v_uv).bgra * v_color.a; }\n";

/* A tinted one: the colour by the texel's alpha (Android's SRC_IN colour filter). */
static const char *k_fs_tint =
    "precision mediump float; varying vec2 v_uv; varying vec4 v_color; uniform sampler2D u_tex;\n"
    "void main() { gl_FragColor = v_color * texture2D(u_tex, v_uv).a; }\n";

/* The two for a pattern, a bitmap repeated many times over: its uv goes past 1, and a pixel of it is a small part of that. */
static const char *k_fs_pattern =
    "precision mediump float; varying highp vec2 v_uv; varying vec4 v_color; uniform sampler2D u_tex;\n"
    "void main() { gl_FragColor = texture2D(u_tex, v_uv) * v_color.a; }\n";
static const char *k_fs_pattern_tint =
    "precision mediump float; varying highp vec2 v_uv; varying vec4 v_color; uniform sampler2D u_tex;\n"
    "void main() { gl_FragColor = v_color * texture2D(u_tex, v_uv).a; }\n";

/* A glyph: the colour by its coverage in the atlas (u_atlas, texture unit 1). */
static const char *k_fs_mask =
    "precision mediump float; varying vec2 v_uv; varying vec4 v_color; uniform sampler2D u_atlas;\n"
    "void main() { gl_FragColor = v_color * texture2D(u_atlas, v_uv).a; }\n";

/*
 * A round rectangle or an oval, in its own units from its centre: v_uv the point, v_extra its half size and its corners'
 * radii, v_scale the canvas's pixels to a unit; its edge smoothed over a pixel (OpenGL ES 2.0 has no derivatives without
 * an extension: the matrix's scale stands for them).
 */
static const char *k_fs_round =
    "precision highp float; varying vec2 v_uv; varying vec4 v_color; varying vec4 v_extra; varying float v_scale;\n"
    "void main() {\n"
    "  vec2 q = abs(v_uv) - (v_extra.xy - v_extra.zw);\n"
    "  vec2 e = max(q, 0.0) / v_extra.zw;\n"
    "  float d = (length(e) - 1.0) * min(v_extra.z, v_extra.w);\n"
    "  gl_FragColor = v_color * clamp(0.5 - d * v_scale, 0.0, 1.0);\n"
    "}\n";

/* The outline of a round rectangle or a circle, in the same units: v_extra its half size, its corners' radius and half the line's width; by the distance from the line's middle. */
static const char *k_fs_ring =
    "precision highp float; varying vec2 v_uv; varying vec4 v_color; varying vec4 v_extra; varying float v_scale;\n"
    "void main() {\n"
    "  vec2 q = abs(v_uv) - v_extra.xy + v_extra.z;\n"
    "  float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - v_extra.z;\n"
    "  gl_FragColor = v_color * clamp(0.5 + (v_extra.w - abs(d)) * v_scale, 0.0, 1.0);\n"
    "}\n";

/*
 * A radial gradient: v_uv the point from its centre in radii, its table (u_tex, 256 x 1, clamped) at the distance, by the
 * paint's alpha. (A linear one is k_fs_tex's: its t changes along the drawing as the vertices' uv do.)
 */
static const char *k_fs_radial =
    "precision mediump float; varying vec2 v_uv; varying vec4 v_color; uniform sampler2D u_tex;\n"
    "void main() { float t = min(length(v_uv), 1.0); gl_FragColor = texture2D(u_tex, vec2(t * 0.99609375 + 0.001953125, 0.5)) * v_color.a; }\n";

/*
 * A texture by the paint's alpha and then through its colour filter (gfilter). A matrix takes the colours apart from their
 * alpha, red first (the memory has B, G, R, A), and gives them back premultiplied, as megler.h has it (THE PAINT). A colour
 * S put on by a mode: S (k.x + k.y Da) + D k.z + S D k.w is every Porter-Duff mode's, and modulate's, screen's and multiply's.
 */
static const char *k_fs_matrix =
    "precision mediump float; varying vec2 v_uv; varying vec4 v_color; uniform sampler2D u_tex; uniform vec4 u_f[5];\n"
    "void main() {\n"
    "  vec4 t = texture2D(u_tex, v_uv) * v_color.a; vec4 c = vec4(t.b, t.g, t.r, t.a);\n"
    "  if (c.a > 0.00196) c.rgb = min(c.rgb / c.a, 1.0);\n"
    "  vec4 o = clamp(vec4(dot(u_f[0], c), dot(u_f[1], c), dot(u_f[2], c), dot(u_f[3], c)) + u_f[4], 0.0, 1.0);\n"
    "  gl_FragColor = vec4(vec3(o.b, o.g, o.r) * o.a, o.a);\n"
    "}\n";
static const char *k_fs_filter =
    "precision mediump float; varying vec2 v_uv; varying vec4 v_color; uniform sampler2D u_tex; uniform vec4 u_f[2];\n"
    "void main() {\n"
    "  vec4 d = texture2D(u_tex, v_uv) * v_color.a;\n"
    "  gl_FragColor = clamp(u_f[0] * (u_f[1].x + u_f[1].y * d.a) + d * u_f[1].z + u_f[0] * d * u_f[1].w, 0.0, 1.0);\n"
    "}\n";

/* The window's picture shown: B, G, R, A to R, G, B, A, opaque. */
static const char *k_fs_present =
    "precision mediump float; varying vec2 v_uv; uniform sampler2D u_tex;\n"
    "void main() { vec4 c = texture2D(u_tex, v_uv); gl_FragColor = vec4(c.b, c.g, c.r, 1.0); }\n";

/* The same with its alpha, where the views have a hole for a video under them (videos_shown). */
static const char *k_fs_present_holes =
    "precision mediump float; varying vec2 v_uv; uniform sampler2D u_tex;\n"
    "void main() { gl_FragColor = texture2D(u_tex, v_uv).bgra; }\n";

/* A decoder's picture (NV12, unit 2) by the paint's alpha. The sampler takes its colours for BT.601's, always, as the display does: so they are (video.h). */
static const char *k_fs_video =
    "#extension GL_OES_EGL_image_external : require\n"
    "precision mediump float; varying vec2 v_uv; varying vec4 v_color; uniform samplerExternalOES u_video;\n"
    "void main() { gl_FragColor = vec4(texture2D(u_video, v_uv).bgr, 1.0) * v_color.a; }\n";

static GLuint shader(GLenum kind, const char *src)
{
    GLuint s = p_glCreateShader(kind);
    GLint ok = 0;
    p_glShaderSource(s, 1, &src, NULL);
    p_glCompileShader(s);
    p_glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        p_glGetShaderInfoLog(s, sizeof(log), NULL, log);
        player_log("gpu: a shader not compiled: %s", log);
        return 0;
    }
    return s;
}

static GLuint program_one(const char *fs)
{
    static GLuint v;                         /* one for all of them */
    GLuint p, f = shader(GL_FRAGMENT_SHADER, fs);
    GLint ok = 0, loc;
    if (!v) v = shader(GL_VERTEX_SHADER, k_vs);
    if (!v || !f) return 0;
    p = p_glCreateProgram();
    p_glAttachShader(p, v);
    p_glAttachShader(p, f);
    p_glBindAttribLocation(p, A_POS, "a_pos");
    p_glBindAttribLocation(p, A_UV, "a_uv");
    p_glBindAttribLocation(p, A_COLOR, "a_color");
    p_glBindAttribLocation(p, A_EXTRA, "a_extra");
    p_glBindAttribLocation(p, A_SCALE, "a_scale");
    p_glBindAttribLocation(p, A_KIND, "a_kind");
    p_glLinkProgram(p);
    p_glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) return 0;
    p_glUseProgram(p);
    if ((loc = p_glGetUniformLocation(p, "u_tex")) >= 0) p_glUniform1i(loc, 0);
    if ((loc = p_glGetUniformLocation(p, "u_atlas")) >= 0) p_glUniform1i(loc, 1);
    if ((loc = p_glGetUniformLocation(p, "u_video")) >= 0) p_glUniform1i(loc, 2);
    return p;
}

/*
 * A program, and the same with what it draws cut to an upright rectangle with round corners (st_round): so much of each pixel left as its middle is within half a
 * pixel of the edge. `keep`: it draws through clips.
 */
static GLuint program(const char *fs, bool keep)
{
    static const char *const cut =
        "\nuniform highp vec4 u_c; uniform highp vec4 u_r;\n"
        "void main() {\n"
        "  paint();\n"
        "  highp vec2 p = gl_FragCoord.xy - u_c.xy;\n"
        "  highp vec2 s = p.x > 0.0 ? u_r.xy : u_r.zw;\n"
        "  highp float r = p.y > 0.0 ? s.x : s.y;\n"
        "  highp vec2 q = abs(p) - u_c.zw + r;\n"
        "  gl_FragColor *= clamp(0.5 - (length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r), 0.0, 1.0);\n"
        "}\n";
    const GLuint plain = program_one(fs);
    const char *at = strstr(fs, "void main()");
    gprog *g;
    char src[3000];
    if (!plain || !keep || !at || g_nprogs == 16 || strlen(fs) + strlen(cut) + 16 > sizeof(src)) return plain;
    g = &g_progs[g_nprogs++];
    memset(g, 0, sizeof(*g));
    g->plain = plain;
    snprintf(src, sizeof(src), "%.*svoid paint()%s%s", (int)(at - fs), fs, at + 11, cut);
    g->cut = program_one(src);
    g->u_f = p_glGetUniformLocation(plain, "u_f");
    if (!g->cut) {
        g_round_ok = false;
        return plain;
    }
    g->u_c = p_glGetUniformLocation(g->cut, "u_c");
    g->u_r = p_glGetUniformLocation(g->cut, "u_r");
    g->cut_f = p_glGetUniformLocation(g->cut, "u_f");
    return plain;
}

static bool programs_make(void)
{
    struct stat st;
    g_nprogs = 0;
    g_round_ok = stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-stencil-rounds", &st) != 0;
    g_prog_color = program(k_fs_color, true);
    g_prog_tex = program(k_fs_tex, true);
    g_prog_tex_bgra = program(k_fs_tex_bgra, true);
    g_prog_tint = program(k_fs_tint, true);
    g_prog_pattern = program(k_fs_pattern, true);
    g_prog_pattern_tint = program(k_fs_pattern_tint, true);
    g_prog_mask = program(k_fs_mask, true);
    g_prog_round = program(k_fs_round, true);
    g_prog_ring = program(k_fs_ring, true);
    g_prog_present = program(k_fs_present, false);
    g_prog_radial = program(k_fs_radial, true);
    g_prog_matrix = program(k_fs_matrix, true);
    g_prog_filter = program(k_fs_filter, true);
    p_glEGLImageTargetTexture2DOES = (void (*)(GLenum, GLeglImageOES))player_egl_resolve("glEGLImageTargetTexture2DOES");
    /* (The views' picture with places to see through: for a page's window under it, and a video's, whose picture is a texture too where it is drawn among the views.) */
    g_prog_present_holes = program(k_fs_present_holes, false);
    if (g_prog_present_holes && p_glEGLImageTargetTexture2DOES) g_prog_video = program(k_fs_video, true);
    return g_prog_color && g_prog_tex && g_prog_tex_bgra && g_prog_pattern && g_prog_pattern_tint && g_prog_tint && g_prog_mask && g_prog_round && g_prog_ring && g_prog_present && g_prog_radial && g_prog_matrix && g_prog_filter;
}

/* ------------------------------------------------------------------------------------------------------- batches */

/*
 * Drawings of one kind in a row, into one target, through one clip, with one texture and blending: one glDrawArrays.
 * Each takes room in the batch for its triangles' vertices; anything that sets OpenGL's state itself flushes it first.
 */
static struct {
    GLuint fbo, prog, tex;
    int w, h, blend, stencil;
    int box[4];
    bool rounded;
    float rc[8];
} K;
static float *g_bv;
static int g_bn, g_bcap;

static void batch_flush(void)
{
    if (!g_bn) return;
    st_fbo(K.fbo, K.w, K.h);
    st_box(K.box);
    st_blend(K.blend);
    st_stencil(K.stencil);
    st_round(K.rounded ? K.rc : NULL);
    st_prog(K.prog);
    if (K.prog == g_prog_video && K.prog) {
        /* (Bound each time, whatever is: a picture written into the same buffer since is seen by the driver only then.) */
        p_glActiveTexture(GL_TEXTURE2);
        p_glBindTexture(GL_TEXTURE_EXTERNAL_OES, K.tex);
        p_glActiveTexture(GL_TEXTURE0);
    } else if (K.tex) {
        st_tex(K.tex);
    }
    p_glVertexAttribPointer(A_POS, 2, GL_FLOAT, GL_FALSE, VF * 4, g_bv);
    p_glVertexAttribPointer(A_UV, 2, GL_FLOAT, GL_FALSE, VF * 4, g_bv + 2);
    p_glVertexAttribPointer(A_COLOR, 4, GL_FLOAT, GL_FALSE, VF * 4, g_bv + 4);
    p_glVertexAttribPointer(A_EXTRA, 4, GL_FLOAT, GL_FALSE, VF * 4, g_bv + 8);
    p_glVertexAttribPointer(A_SCALE, 1, GL_FLOAT, GL_FALSE, VF * 4, g_bv + 12);
    p_glVertexAttribPointer(A_KIND, 1, GL_FLOAT, GL_FALSE, VF * 4, g_bv + 13);
    p_glEnableVertexAttribArray(A_KIND);
    p_glEnableVertexAttribArray(A_POS);
    p_glEnableVertexAttribArray(A_UV);
    p_glEnableVertexAttribArray(A_COLOR);
    p_glEnableVertexAttribArray(A_EXTRA);
    p_glEnableVertexAttribArray(A_SCALE);
    step_begin();
    p_glDrawArrays(GL_TRIANGLES, 0, g_bn);
    step_end(P_BATCH);
    g_bn = 0;
    g_said.draws++;
}

/* The kind of the vertices quad_vtx writes next (K_*). */
static float g_kind;

/* How the shapes drawn next are blended (st_blend): SRC_OVER but within soft_mix's. */
static int g_mix = 1;

/* One vertex's numbers. */
static float *vtx(float *v, float x, float y, float u, float t, const float *col, const float *ex, float sc)
{
    v[0] = x, v[1] = y, v[2] = u, v[3] = t;
    v[4] = col[0], v[5] = col[1], v[6] = col[2], v[7] = col[3];
    if (ex) v[8] = ex[0], v[9] = ex[1], v[10] = ex[2], v[11] = ex[3];
    else v[8] = v[9] = v[10] = v[11] = 0;
    v[12] = sc;
    v[13] = g_kind;
    return v + VF;
}

/* A quad (corners: top left, top right, bottom left, bottom right; uv likewise) as two triangles into `v`. */
static float *quad_vtx(float *v, const float *pos, const float *uv, const float *col, const float *ex, float sc)
{
    static const int k[6] = { 0, 1, 2, 1, 3, 2 };
    int i;
    for (i = 0; i < 6; i++) v = vtx(v, pos[2 * k[i]], pos[2 * k[i] + 1], uv[2 * k[i]], uv[2 * k[i] + 1], col, ex, sc);
    return v;
}

/* ------------------------------------------------------------------------------------------- drawing, unbatched */

/* The direct drawings' attributes: a colour, the kind and the rest as constants, the positions and uv from arrays. */
static void direct_attribs(const float *pos, const float *uv, const float *col, int kind)
{
    p_glVertexAttribPointer(A_POS, 2, GL_FLOAT, GL_FALSE, 0, pos);
    p_glEnableVertexAttribArray(A_POS);
    p_glVertexAttribPointer(A_UV, 2, GL_FLOAT, GL_FALSE, 0, uv);
    p_glEnableVertexAttribArray(A_UV);
    p_glDisableVertexAttribArray(A_COLOR);
    p_glDisableVertexAttribArray(A_EXTRA);
    p_glDisableVertexAttribArray(A_SCALE);
    p_glDisableVertexAttribArray(A_KIND);
    p_glVertexAttrib4f(A_COLOR, col[0], col[1], col[2], col[3]);
    p_glVertexAttrib4f(A_EXTRA, 0, 0, 0, 0);
    p_glVertexAttrib1f(A_SCALE, 1);
    /* (The direct drawings: a colour, or a texture by its alpha. Not g_kind: that is what the batch is writing.) */
    p_glVertexAttrib1f(A_KIND, (float)kind);
}

/* -------------------------------------------------------------------------------------------------- the window */

/* Whether the app's own flag webview-vsync is on (its files/webview-vsync, or the player's data flags). */
static bool webview_vsync_on(void) { return mg_flag_state("webview-vsync"); }

static bool g_shell_vsync, g_shell_vsync_checked;

/* The surface's swaps, and the stencil of the canvases' size: with each new surface of the window. */
static void surface_settle(int w, int h)
{
    struct stat st;
    /* (The flags gfx-gpu-vsync or webview-vsync: each swap waits for the screen's refresh.) */
    const bool vsync = stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-vsync", &st) == 0 || webview_vsync_on();
    g_shell_vsync = vsync;
    p_eglSwapInterval(g_dpy, vsync ? 1 : 0);
    /* The stencil: eight bits of its own where the driver has them, else the packed depth and stencil. */
    if (!g_stencil) p_glGenRenderbuffers(1, &g_stencil);
    p_glBindRenderbuffer(GL_RENDERBUFFER, g_stencil);
    if (!g_stencil_packed) p_glRenderbufferStorage(GL_RENDERBUFFER, GL_STENCIL_INDEX8, w, h);
    if (g_stencil_packed || p_glGetError() != GL_NO_ERROR) {
        p_glRenderbufferStorage(GL_RENDERBUFFER, 0x88F0 /* GL_DEPTH24_STENCIL8_OES */, w, h);
        g_stencil_packed = true;
    }
    g_cw = w;
    g_ch = h;
}

/*
 * The child window for a canvas of another size (the screen turned: turn.c), and shown again (window_hide, as the canvas before went): its
 * buffers and its surface made anew; the context, the programs and the textures stay.
 */
static bool window_fit(int w, int h)
{
    const int size[2] = { w, h };
    int visible = 1;
    if (w != g_cw || h != g_ch) {
        p_eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        p_eglDestroySurface(g_dpy, g_surf);
        g_surf = EGL_NO_SURFACE;
        g_window_new = true;
        screen_destroy_window_buffers(g_child);
        if (!player_window_shape(g_child, size) || screen_create_window_buffers(g_child, 2) != 0) {
            player_log("gpu: the child window's buffers of %dx%d refused (errno %d)", w, h, errno);
            return false;
        }
        g_surf = p_eglCreateWindowSurface(g_dpy, g_config, (EGLNativeWindowType)g_child, NULL);
        if (g_surf == EGL_NO_SURFACE || !p_eglMakeCurrent(g_dpy, g_surf, g_surf, g_ctx)) {
            player_log("gpu: no window surface of %dx%d (EGL error 0x%x)", w, h, p_eglGetError());
            return false;
        }
        st_forget();
        surface_settle(w, h);
        st_forget();
        player_log("gpu: the window is %dx%d now, turned %d degrees", w, h, g_player.angle);
    }
    screen_set_window_property_iv(g_child, SCREEN_PROPERTY_VISIBLE, &visible);
    return true;
}

/* The child window over the app's, with an EGL window surface: made once. */
/* The windows of the app's group, from the bottom: a page's, a film's, an OpenGL view's; a media overlay's; the views'; an OpenGL view's over them. */
enum { UNDER_Z = 1, OVERLAY_Z = 2, VIEWS_Z = 3, OVER_Z = 4 };

static bool pages_on_gpu(void);

static bool window_make(int w, int h)
{
    static const EGLint config_attribs[] = { EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                                             EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
    static const EGLint context_attribs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    char group[64];
    int usage = SCREEN_USAGE_OPENGL_ES2, format = SCREEN_FORMAT_RGBA8888, size[2] = { w, h }, z = VIEWS_Z, visible = 1, i;
    const int premultiplied = SCREEN_PRE_MULTIPLIED_ALPHA, touched = SCREEN_SENSITIVITY_ALWAYS;
    EGLint n = 0;
    if (!gl_load()) return false;
    g_dpy = p_eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (g_dpy == EGL_NO_DISPLAY || !p_eglInitialize(g_dpy, NULL, NULL)) return false;
    if (!p_eglChooseConfig(g_dpy, config_attribs, &g_config, 1, &n) || n < 1) {
        player_log("gpu: no EGL configuration for the window");
        return false;
    }
    {
        /*
         * The WebView's render thread's context, where it has one: the two share their textures, so a page the render thread
         * draws into a texture is the window's to draw by its name (mg_java_webview.c, mg_java_gl_shares_textures). Where the
         * render thread's context is made later, it is made with this one as its share_context (gl_share_context below).
         */
        void *share = mg_java_webview_context();
        bool shares = true;
        if (!share && g_player.screen_w >= 1440 && g_player.screen_h >= 1440 && pages_on_gpu()) {
            /*
             * A Passport's EGL has OpenGL ES 3, and ANGLE, which Chromium brings with it, takes its display for one of 3 by that. The pages' context, made to share with a window's of 2, was of 2: ANGLE filled
             * its table of functions by that and called glGenTransformFeedbacks, which is 3's, through a null pointer (Reddit, 0.1.0.94; vycandy1995-lgtm found it in ANGLE's source). So the window's is of 3 from the start.
             */
            static const EGLint three[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
            g_ctx = p_eglCreateContext(g_dpy, g_config, EGL_NO_CONTEXT, three);
            if (g_ctx != EGL_NO_CONTEXT) player_log("gpu: the window's context is of OpenGL ES 3, for the pages of a WebView on the graphics processor (the flag webview-gpu)");
        }
        if (g_ctx == EGL_NO_CONTEXT) g_ctx = p_eglCreateContext(g_dpy, g_config, share ? share : EGL_NO_CONTEXT, context_attribs);
        if (g_ctx == EGL_NO_CONTEXT && share) {
            /* (Made first, the render thread's may be of OpenGL ES 3, which a Passport's EGL lets share with its like alone: mg_java_webview.c, wv_egl. What is drawn here is OpenGL ES 2's in either.) */
            static const EGLint es3[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
            const EGLint error = p_eglGetError();
            g_ctx = p_eglCreateContext(g_dpy, g_config, share, es3);
            if (g_ctx != EGL_NO_CONTEXT) player_log("gpu: the window's context is of OpenGL ES 3, as the WebView's it shares with (one of 2: EGL error 0x%x)", error);
        }
        if (g_ctx == EGL_NO_CONTEXT && share) {
            player_log("gpu: the window's context does not share with the WebView's (EGL error 0x%x): its pages are drawn in software", p_eglGetError());
            g_ctx = p_eglCreateContext(g_dpy, g_config, EGL_NO_CONTEXT, context_attribs);
            shares = false;
        }
        if (g_ctx == EGL_NO_CONTEXT) return false;
        g_shared = shares;                   /* (Not of one group: a name of the render thread's is nothing here, or another picture.) */
    }
    snprintf(group, sizeof(group), "megler-%d", (int)getpid());
    /* (The app's window group is made with its window: player.c.) */
    if (screen_create_window_type(&g_child, g_player.ctx, SCREEN_CHILD_WINDOW) != 0) {
        player_log("gpu: no child window (errno %d)", errno);
        return false;
    }
    if (screen_join_window_group(g_child, group) != 0) player_log("gpu: the child window not in the app's group (errno %d)", errno);
    screen_set_window_property_iv(g_child, SCREEN_PROPERTY_USAGE, &usage);
    screen_set_window_property_iv(g_child, SCREEN_PROPERTY_FORMAT, &format);
    player_window_shape(g_child, size);
    /* (Over the videos' windows, video.c.) */
    screen_set_window_property_iv(g_child, SCREEN_PROPERTY_ZORDER, &z);
    screen_set_window_property_iv(g_child, SCREEN_PROPERTY_ALPHA_MODE, &premultiplied);
    /* (Touches are its own where a video's window is seen through it too: Screen passes those of a transparent place on to the window under it.) */
    screen_set_window_property_iv(g_child, SCREEN_PROPERTY_SENSITIVITY, &touched);
    screen_set_window_property_iv(g_child, SCREEN_PROPERTY_VISIBLE, &visible);
    if (screen_create_window_buffers(g_child, 2) != 0) {
        player_log("gpu: the child window's buffers refused (errno %d)", errno);
        return false;
    }
    g_surf = p_eglCreateWindowSurface(g_dpy, g_config, (EGLNativeWindowType)g_child, NULL);
    if (g_surf == EGL_NO_SURFACE) {
        player_log("gpu: no window surface (EGL error 0x%x)", p_eglGetError());
        return false;
    }
    if (!p_eglMakeCurrent(g_dpy, g_surf, g_surf, g_ctx)) return false;
    if (!programs_make()) {
        player_log("gpu: the programs were not made");
        return false;
    }
    tiling_load();
    p_glGenTextures(PATCHES, g_patch);
    for (i = 0; i < PATCHES; i++) {
        p_glBindTexture(GL_TEXTURE_2D, g_patch[i]);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    surface_settle(w, h);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    p_glPixelStorei(GL_PACK_ALIGNMENT, 4);
    p_glActiveTexture(GL_TEXTURE0);
    st_forget();
    player_log("gpu: the window drawn on the GPU, %dx%d, shown in a child window (screen %dx%d)", w, h, g_player.screen_w, g_player.screen_h);
    return true;
}

static bool soft_wanted(void);

/*
 * What the window's first frame on the GPU needs and no app has a say in -- the driver's libraries, EGL, the child window and its surface, the programs -- made by a thread
 * of its own at the app's start: 330 to 350 ms on the Leap, from the app's first frame to its being seen, while the phone's second core has little to do
 * in the start's first half second. The context is let go of again, for the thread that shows the frame (current). An empty window shows nothing.
 * The flag gfx-gpu-late: made at the first present, as before.
 */
static pthread_mutex_t g_ahead_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_ahead_over = PTHREAD_COND_INITIALIZER;
static bool g_ahead_now, g_ahead_there, g_ahead_asked;
static pthread_t g_ahead_thread;
static int g_ahead_size[2], g_ahead_raised;
static int g_first_waited = -1;              /* ms the app's first frame waited for all that; -1: there was none yet; -2: said */

static void *ahead_main(void *arg)
{
    const long long t0 = now_us();
    (void)arg;
    pthread_mutex_lock(&g_ahead_lock);
    g_ahead_thread = pthread_self();
    g_ahead_there = true;
    if (g_ahead_asked) pthread_setschedprio(pthread_self(), g_ahead_raised);
    pthread_mutex_unlock(&g_ahead_lock);
    if (!soft_wanted()) {
        const bool ok = window_make(g_ahead_size[0], g_ahead_size[1]);
        if (g_ctx != EGL_NO_CONTEXT) p_eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        st_forget();
        if (ok) player_log("gpu: ready ahead of the first frame, in %d ms", (int)((now_us() - t0) / 1000));
        else g_failed = true;
    }
    pthread_mutex_lock(&g_ahead_lock);
    g_ahead_now = g_ahead_there = false;
    pthread_cond_broadcast(&g_ahead_over);
    pthread_mutex_unlock(&g_ahead_lock);
    return NULL;
}

void player_gpu_ahead(int w, int h)
{
    struct stat st;
    struct sched_param p;
    pthread_attr_t a;
    pthread_t t;
    int policy;
    if (w <= 0 || h <= 0 || g_ctx != EGL_NO_CONTEXT || stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-late", &st) == 0) return;
    g_ahead_size[0] = w;
    g_ahead_size[1] = h;
    g_ahead_now = true;
    /* (A step below the app's main thread, which starts meanwhile.) */
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_getschedparam(pthread_self(), &policy, &p) == 0 && p.sched_priority > 2) {
        p.sched_priority--;
        pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
        pthread_attr_setschedpolicy(&a, policy);
        pthread_attr_setschedparam(&a, &p);
    }
    if (pthread_create(&t, &a, ahead_main, NULL) != 0) g_ahead_now = false;
    pthread_attr_destroy(&a);
}

/*
 * The first frame is there and what it is shown with is not: that thread goes on a step above who waits for it, for nobody lends a priority to what a condition is waited for. A step below the
 * app's main thread as it is made, it had no turn while the app's other threads worked on: Play Store's first frame was drawn 3.0 s after its start on the Leap and seen after 8.2, once after 37.
 */
static void ahead_wait(bool frame)
{
    const long long t0 = now_us();
    struct sched_param p;
    int policy;
    pthread_mutex_lock(&g_ahead_lock);
    if (g_ahead_now && !g_ahead_asked && pthread_getschedparam(pthread_self(), &policy, &p) == 0) {
        g_ahead_asked = true;
        g_ahead_raised = p.sched_priority + 1;
        if (g_ahead_there) pthread_setschedprio(g_ahead_thread, g_ahead_raised);
    }
    while (g_ahead_now) pthread_cond_wait(&g_ahead_over, &g_ahead_lock);
    pthread_mutex_unlock(&g_ahead_lock);
    if (frame && g_first_waited == -1) g_first_waited = (int)((now_us() - t0) / 1000);
}

static void videos_none(void);

static void window_hide(void)
{
    int visible = 0;
    videos_none();
    if (g_child) screen_set_window_property_iv(g_child, SCREEN_PROPERTY_VISIBLE, &visible);
}

/*
 * The context current on this thread, which draws and shows the frames: the core's render thread. It stays there: to let go of it after
 * each frame and take it again is 15 ms a frame on the Adreno 225, which finishes all it was given each time. What other threads would
 * have of the GPU -- the main thread lets go of the window's canvas as the screen is turned, bitmaps go -- waits for that thread (gone).
 */
static bool current(void)
{
    if (g_ctx == EGL_NO_CONTEXT) return false;
    if (p_eglGetCurrentContext() == g_ctx) return true;
    st_forget();
    return p_eglMakeCurrent(g_dpy, g_surf, g_surf, g_ctx) == EGL_TRUE;
}

/* The GPU's pictures of canvases let go of by another thread than draws them, for that one to delete (gone_settle). */
static pthread_mutex_t g_gone_lock = PTHREAD_MUTEX_INITIALIZER;
static gtarget *g_gone_targets;
static int g_ngone_targets;

static void target_gone(const gtarget *t)
{
    gtarget *more;
    if (!t->fbo && !t->tex) return;
    pthread_mutex_lock(&g_gone_lock);
    more = (gtarget *)realloc(g_gone_targets, (size_t)(g_ngone_targets + 1) * sizeof(*more));
    if (more) {
        g_gone_targets = more;
        g_gone_targets[g_ngone_targets++] = *t;
    }
    pthread_mutex_unlock(&g_gone_lock);
}

/* ------------------------------------------------------------------------------------------------------- targets */

static bool picture_make(gtarget *t, int w, int h, bool stencil)
{
    batch_flush();
    st_forget();
    p_glGenTextures(1, &t->tex);
    p_glBindTexture(GL_TEXTURE_2D, t->tex);
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    p_glGenFramebuffers(1, &t->fbo);
    p_glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
    if (stencil) p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_stencil);
    if (stencil && g_stencil_packed) p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_stencil);
    if (p_glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        player_log("gpu: a framebuffer of %dx%d%s is not complete", w, h, !stencil ? "" : g_stencil_packed ? " with a stencil (packed with depth)" : " with a stencil");
        st_forget();
        return false;
    }
    st_forget();
    return true;
}

/* The canvas's own picture, with the stencil. */
static bool target_make(gtarget *t, int w, int h) { return picture_make(t, w, h, true); }

static void target_free(gtarget *t)
{
    batch_flush();
    st_forget();
    if (t->fbo) p_glDeleteFramebuffers(1, &t->fbo);
    if (t->tex) p_glDeleteTextures(1, &t->tex);
    t->fbo = t->tex = 0;
}

static void pool_free(gpooled *p)
{
    target_free(&p->t);
    if (p->stencil) p_glDeleteRenderbuffers(1, &p->stencil);
    memset(p, 0, sizeof(*p));
    p->reader = -1;
}

static size_t pool_bytes(void)
{
    size_t n = 0;
    int i;
    for (i = 0; i < POOL; i++) if (g_pool[i].t.fbo) n += (size_t)g_pool[i].w * (size_t)g_pool[i].h * 4;
    return n;
}

/* Those nobody has asked for since `before` let go of; how many there were. */
static int pool_trim(long long before)
{
    int i, n = 0;
    for (i = 0; i < POOL; i++) {
        if (!g_pool[i].t.fbo || g_pool[i].open || g_pool[i].reader >= 0 || g_pool[i].used >= before) continue;
        pool_free(&g_pool[i]);
        n++;
    }
    return n;
}

/* The canvas whose layers they were is gone: none is open. (`here`: OpenGL's context is this thread's, and they go too.) */
static void pool_none(bool here)
{
    int i;
    rec_drop();
    for (i = 0; i < POOL; i++) {
        g_pool[i].open = false;
        g_pool[i].reader = -1;
    }
    if (here) pool_trim(now_us() + 1);
    st_forget();
}

/* One of the pool's of w x h pixels or somewhat more, for a layer of the canvas's; -1: none to be had. */
static int pool_take(const gcan *c, int w, int h)
{
    const size_t most = (size_t)c->w * (size_t)c->h * 4 * 6;
    int i, best, turn;
    w = (w + 63) & ~63;
    h = (h + 63) & ~63;
    if (w > c->w) w = c->w;
    if (h > c->h) h = c->h;
    for (turn = 0;; turn++) {
        int room = -1;
        for (i = 0, best = -1; i < POOL; i++) {
            const gpooled *p = &g_pool[i];
            if (!p->t.fbo) room = i;
            else if (!p->open && p->reader < 0 && p->w >= w && p->h >= h && p->w * p->h <= 2 * w * h && (best < 0 || p->w * p->h < g_pool[best].w * g_pool[best].h)) best = i;
        }
        if (best >= 0) return best;
        if (room >= 0 && (turn > 2 || pool_bytes() + (size_t)w * (size_t)h * 4 <= most)) {
            gpooled *p = &g_pool[room];
            batch_flush();
            memset(p, 0, sizeof(*p));
            p->reader = -1;
            if (!picture_make(&p->t, w, h, false)) {
                pool_free(p);
                return -1;
            }
            p->w = w;
            p->h = h;
            return room;
        }
        /* (Full: those that are no layer's just now, and too small or too large for this one, go; then one that a list still draws from is taken as it is, once it has; made anew only where
           none of those will do either. A frame of more layers of the whole screen than there is room for had every texture let go of and made again: 3 frames a second, for 15.) */
        if (turn == 0 || turn == 2) {
            pool_trim(now_us() + 1);
        } else if (turn == 1) {
            batch_flush();
            rec_run_all();
        } else {
            return -1;
        }
    }
}

static gstate *top(gcan *c) { return &c->g->st[c->g->depth]; }

static bool box_none(const int *b) { return b[2] <= b[0] || b[3] <= b[1]; }
static gtarget *target_of(gcan *c) { return top(c)->target ? &c->g->layers[top(c)->target - 1].t : &c->g->pic; }

/* Unbatched drawing into the canvas's current target, within `box` (the scissor), the stencil off. */
static void bind(gcan *c, const int *box)
{
    batch_flush();
    st_fbo(target_of(c)->fbo, c->w, c->h);
    st_box(box);
    st_stencil(0);
    st_round(NULL);
}

/* A canvas point to OpenGL's: x and y in [-1, 1], row 0 at y -1 (the memory's order). */
static void to_gl(gcan *c, float x, float y, float *out)
{
    out[0] = 2.0f * x / (float)c->w - 1.0f;
    out[1] = 2.0f * y / (float)c->h - 1.0f;
}

/* The rectangle (l, t, r, b) of the drawing's coordinates through the matrix, as corners (a strip's order). */
static void quad_mapped(gcan *c, const float *m, float l, float t, float r, float b, float *pos)
{
    float x[4] = { l, r, l, r }, y[4] = { t, t, b, b };
    int i;
    for (i = 0; i < 4; i++) to_gl(c, m[0] * x[i] + m[1] * y[i] + m[2], m[3] * x[i] + m[4] * y[i] + m[5], pos + 2 * i);
}

/* A paint's colour, premultiplied, in the memory's order (B, G, R, A): what a program draws into the target. */
static void premul(uint32_t argb, float *out)
{
    float a = (float)((argb >> 24) & 255) / 255.0f;
    out[0] = (float)(argb & 255) / 255.0f * a;
    out[1] = (float)((argb >> 8) & 255) / 255.0f * a;
    out[2] = (float)((argb >> 16) & 255) / 255.0f * a;
    out[3] = a;
}

/* -------------------------------------------------------------------------------------------- pixels, both ways */

static uint8_t *rows_buf(size_t n)
{
    if (n > g_rows_cap) {
        uint8_t *grown = (uint8_t *)realloc(g_rows, n);
        if (!grown) return NULL;
        g_rows = grown;
        g_rows_cap = n;
    }
    return g_rows;
}

/* The target's pixels of `box` into the memory where they are (glReadPixels: rows from the box's top, as stored). */
static void read_back(gcan *c, GLuint fbo, const int *box)
{
    int w = box[2] - box[0], h = box[3] - box[1], y;
    uint8_t *r;
    if (w <= 0 || h <= 0 || !(r = rows_buf((size_t)w * (size_t)h * 4))) return;
    batch_flush();
    st_fbo(fbo, c->w, c->h);
    tiling_end();
    step_begin();
    p_glReadPixels(box[0] - S.ox, box[1] - S.oy, w, h, GL_RGBA, GL_UNSIGNED_BYTE, r);
    step_end(P_READ);
    for (y = 0; y < h; y++) memcpy(c->px + (size_t)(box[1] + y) * (size_t)c->stride + (size_t)box[0] * 4, r + (size_t)y * (size_t)w * 4, (size_t)w * 4);
    g_said.read_back++;
}

/* The memory's pixels of `box` into texture `tex` at (dx, dy). */
static void upload(gcan *c, GLuint tex, const int *box, int dx, int dy)
{
    int w = box[2] - box[0], h = box[3] - box[1], y;
    uint8_t *r;
    if (w <= 0 || h <= 0) return;
    batch_flush();
    tiling_end();
    st_tex(tex);
    if (box[0] == 0 && w == c->w && c->stride == w * 4) {
        p_glTexSubImage2D(GL_TEXTURE_2D, 0, dx, dy, w, h, GL_RGBA, GL_UNSIGNED_BYTE, c->px + (size_t)box[1] * (size_t)c->stride);
        return;
    }
    if (!(r = rows_buf((size_t)w * (size_t)h * 4))) return;
    for (y = 0; y < h; y++) memcpy(r + (size_t)y * (size_t)w * 4, c->px + (size_t)(box[1] + y) * (size_t)c->stride + (size_t)box[0] * 4, (size_t)w * 4);
    p_glTexSubImage2D(GL_TEXTURE_2D, 0, dx, dy, w, h, GL_RGBA, GL_UNSIGNED_BYTE, r);
}

/* The colour filter of a paint as a program takes it: FILTER_NONE where it has none, false for one no program does. */
static bool filter_of(const megler_gfx_paint *p, gfilter *f)
{
    float *k = f->v + 4, sa;
    int i;
    f->kind = FILTER_NONE;
    if (p->filter_matrix) {
        const float *m = p->filter_matrix;
        for (i = 0; i < 4; i++, m += 5) {
            memcpy(f->v + 4 * i, m, sizeof(float) * 4);
            f->v[16 + i] = m[4] / 255.0f;
        }
        f->kind = FILTER_MATRIX;
        return true;
    }
    if (p->filter_mode < 0) return true;
    premul(p->filter_color, f->v);
    sa = f->v[3];
    k[0] = k[1] = k[2] = k[3] = 0;
    switch (p->filter_mode) {
    case MEGLER_GFX_BLEND_CLEAR: break;
    case MEGLER_GFX_BLEND_SRC: k[0] = 1; break;
    case MEGLER_GFX_BLEND_DST: k[2] = 1; break;
    case MEGLER_GFX_BLEND_SRC_OVER: k[0] = 1, k[2] = 1 - sa; break;
    case MEGLER_GFX_BLEND_DST_OVER: k[0] = 1, k[1] = -1, k[2] = 1; break;
    case MEGLER_GFX_BLEND_SRC_IN: k[1] = 1; break;
    case MEGLER_GFX_BLEND_DST_IN: k[2] = sa; break;
    case MEGLER_GFX_BLEND_SRC_OUT: k[0] = 1, k[1] = -1; break;
    case MEGLER_GFX_BLEND_DST_OUT: k[2] = 1 - sa; break;
    case MEGLER_GFX_BLEND_SRC_ATOP: k[1] = 1, k[2] = 1 - sa; break;
    case MEGLER_GFX_BLEND_DST_ATOP: k[0] = 1, k[1] = -1, k[2] = sa; break;
    case MEGLER_GFX_BLEND_XOR: k[0] = 1, k[1] = -1, k[2] = 1 - sa; break;
    case MEGLER_GFX_BLEND_PLUS: k[0] = 1, k[2] = 1; break;
    case MEGLER_GFX_BLEND_MODULATE: k[3] = 1; break;
    case MEGLER_GFX_BLEND_SCREEN: k[0] = 1, k[2] = 1, k[3] = -1; break;
    case MEGLER_GFX_BLEND_MULTIPLY: k[0] = 1, k[1] = -1, k[2] = 1 - sa, k[3] = 1; break;
    default: return false;
    }
    f->kind = FILTER_COLOUR;
    return true;
}

/* A quad's texture through a colour filter, unbatched: what is bound (bind) and the blending as they are. */
static void draw_filtered(GLuint tex, const float *pos, const float *uv, float alpha, const gfilter *f)
{
    const bool matrix = f->kind == FILTER_MATRIX;
    float col[4] = { 1, 1, 1, alpha };
    st_prog(matrix ? g_prog_matrix : g_prog_filter);
    p_glUniform4fv(filter_at(matrix ? g_prog_matrix : g_prog_filter), matrix ? 5 : 2, f->v);
    st_tex(tex);
    direct_attribs(pos, uv, col, K_BITMAP);
    step_begin();
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    step_end(P_LAYER);
    g_said.draws++;
}

/* Texture `tex` (tw x th) of [sl, st, sr, sb] (texels) drawn at the box `d` (pixels) of the bound target, by its alpha (and
   then through the filter, where there is one). */
static void draw_tex_box(gcan *c, GLuint tex, int tw, int th, const float *s, const int *d, float alpha, const gfilter *filter)
{
    float pos[8], uv[8], col[4] = { 1, 1, 1, alpha };
    to_gl(c, (float)d[0], (float)d[1], pos);
    to_gl(c, (float)d[2], (float)d[1], pos + 2);
    to_gl(c, (float)d[0], (float)d[3], pos + 4);
    to_gl(c, (float)d[2], (float)d[3], pos + 6);
    uv[0] = s[0] / tw, uv[1] = s[1] / th, uv[2] = s[2] / tw, uv[3] = s[1] / th;
    uv[4] = s[0] / tw, uv[5] = s[3] / th, uv[6] = s[2] / tw, uv[7] = s[3] / th;
    if (filter && filter->kind) {
        draw_filtered(tex, pos, uv, alpha, filter);
        return;
    }
    st_prog(g_prog_tex);
    st_tex(tex);
    direct_attribs(pos, uv, col, K_BITMAP);
    step_begin();
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    step_end(P_LAYER);
    g_said.draws++;
}

/* ------------------------------------------------------------------------------------------- base drawing for it */

static void box_and(int *box, const int *with)
{
    if (with[0] > box[0]) box[0] = with[0];
    if (with[1] > box[1]) box[1] = with[1];
    if (with[2] < box[2]) box[2] = with[2];
    if (with[3] < box[3]) box[3] = with[3];
}

/* The pixels a drawing of (l, t, r, b) through the matrix can touch, `pad` more each way. */
static void box_whole(gcan *c, float l, float t, float r, float b, float pad, int *box)
{
    const float *m = top(c)->m;
    float x[4] = { l, r, l, r }, y[4] = { t, t, b, b }, x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, scale;
    int i;
    scale = sqrtf(fabsf(m[0] * m[4] - m[1] * m[3]));
    pad = pad * (scale > 0 ? scale : 1) + 2;
    for (i = 0; i < 4; i++) {
        float px = m[0] * x[i] + m[1] * y[i] + m[2], py = m[3] * x[i] + m[4] * y[i] + m[5];
        if (px < x0) x0 = px;
        if (px > x1) x1 = px;
        if (py < y0) y0 = py;
        if (py > y1) y1 = py;
    }
    box[0] = x0 - pad < -1e6f ? -1000000 : (int)floorf(x0 - pad);
    box[1] = y0 - pad < -1e6f ? -1000000 : (int)floorf(y0 - pad);
    box[2] = x1 + pad > 1e6f ? 1000000 : (int)ceilf(x1 + pad);
    box[3] = y1 + pad > 1e6f ? 1000000 : (int)ceilf(y1 + pad);
}

/*
 * What base draws for the GPU, kept. It is mostly the same from frame to frame -- over TikTok's videos four texts with their
 * shadows, two paths with a gradient and an outline: 5.3 ms of base's drawing a frame on the Leap and seven textures put into
 * the driver --, so what is asked for a second time soon (KEPT_AGAIN) is drawn onto a texture of its own, and from then on is
 * one more bitmap of the frame. It is known by all that says how it looks: the call and its arguments, the paint, the
 * shader's colours, the matrix but for the whole pixels it moves by (of the rest of a pixel, the quarter). `whole` is the box
 * it can touch and `cut` what the clip let through as it was drawn -- a view's own bounds cut most of them, and move with
 * it --, both from those whole pixels: it stands for any drawing of the same that shows no more. Under a clip that is not a
 * rectangle nothing is made kept (base cut it there), what is kept is drawn (the stencil cuts it). The longest unused goes
 * first (KEPT_BYTES).
 */
typedef struct kept_patch {
    uint64_t key;                            /* 0: none */
    GLuint tex;
    int whole[4], cut[4];
    long long used;
} kept_patch;
#define KEPT 96
#define KEPT_BYTES ((size_t)16 << 20)
#define KEPT_ONE ((size_t)4 << 20)
#define KEPT_AGAIN 500000
static kept_patch g_kept[KEPT];
static size_t g_kept_bytes;
#define ASKED 64
static struct {
    uint64_t key;
    long long at;
} g_asked[ASKED];                            /* what was asked for lately and is not kept, as it was cut */
static unsigned g_asked_at;
static bool rect_cut(gcan *c, GLuint tex, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, const float *col,
                     const float *ex, float sc);
static bool native_ok(gcan *c);
static void clip_make(gcan *c);
static void round_solid(gcan *c);

static uint64_t mix(uint64_t h, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t w;
    for (; n >= 4; n -= 4, p += 4) {
        memcpy(&w, p, 4);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (w = 0; n; n--) w = w << 8 | *p++;
    h = (h ^ w) * 0x9E3779B97F4A7C15ull;
    return h ^ h >> 32;
}

enum { KEPT_RECT = 1, KEPT_ROUND, KEPT_OVAL, KEPT_PATH, KEPT_TEXT, KEPT_BITMAP };
/* A call's number; 0: it is not kept (it reads what is under it). */
static uint64_t kept_key(gcan *c, int what, const megler_gfx_paint *paint, void *shader, void *typeface, const float *args, int nargs, const void *more, size_t more_n)
{
    static int off = -1;
    const float *m = top(c)->m;
    const float turn[4] = { m[0], m[1], m[3], m[4] };
    const int at[4] = { what, (int)((m[2] - floorf(m[2])) * 4), (int)((m[5] - floorf(m[5])) * 4), (int)more_n };
    megler_gfx_paint p = *paint;
    player_gradient g;
    player_bitmap_shader b;
    bool colours = false;
    uint64_t h = 0xCBF29CE484222325ull;
    if (off < 0) {
        struct stat st;
        off = stat("/accounts/1000/shared/misc/megler/flags/gfx-no-kept", &st) == 0;
    }
    if (off || paint->blend != MEGLER_GFX_BLEND_SRC_OVER || (shader && !(colours = player_shader_gradient(shader, &g)) && !player_shader_bitmap(shader, &b))) return 0;
    p.filter_matrix = NULL;
    h = mix(h, at, sizeof(at));
    h = mix(h, turn, sizeof(turn));
    h = mix(h, &p, sizeof(p));
    if (paint->filter_matrix) h = mix(h, paint->filter_matrix, 20 * sizeof(float));
    h = mix(h, &typeface, sizeof(typeface));
    h = mix(h, args, (size_t)nargs * sizeof(float));
    h = mix(h, more, more_n);
    if (shader && !colours) {
        h = mix(h, &b, sizeof(b));
    } else if (shader) {
        const double ends[4] = { g.a, g.b, g.c, g.d };
        const int kind[2] = { g.kind, g.tile };
        h = mix(h, kind, sizeof(kind));
        h = mix(h, ends, sizeof(ends));
        h = mix(h, g.inv, sizeof(g.inv));
        h = mix(h, g.table, 256 * sizeof(uint32_t));
    }
    return h ? h : 1;
}

/* A box from the whole pixels the matrix moves by, or back (`way` -1, 1). */
static void box_moved(gcan *c, const int *box, int way, int *out)
{
    const int x = (int)floorf(top(c)->m[2]) * way, y = (int)floorf(top(c)->m[5]) * way;
    out[0] = box[0] + x, out[1] = box[1] + y, out[2] = box[2] + x, out[3] = box[3] + y;
}

/* Drawn from what is kept; false: base has to. */
static bool kept_draw(gcan *c, uint64_t key)
{
    static const float white[4] = { 1, 1, 1, 1 };
    int i, box[4];
    if (!key || !native_ok(c)) return false;
    for (i = 0; i < KEPT; i++) {
        kept_patch *k = &g_kept[i];
        if (k->key != key) continue;
        box_moved(c, k->whole, 1, box);
        box_and(box, top(c)->clip);
        if (box[2] > box[0] && box[3] > box[1]) {
            box_moved(c, box, -1, box);
            if (box[0] < k->cut[0] || box[1] < k->cut[1] || box[2] > k->cut[2] || box[3] > k->cut[3]) continue;
            box_moved(c, k->cut, 1, box);
            g_kind = K_BITMAP;
            rect_cut(c, k->tex, (float)box[0], (float)box[1], (float)box[2], (float)box[3], 0, 0, 1, 1, white, NULL, 1);
        }
        k->used = now_us();
        g_said.kept++;
        return true;
    }
    return false;
}

/* Whether the same, cut the same, was asked for a moment ago too: then it is worth keeping. */
static bool kept_again(gcan *c, uint64_t key, const int *cut)
{
    const long long now = now_us();
    int at[4], i;
    if (!key || top(c)->complex) return false;
    box_moved(c, cut, -1, at);
    key = mix(key, at, sizeof(at));
    for (i = 0; i < ASKED; i++) {
        if (g_asked[i].key == key) {
            const bool again = now - g_asked[i].at < KEPT_AGAIN;
            g_asked[i].at = now;
            return again;
        }
    }
    g_asked[g_asked_at % ASKED].key = key;
    g_asked[g_asked_at++ % ASKED].at = now;
    return false;
}

static void kept_drop(kept_patch *k)
{
    p_glDeleteTextures(1, &k->tex);
    g_kept_bytes -= (size_t)(k->cut[2] - k->cut[0]) * (size_t)(k->cut[3] - k->cut[1]) * 4;
    memset(k, 0, sizeof(*k));
}

/* A texture for one more, the longest unused let go for it; 0: none. */
static GLuint kept_new(gcan *c, uint64_t key, const int *whole, const int *cut)
{
    const size_t bytes = (size_t)(cut[2] - cut[0]) * (size_t)(cut[3] - cut[1]) * 4;
    kept_patch *k = NULL;
    int i;
    if (bytes > KEPT_ONE) return 0;
    batch_flush();
    for (;;) {
        kept_patch *oldest = NULL;
        for (i = 0, k = NULL; i < KEPT; i++) {
            if (!g_kept[i].key) k = &g_kept[i];
            else if (!oldest || g_kept[i].used < oldest->used) oldest = &g_kept[i];
        }
        if (k && g_kept_bytes + bytes <= KEPT_BYTES) break;
        if (!oldest) return 0;
        kept_drop(oldest);
        st_forget();
    }
    p_glGenTextures(1, &k->tex);
    st_tex(k->tex);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    k->key = key;
    box_moved(c, whole, -1, k->whole);
    box_moved(c, cut, -1, k->cut);
    k->used = now_us();
    g_kept_bytes += bytes;
    return k->tex;
}

/*
 * What base draws for the GPU, in `box`: onto transparent pixels, then laid over the target by SRC_OVER (`over`); or onto
 * the target's own pixels read back, which it then replaces there (a blend that reads what is under it). The memory
 * holds anything outside a flush (megler.h): this is the GPU's scratch.
 */
static bool patch_begin(gcan *c, const int *box, bool over)
{
    int y;
    if (box[2] <= box[0] || box[3] <= box[1]) return false;
    if (over) {
        for (y = box[1]; y < box[3]; y++) memset(c->px + (size_t)y * (size_t)c->stride + (size_t)box[0] * 4, 0, (size_t)(box[2] - box[0]) * 4);
    } else {
        read_back(c, target_of(c)->fbo, box);
    }
    g_said.base_ms -= (double)now_us() / 1000.0;
    return true;
}

static void patch_end(gcan *c, const int *box, bool over, GLuint kept)
{
    float s[4];
    int w = box[2] - box[0], h = box[3] - box[1], y;
    GLuint tex = kept;
    uint8_t *r;
    g_said.base_ms += (double)now_us() / 1000.0;
    if (!tex) {
        tex = g_patch[g_patch_at];
        g_patch_at = (g_patch_at + 1) % PATCHES;
    }
    /* A texture of its own size, its storage new (glTexImage2D): the driver need not wait for the last drawing from it. */
    if (!(r = rows_buf((size_t)w * (size_t)h * 4))) return;
    for (y = 0; y < h; y++) memcpy(r + (size_t)y * (size_t)w * 4, c->px + (size_t)(box[1] + y) * (size_t)c->stride + (size_t)box[0] * 4, (size_t)w * 4);
    batch_flush();
    st_tex(tex);
    step_begin();
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, r);
    step_end(P_PATCH);
    s[0] = 0;
    s[1] = 0;
    s[2] = (float)w;
    s[3] = (float)h;
    /* (Base cuts it to the clip's box; what is cut off that by a shape is the stencil's.) */
    if (!over) round_solid(c);
    if (top(c)->complex) clip_make(c);
    bind(c, box);
    if (top(c)->complex) st_stencil(1);
    if (top(c)->rounded) st_round(top(c)->rc);
    st_blend(over ? 1 : 0);
    draw_tex_box(c, tex, w, h, s, box, 1.0f, NULL);
    g_said.patched++;
}

/* The blend a paint draws with lays over what is under it as SRC_OVER does (so: drawn onto transparent and laid over). */
/*
 * What a frame of the views draws, call by call, as one number: one that is that of the frame shown last, in the same part of the window, draws what the window has already, and is not shown
 * (w_present). A browser's bars round a page that moves in a window of its own are drawn anew so with each of its frames. vietsman's (pull request 11), who kept the calls themselves. A bitmap is known by
 * its number and version, a shader by one that no other has had; what a drawing takes from elsewhere as it is just then -- a video's newest picture as a texture -- makes the frame one that is shown.
 */
enum { SIG_SAVE = 1, SIG_RESTORE, SIG_MATRIX, SIG_CLIP, SIG_CLIP_PATH, SIG_LAYER, SIG_LAYER_PAINT, SIG_LAYER_BLUR, SIG_COLOR, SIG_RECT, SIG_ROUND, SIG_OVAL, SIG_PATH, SIG_BITMAP, SIG_TEXT, SIG_PAGE, SIG_TEXTURE, SIG_HOLE, SIG_CANVAS };
static uint64_t g_sig, g_sig_shown;
static bool g_sig_vague;
static void sig_begin(void)
{
    g_sig = 0xCBF29CE484222325ull;
    g_sig_vague = false;
}
static void sig_add(const gcan *c, int what, const void *data, size_t n)
{
    if (c != g_window) return;
    g_sig = mix(g_sig, &what, sizeof(what));
    if (data && n) g_sig = mix(g_sig, data, n);
}
static void sig_paint(const gcan *c, const megler_gfx_paint *p, void *shader)
{
    uint64_t number;
    if (c != g_window) return;
    if (p) g_sig = mix(g_sig, p, offsetof(megler_gfx_paint, filter_matrix));
    if (p && p->filter_matrix) g_sig = mix(g_sig, p->filter_matrix, 20 * sizeof(float));
    if (!shader) return;
    number = player_shader_number(shader);
    if (!number) g_sig_vague = true;
    g_sig = mix(g_sig, &number, sizeof(number));
}

static bool over_safe(int blend) { return blend == MEGLER_GFX_BLEND_SRC_OVER; }

/* ---------------------------------------------------------------------------------------- the canvas on the GPU */

static void said_maybe(void)
{
    long long now = now_us();
    if (!g_said_at) g_said_at = now;
    if (now - g_said_at < 10000000) return;
    player_log("gpu: 10 s: %u frames, %.1f ms showing each (%.1f of it the swap; waited for: the frame's drawing %.1f, the window's %.1f); "
               "%u drawn on the GPU in %u draws (%u by programs of the app's own), %u by base laid on "
               "(%u of them read back first, %.1f ms of base's drawing), %u of base's as they were kept (%.1f MB); %u layers (of %.0f thousand pixels each; %u passes in all); %u bitmaps, %u glyphs and %u shapes made textures, %u bitmaps' let go "
               "(%.0f MB of them now)",
               g_said.frames, g_said.frames ? g_said.show_ms / g_said.frames : 0, g_said.frames ? g_said.swap_ms / g_said.frames : 0,
               g_said.frames ? g_said.gpu_ms / g_said.frames : 0, g_said.frames ? g_said.blit_ms / g_said.frames : 0, g_said.native,
               g_said.draws, g_said.programs, g_said.patched, g_said.read_back, g_said.base_ms, g_said.kept, (double)g_kept_bytes / 1048576, g_said.layers, g_said.layers ? g_said.layer_pixels / g_said.layers / 1000 : 0, g_rec_passes, g_said.bitmaps_made, g_said.glyphs_made, g_said.masks_made,
               g_said.bitmaps_gone, (double)g_bitmap_bytes / 1048576);
    if (g_skipped) {
        player_log("gpu: 10 s: %u frames of the views' not shown, for the window had them: in %u a page's place alone was drawn, %u drew what the one before had", g_skipped, g_skipped - g_again, g_again);
        g_skipped = g_again = 0;
    }
    {
        char line[900];
        int i, n = 0;
        line[0] = 0;
        for (i = 0; i < WHYS && g_why[i].what[0] && n < (int)sizeof(line) - 80; i++)
            n += snprintf(line + n, sizeof(line) - (size_t)n, "%s%s %u", i ? ", " : "", g_why[i].what, g_why[i].n);
        if (line[0]) player_log("gpu: what base drew, and why: %s", line);
        memset(g_why, 0, sizeof(g_why));
        if (g_each > 0) {
            n = 0;
            line[0] = 0;
            for (i = 0; i < P_COUNT; i++)
                if (g_step_n[i]) n += snprintf(line + n, sizeof(line) - (size_t)n, "%s%s %u, %.1f ms", n ? "; " : "", k_steps[i], g_step_n[i], g_step_ms[i]);
            player_log("gpu: the GPU's work, step by step, each waited for: %s", line);
            memset(g_step_ms, 0, sizeof(g_step_ms));
            memset(g_step_n, 0, sizeof(g_step_n));
        }
    }
    memset(&g_said, 0, sizeof(g_said));
    g_rec_passes = 0;
    g_said_at = now;
}

/* The canvas to the GPU: its picture a texture, what the memory holds to begin with. */
/*
 * The canvas's memory, once its picture is the GPU's: base draws a part into it now and then, for the GPU to take from there (patch_begin, which clears that part first or
 * reads the GPU's back), so what it holds is nothing anybody needs, and its pages are the phone's again until then. How much: one of the screen's size.
 */
static size_t px_forget(gcan *c)
{
    uint8_t *const from = (uint8_t *)(((uintptr_t)c->px + 4095) & ~(uintptr_t)4095), *const to = (uint8_t *)(((uintptr_t)c->px + (size_t)c->stride * (size_t)c->h) & ~(uintptr_t)4095);
    return to > from && posix_madvise(from, (size_t)(to - from), POSIX_MADV_DISCARD_NP) == 0 ? (size_t)(to - from) : 0;
}

static bool to_gpu(gcan *c)
{
    gpu_canvas *g = (gpu_canvas *)calloc(1, sizeof(*g));
    int all[4] = { 0, 0, c->w, c->h };
    if (!g) return false;
    if (!target_make(&g->pic, c->w, c->h)) {
        free(g);
        return false;
    }
    c->g = g;
    g->st[0].m[0] = g->st[0].m[4] = 1;
    g->st[0].clip[2] = c->w;
    g->st[0].clip[3] = c->h;
    g->st[0].layer = -1;
    upload(c, g->pic.tex, all, 0, 0);
    px_forget(c);
    /* (Base follows the canvas's clips by their boxes: their shapes are the stencil's, base's own parts among what it cuts.) */
    mg_gfx_standin_box_clips(c->soft);
    g_tile_fbo = g->pic.fbo;
    {
        struct stat st;
        g_rec_on = !p_glStartTilingQCOM && stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-inline", &st) != 0;
        g_rec[0].fbo = g->pic.fbo;
        st_forget();
    }
    g_frame_new = true;
    while (g_nclips > 0) free(g_clips[--g_nclips].tri);
    g_clips_made = -1;
    return true;
}

/* Back to base alone (a failure): the picture into the memory, the GPU's let go. */
static void from_gpu(gcan *c)
{
    int all[4] = { 0, 0, c->w, c->h };
    gpu_canvas *g = c->g;
    if (!g) return;
    if (current()) {
        read_back(c, g->pic.fbo, all);
        pool_none(true);
        target_free(&g->pic);
    } else {
        pool_none(false);
    }
    free(g);
    c->g = NULL;
    window_hide();
}

/* The window's own picture, given back while nobody saw it (hidden_give), made again: empty, and the core draws all of the window as it is seen again. */
static bool picture_again(gcan *c)
{
    if (!g_stencil) {
        surface_settle(g_cw, g_ch);
        st_forget();
    }
    g_window_new = true;
    if (!target_make(&c->g->pic, c->w, c->h)) return false;
    g_rec[0].fbo = c->g->pic.fbo;
    st_fbo(c->g->pic.fbo, c->w, c->h);
    p_glDisable(GL_SCISSOR_TEST);
    S.scissor = false;
    p_glClearColor(0, 0, 0, 0);
    p_glClear(GL_COLOR_BUFFER_BIT);
    g_tile_fbo = c->g->pic.fbo;
    g_frame_new = true;
    g_clips_made = -1;
    st_forget();
    return true;
}

static bool gpu_ready(gcan *c)
{
    if (!c->g || c->g->lost) return false;
    if (!current() || (!c->g->pic.fbo && !picture_again(c))) {
        player_log("gpu: the context could not be made current: the window drawn by base again");
        g_failed = true;
        from_gpu(c);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------------------------------- paths in the stencil */

typedef struct tris {
    float *v;                                /* x, y pairs, in OpenGL's coordinates, three a triangle */
    int n, cap;
    float box[4];                            /* their pixels' bounds */
} tris;

static bool tris_add(tris *t, float x, float y)
{
    if (t->n == t->cap) {
        int cap = t->cap * 2 + 192;
        float *v = (float *)realloc(t->v, sizeof(float) * 2 * (size_t)cap);
        if (!v) return false;
        t->v = v;
        t->cap = cap;
    }
    t->v[2 * t->n] = x;
    t->v[2 * t->n + 1] = y;
    t->n++;
    return true;
}

/* A path through the matrix as a fan of each figure, from its first point (stencil-then-cover's: any shape, either rule). */
static bool path_tris(gcan *c, const float *path, int count, tris *t)
{
    const float *m = top(c)->m;
    float fx = 0, fy = 0, px = 0, py = 0, gl0[2], gl1[2], first[2] = { 0, 0 };
    bool open = false;
    int i = 0, k, figure_n = 0;
    memset(t, 0, sizeof(*t));
    t->box[0] = t->box[1] = 1e30f;
    t->box[2] = t->box[3] = -1e30f;
#define MAPX(x, y) (m[0] * (x) + m[1] * (y) + m[2])
#define MAPY(x, y) (m[3] * (x) + m[4] * (y) + m[5])
    /* An edge from the last point to (x, y), in pixels: a triangle with the figure's first point. */
#define EDGE(x, y)                                                                                                     \
    do {                                                                                                               \
        float ex = (x), ey = (y);                                                                                      \
        if (ex < t->box[0]) t->box[0] = ex;                                                                            \
        if (ex > t->box[2]) t->box[2] = ex;                                                                            \
        if (ey < t->box[1]) t->box[1] = ey;                                                                            \
        if (ey > t->box[3]) t->box[3] = ey;                                                                            \
        if (figure_n >= 1) {                                                                                           \
            to_gl(c, px, py, gl0);                                                                                     \
            to_gl(c, ex, ey, gl1);                                                                                     \
            if (!tris_add(t, first[0], first[1]) || !tris_add(t, gl0[0], gl0[1]) || !tris_add(t, gl1[0], gl1[1])) return false; \
        }                                                                                                              \
        px = ex;                                                                                                       \
        py = ey;                                                                                                       \
        figure_n++;                                                                                                    \
    } while (0)
    while (i < count) {
        int verb = (int)path[i++];
        if (verb == MEGLER_GFX_PATH_MOVE && i + 1 < count) {
            fx = MAPX(path[i], path[i + 1]);
            fy = MAPY(path[i], path[i + 1]);
            i += 2;
            px = fx;
            py = fy;
            to_gl(c, fx, fy, first);
            figure_n = 0;
            open = true;
            EDGE(fx, fy);
        } else if (verb == MEGLER_GFX_PATH_LINE && i + 1 < count) {
            EDGE(MAPX(path[i], path[i + 1]), MAPY(path[i], path[i + 1]));
            i += 2;
        } else if (verb == MEGLER_GFX_PATH_QUAD && i + 3 < count) {
            float x0 = px, y0 = py, cx = MAPX(path[i], path[i + 1]), cy = MAPY(path[i], path[i + 1]);
            float x2 = MAPX(path[i + 2], path[i + 3]), y2 = MAPY(path[i + 2], path[i + 3]);
            float len = fabsf(cx - x0) + fabsf(cy - y0) + fabsf(x2 - cx) + fabsf(y2 - cy);
            int n = len < 4 ? 2 : len > 400 ? 32 : (int)sqrtf(len) + 2;
            for (k = 1; k <= n; k++) {
                float u = (float)k / n, a = (1 - u) * (1 - u), b = 2 * u * (1 - u), d = u * u;
                EDGE(a * x0 + b * cx + d * x2, a * y0 + b * cy + d * y2);
            }
            i += 4;
        } else if (verb == MEGLER_GFX_PATH_CUBIC && i + 5 < count) {
            float x0 = px, y0 = py, ax = MAPX(path[i], path[i + 1]), ay = MAPY(path[i], path[i + 1]);
            float bx = MAPX(path[i + 2], path[i + 3]), by = MAPY(path[i + 2], path[i + 3]);
            float x3 = MAPX(path[i + 4], path[i + 5]), y3 = MAPY(path[i + 4], path[i + 5]);
            float len = fabsf(ax - x0) + fabsf(ay - y0) + fabsf(bx - ax) + fabsf(by - ay) + fabsf(x3 - bx) + fabsf(y3 - by);
            int n = len < 4 ? 2 : len > 400 ? 40 : (int)sqrtf(len) + 3;
            for (k = 1; k <= n; k++) {
                float u = (float)k / n, v = 1 - u;
                float a = v * v * v, b = 3 * u * v * v, d = 3 * u * u * v, e = u * u * u;
                EDGE(a * x0 + b * ax + d * bx + e * x3, a * y0 + b * ay + d * by + e * y3);
            }
            i += 6;
        } else if (verb == MEGLER_GFX_PATH_CLOSE) {
            if (open) EDGE(fx, fy);
        } else {
            break;
        }
    }
#undef EDGE
#undef MAPX
#undef MAPY
    return true;
}

/* The stencil of what is drawn into there to be used: a layer's own is made as something in it first asks for one, and holds nothing yet of this layer's. */
static void stencil_ready(gcan *c)
{
    gpooled *p;
    if (!top(c)->target) return;
    p = &g_pool[c->g->layers[top(c)->target - 1].pool];
    if (p->ready) return;
    batch_flush();
    if (!p->stencil) {
        p_glGenRenderbuffers(1, &p->stencil);
        p_glBindRenderbuffer(GL_RENDERBUFFER, p->stencil);
        p_glRenderbufferStorage(GL_RENDERBUFFER, g_stencil_packed ? 0x88F0 /* GL_DEPTH24_STENCIL8_OES */ : GL_STENCIL_INDEX8, p->w, p->h);
        fb_bind(GL_FRAMEBUFFER, p->t.fbo);
        p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, p->stencil);
        if (g_stencil_packed) p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, p->stencil);
        if (g_rec_at < 0) fb_bind(GL_FRAMEBUFFER, g_rec_fbo);
        else fb_bind(GL_FRAMEBUFFER, g_rec[g_rec_at].fbo);
    }
    p->ready = true;
    st_fbo(target_of(c)->fbo, c->w, c->h);
    p_glDisable(GL_SCISSOR_TEST);
    p_glStencilMask(0xFF);
    p_glClearStencil(0x80);
    p_glClear(GL_STENCIL_BUFFER_BIT);
    st_forget();
}

/* The triangles' windings counted in the stencil's low seven bits (colour left alone), within the bound scissor. */
static void stencil_count(const tris *t, int fill)
{
    float uv[2] = { 0, 0 }, col[4] = { 0, 0, 0, 0 };
    p_glEnable(GL_STENCIL_TEST);
    p_glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    p_glStencilFunc(GL_ALWAYS, 0, 0xFF);
    if (fill == MEGLER_GFX_EVEN_ODD) {
        p_glStencilMask(0x01);
        p_glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);
    } else {
        p_glStencilMask(0x7F);
        p_glStencilOpSeparate(GL_FRONT, GL_KEEP, GL_KEEP, GL_INCR_WRAP);
        p_glStencilOpSeparate(GL_BACK, GL_KEEP, GL_KEEP, GL_DECR_WRAP);
    }
    st_prog(g_prog_color);
    direct_attribs(t->v, uv, col, K_COLOR);
    p_glDisableVertexAttribArray(A_UV);
    step_begin();
    p_glDrawArrays(GL_TRIANGLES, 0, t->n);
    step_end(P_STENCIL);
    p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    g_said.draws++;
}

/* A quad over the box of pixels, with the colour program, in `col`. */
static void cover_box(gcan *c, const int *box, const float *col)
{
    float pos[8], uv[8] = { 0 };
    to_gl(c, (float)box[0], (float)box[1], pos);
    to_gl(c, (float)box[2], (float)box[1], pos + 2);
    to_gl(c, (float)box[0], (float)box[3], pos + 4);
    to_gl(c, (float)box[2], (float)box[3], pos + 6);
    st_prog(g_prog_color);
    direct_attribs(pos, uv, col, K_COLOR);
    step_begin();
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    step_end(P_STENCIL);
    g_said.draws++;
}

/* One clip operation into the stencil: its windings counted, then the top bit kept where it lets through, the low bits cleared. */
static void clip_apply(gcan *c, const clipop *o)
{
    float none[4] = { 0, 0, 0, 0 };
    tris t;
    bind(c, o->box);
    st_blend(0);
    memset(&t, 0, sizeof(t));
    t.v = o->tri;
    t.n = o->nverts;
    stencil_count(&t, o->fill);
    p_glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    p_glStencilMask(0xFF);
    if (o->op == MEGLER_GFX_CLIP_INTERSECT) p_glStencilFunc(GL_LESS, 0x80, 0xFF);     /* the top bit and windings: 0x81 and up */
    else p_glStencilFunc(GL_EQUAL, 0x80, 0xFF);                                       /* the top bit and none */
    p_glStencilOp(GL_ZERO, GL_ZERO, GL_REPLACE);
    cover_box(c, o->box, none);
    p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    st_forget();
}

/* The stencil made to hold the clip in force, if it does not: the new operations added, or all of them again. */
static void clip_make(gcan *c)
{
    gstate *s = top(c);
    int i, from;
    if (g_clips_made == s->nclips && g_clips_from == s->from) return;
    batch_flush();
    stencil_ready(c);
    if (g_clips_made < 0 || g_clips_made > s->nclips || g_clips_from != s->from) {
        /* From nothing: the top bit everywhere (everything let through), the windings none. */
        st_fbo(target_of(c)->fbo, c->w, c->h);
        p_glDisable(GL_SCISSOR_TEST);
        p_glStencilMask(0xFF);
        p_glClearStencil(0x80);
        step_begin();
        p_glClear(GL_STENCIL_BUFFER_BIT);
        step_end(P_CLEAR);
        st_forget();
        from = g_clips_from = s->from;
    } else {
        from = g_clips_made;
    }
    for (i = from; i < s->nclips; i++) clip_apply(c, &g_clips[i]);
    g_clips_made = s->nclips;
}

static void clip_add(gcan *c, const float *path, int count, int fill, int op);

/*
 * An upright rectangle with round corners (or none) that the path is, through the matrix: its centre, half its size and its corners' radii, in pixels (gstate.rc).
 * Told by its points: straight lines along the edges of their box, and at each corner a quarter of a circle as a cubic. False for any other path.
 */
static bool round_of(const float *path, int count, const float *m, float *rc)
{
    float l = 1e30f, t = 1e30f, r = -1e30f, b = -1e30f, x = 0, y = 0, radius[2][2] = { { 0, 0 }, { 0, 0 } }, near_;
    int i, pass, lines = 0, curves = 0;
    if (m[1] != 0 || m[3] != 0 || !(m[0] > 0) || !(m[4] > 0) || fabsf(m[0] - m[4]) > 0.001f * m[0] || count < 13 || count > 60 || path[0] != MEGLER_GFX_PATH_MOVE) return false;
    for (pass = 0; pass < 2; pass++) {
        near_ = pass ? 0.002f * ((r - l) + (b - t)) : 0;
        if (pass && (!(r > l) || !(b > t))) return false;
        for (i = 0; i < count;) {
            const int verb = (int)path[i++], need = verb == MEGLER_GFX_PATH_CUBIC ? 6 : verb == MEGLER_GFX_PATH_CLOSE ? 0 : 2;
            const float *p = path + i;
            float nx, ny;
            if (verb == MEGLER_GFX_PATH_QUAD || verb < 0 || verb > 4 || i + need > count || (verb == MEGLER_GFX_PATH_MOVE && i > 1) || (verb == MEGLER_GFX_PATH_CLOSE && i != count)) return false;
            i += need;
            if (!need) continue;
            nx = p[need - 2], ny = p[need - 1];
            if (!pass) {
                if (nx < l) l = nx;
                if (nx > r) r = nx;
                if (ny < t) t = ny;
                if (ny > b) b = ny;
                continue;
            }
            if (verb == MEGLER_GFX_PATH_LINE) {
                /* (Along an edge.) */
                if (!((fabsf(nx - x) <= near_ && (fabsf(nx - l) <= near_ || fabsf(nx - r) <= near_)) || (fabsf(ny - y) <= near_ && (fabsf(ny - t) <= near_ || fabsf(ny - b) <= near_)))) return false;
                lines++;
            } else if (verb == MEGLER_GFX_PATH_CUBIC && (fabsf(nx - x) > near_ || fabsf(ny - y) > near_)) {
                /* (From one edge to the next: the corner is where the two meet.) */
                const bool from_side = fabsf(x - l) <= near_ || fabsf(x - r) <= near_, to_flat = fabsf(ny - t) <= near_ || fabsf(ny - b) <= near_;
                const bool side_first = from_side && to_flat && !((fabsf(y - t) <= near_ || fabsf(y - b) <= near_) && (fabsf(nx - l) <= near_ || fabsf(nx - r) <= near_) && fabsf(p[0] - x) > near_);
                const float cx = side_first ? x : nx, cy = side_first ? ny : y, rx = fabsf(side_first ? nx - cx : x - cx), ry = fabsf(side_first ? y - cy : ny - cy);
                const int right = fabsf(cx - r) <= near_, low = fabsf(cy - b) <= near_;
                if ((!right && fabsf(cx - l) > near_) || (!low && fabsf(cy - t) > near_)) return false;
                if (fabsf(rx - ry) > 0.05f * (rx + ry) + near_) return false;
                if (fabsf(p[0] - (x + (cx - x) * 0.5523f)) > 0.03f * rx + near_ || fabsf(p[1] - (y + (cy - y) * 0.5523f)) > 0.03f * ry + near_ ||
                    fabsf(p[2] - (nx + (cx - nx) * 0.5523f)) > 0.03f * rx + near_ || fabsf(p[3] - (ny + (cy - ny) * 0.5523f)) > 0.03f * ry + near_) return false;
                if (radius[right][low] > 0) return false;
                radius[right][low] = (rx + ry) / 2;
                curves++;
            }
            x = nx, y = ny;
        }
    }
    if (curves > 4 || lines > 5 || (!curves && lines < 3)) return false;
    rc[0] = m[0] * (l + r) / 2 + m[2], rc[1] = m[4] * (t + b) / 2 + m[5], rc[2] = m[0] * (r - l) / 2, rc[3] = m[4] * (b - t) / 2;
    rc[4] = m[0] * radius[1][1], rc[5] = m[0] * radius[1][0], rc[6] = m[0] * radius[0][1], rc[7] = m[0] * radius[0][0];
    return true;
}

/* The state's clip with round corners as the stencil's, for what the programs' own does not do: a drawing that is not laid over what is there. */
static void round_solid(gcan *c)
{
    gstate *s = top(c);
    const float *q = s->rc, l = q[0] - q[2], t = q[1] - q[3], r = q[0] + q[2], b = q[1] + q[3], keep[6] = { s->m[0], s->m[1], s->m[2], s->m[3], s->m[4], s->m[5] };
    static const float same[6] = { 1, 0, 0, 0, 1, 0 };
    const float k = 0.4477153f, br = q[4], tr = q[5], bl = q[6], tl = q[7];
    const float path[] = { MEGLER_GFX_PATH_MOVE, l + tl, t, MEGLER_GFX_PATH_LINE, r - tr, t, MEGLER_GFX_PATH_CUBIC, r - tr * k, t, r, t + tr * k, r, t + tr,
                           MEGLER_GFX_PATH_LINE, r, b - br, MEGLER_GFX_PATH_CUBIC, r, b - br * k, r - br * k, b, r - br, b, MEGLER_GFX_PATH_LINE, l + bl, b,
                           MEGLER_GFX_PATH_CUBIC, l + bl * k, b, l, b - bl * k, l, b - bl, MEGLER_GFX_PATH_LINE, l, t + tl, MEGLER_GFX_PATH_CUBIC, l, t + tl * k, l + tl * k, t, l + tl, t,
                           MEGLER_GFX_PATH_CLOSE };
    if (!s->rounded) return;
    s->rounded = false;
    memcpy(s->m, same, sizeof(same));
    clip_add(c, path, (int)(sizeof(path) / sizeof(path[0])), MEGLER_GFX_WINDING, MEGLER_GFX_CLIP_INTERSECT);
    memcpy(s->m, keep, sizeof(keep));
}

/* A clip by an upright rectangle with round corners or none kept as the state's own, for the programs; false: the stencil's to do. */
static bool round_clip(gcan *c, const float *path, int count)
{
    gstate *s = top(c);
    float rc[8];
    if (!g_round_ok || !round_of(path, count, s->m, rc)) return false;
    if (rc[4] + rc[5] + rc[6] + rc[7] < 0.5f) {
        int box[4];
        box[0] = (int)ceilf(rc[0] - rc[2] - 0.5f), box[1] = (int)ceilf(rc[1] - rc[3] - 0.5f), box[2] = (int)ceilf(rc[0] + rc[2] - 0.5f), box[3] = (int)ceilf(rc[1] + rc[3] - 0.5f);
        box_and(s->clip, box);
        if (s->clip[2] < s->clip[0]) s->clip[2] = s->clip[0];
        if (s->clip[3] < s->clip[1]) s->clip[3] = s->clip[1];
        return true;
    }
    if (s->rounded && !memcmp(s->rc, rc, sizeof(rc))) return true;
    /* (One within another: the inner one, whose edge is seen, is the programs'.) */
    if (s->rounded) round_solid(c);
    s->rounded = true;
    memcpy(s->rc, rc, sizeof(rc));
    return true;
}

/* A clip operation of the canvas's: its triangles kept, the state's clip more than a rectangle from now on. */
static void clip_add(gcan *c, const float *path, int count, int fill, int op)
{
    gstate *s = top(c);
    tris t;
    clipop *o;
    /* (The flag gfx-gpu-nostencil, to measure: a clip more than a rectangle taken for its box.) */
    {
        static int no = -1;
        if (no < 0) {
            struct stat st;
            no = stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-nostencil", &st) == 0;
        }
        if (no) return;
    }
    if (!path_tris(c, path, count, &t)) {
        free(t.v);
        return;
    }
    if (g_nclips >= g_clips_cap) {
        int cap = g_clips_cap * 2 + 16;
        clipop *grown = (clipop *)realloc(g_clips, sizeof(clipop) * (size_t)cap);
        if (!grown) {
            free(t.v);
            return;
        }
        g_clips = grown;
        g_clips_cap = cap;
    }
    /* (Those past the state's: a restore's leftovers, gone.) */
    while (g_nclips > s->nclips) free(g_clips[--g_nclips].tri);
    if (g_clips_made > g_nclips) g_clips_made = -1;
    o = &g_clips[g_nclips++];
    o->tri = t.v;
    o->nverts = t.n;
    o->fill = fill;
    o->op = op;
    memcpy(o->box, s->clip, sizeof(o->box));
    s->nclips = g_nclips;
    s->complex = true;
}

/* A path filled with a colour on the GPU (stencil, then cover), through the clip. */
static bool path_native(gcan *c, const float *path, int count, int fill, const megler_gfx_paint *paint)
{
    gstate *s = top(c);
    tris t;
    int box[4];
    float col[4];
    if (!path_tris(c, path, count, &t)) {
        free(t.v);
        return false;
    }
    if (t.n < 3) {
        free(t.v);
        return true;
    }
    box[0] = (int)floorf(t.box[0]) - 1;
    box[1] = (int)floorf(t.box[1]) - 1;
    box[2] = (int)ceilf(t.box[2]) + 1;
    box[3] = (int)ceilf(t.box[3]) + 1;
    box_and(box, s->clip);
    if (box[2] <= box[0] || box[3] <= box[1]) {
        free(t.v);
        return true;
    }
    if (s->complex) clip_make(c);
    stencil_ready(c);
    bind(c, box);
    if (s->rounded) st_round(s->rc);
    st_blend(0);
    stencil_count(&t, fill);
    premul(paint->color, col);
    p_glStencilMask(0x7F);
    if (s->complex) {
        /* Inside the clip (the top bit) with windings: drawn; the windings cleared either way. */
        p_glStencilFunc(GL_LESS, 0x80, 0xFF);
        p_glStencilOp(GL_ZERO, GL_ZERO, GL_ZERO);
    } else {
        p_glStencilFunc(GL_NOTEQUAL, 0, 0x7F);
        p_glStencilOp(GL_KEEP, GL_ZERO, GL_ZERO);
    }
    st_blend(1);
    cover_box(c, box, col);
    st_forget();
    free(t.v);
    g_said.native++;
    return true;
}

/* ------------------------------------------------------------------------------------------- native, batched */

/*
 * Room in the batch for `n` vertices of a drawing into the canvas's current target through its clip (the stencil's, if
 * it is more than a rectangle), with that program, texture and blending: the batch flushed first if any of it differs.
 */
static float *room_box(gcan *c, GLuint prog, GLuint tex, int blend, int n, bool scissored)
{
    gstate *s = top(c);
    GLuint fbo = target_of(c)->fbo;
    int stencil = s->complex ? 1 : 0, whole[4] = { 0, 0, c->w, c->h };
    const int *box = scissored || stencil ? s->clip : whole;
    if (stencil) clip_make(c);
    /* (No texture asked: the batch's own stays, a colour or a glyph needing none.) */
    if (!tex && g_bn && K.prog != g_prog_video) tex = K.tex;
    if (g_bn && (K.fbo != fbo || K.prog != prog || K.tex != tex || K.blend != blend || K.stencil != stencil || memcmp(K.box, box, sizeof(K.box)) ||
                 K.rounded != s->rounded || (s->rounded && memcmp(K.rc, s->rc, sizeof(K.rc)))))
        batch_flush();
    K.fbo = fbo;
    K.prog = prog;
    K.tex = tex;
    K.blend = blend;
    K.stencil = stencil;
    K.w = c->w;
    K.h = c->h;
    memcpy(K.box, box, sizeof(K.box));
    K.rounded = s->rounded;
    if (s->rounded) memcpy(K.rc, s->rc, sizeof(K.rc));
    if (g_bn + n > g_bcap) {
        int cap = (g_bn + n) * 2 + 1024;
        float *v = (float *)realloc(g_bv, sizeof(float) * VF * (size_t)cap);
        if (!v) return NULL;
        g_bv = v;
        g_bcap = cap;
    }
    g_bn += n;
    return g_bv + (size_t)(g_bn - n) * VF;
}

/* Room for a drawing that the scissor cuts to the clip (a turned one). */
static float *room(gcan *c, GLuint prog, GLuint tex, int blend, int n) { return room_box(c, prog, tex, blend, n, true); }

/*
 * An unturned rectangle of pixels [x0, x1) x [y0, y1) with its uv, cut to the clip's rectangle here (its uv with it), into
 * the batch with the scissor the whole canvas: false when nothing of it is left. The kind is g_kind's.
 */
static bool rect_cut(gcan *c, GLuint tex, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, const float *col,
                     const float *ex, float sc)
{
    gstate *s = top(c);
    float pos[8], uv[8], *v, cx0 = (float)s->clip[0], cy0 = (float)s->clip[1], cx1 = (float)s->clip[2], cy1 = (float)s->clip[3];
    if (x1 < x0) {
        float t = x0;
        x0 = x1, x1 = t, t = u0, u0 = u1, u1 = t;
    }
    if (y1 < y0) {
        float t = y0;
        y0 = y1, y1 = t, t = v0, v0 = v1, v1 = t;
    }
    if (x1 <= cx0 || x0 >= cx1 || y1 <= cy0 || y0 >= cy1 || x1 <= x0 || y1 <= y0) return false;
    if (x0 < cx0) u0 += (u1 - u0) * (cx0 - x0) / (x1 - x0), x0 = cx0;
    if (x1 > cx1) u1 -= (u1 - u0) * (x1 - cx1) / (x1 - x0), x1 = cx1;
    if (y0 < cy0) v0 += (v1 - v0) * (cy0 - y0) / (y1 - y0), y0 = cy0;
    if (y1 > cy1) v1 -= (v1 - v0) * (y1 - cy1) / (y1 - y0), y1 = cy1;
    {
        GLuint prog = g_kind == K_BITMAP ? g_prog_tex : g_kind == K_BITMAP_BGRA ? g_prog_tex_bgra : g_kind == K_TINTED ? g_prog_tint : g_kind == K_GLYPH ? g_prog_mask : g_kind == K_ROUND ? g_prog_round : g_kind == K_RING ? g_prog_ring : g_kind == K_RADIAL ? g_prog_radial : g_kind == K_VIDEO ? g_prog_video : g_prog_color;
        if (!(v = room_box(c, prog, tex, g_mix, 6, false))) return false;
    }
    to_gl(c, x0, y0, pos);
    to_gl(c, x1, y0, pos + 2);
    to_gl(c, x0, y1, pos + 4);
    to_gl(c, x1, y1, pos + 6);
    uv[0] = u0, uv[1] = v0, uv[2] = u1, uv[3] = v0, uv[4] = u0, uv[5] = v1, uv[6] = u1, uv[7] = v1;
    quad_vtx(v, pos, uv, col, ex, sc);
    return true;
}

/* A shape's paint the GPU draws: filled, a colour, SRC_OVER, no filter, no shadow. */
static bool plain_fill(const megler_gfx_paint *p, void *shader)
{
    return !shader && p->style == MEGLER_GFX_FILL && p->blend == MEGLER_GFX_BLEND_SRC_OVER && p->filter_mode < 0 && !p->filter_matrix && p->shadow_radius <= 0;
}

/* The same but for its style: a line's too, smooth. */
static bool plain_smooth(const megler_gfx_paint *p, void *shader)
{
    return !shader && (p->flags & MEGLER_GFX_ANTI_ALIAS) && p->blend == MEGLER_GFX_BLEND_SRC_OVER && p->filter_mode < 0 && !p->filter_matrix && p->shadow_radius <= 0;
}
static bool path_mask(gcan *c, const float *path, int count, int fill, const megler_gfx_paint *paint);
static bool round_blended(gcan *c, float l, float t, float r, float b, float rx, float ry, const megler_gfx_paint *paint, void *shader);
static bool path_blended(gcan *c, const float *path, int count, int fill, const megler_gfx_paint *paint, void *shader);
static bool pattern_native(gcan *c, float l, float t, float r, float b, const float *rc, const megler_gfx_paint *p, void *shader);
static bool round_shape(gcan *c, float l, float t, float r, float b, float rx, float ry, float *rc);

/* Why a call is base's: the first reason that holds. */
static const char *reason(gcan *c, const megler_gfx_paint *p, void *shader, const char *what, char *buf, size_t cap)
{
    const char *r;
    (void)c;
    if (shader) r = "shader";
    else if (p && p->shadow_radius > 0) r = "shadow";
    else if (p && p->style != MEGLER_GFX_FILL) r = "stroke";
    else if (p && p->blend != MEGLER_GFX_BLEND_SRC_OVER) r = "blend";
    else if (p && (p->filter_mode >= 0 || p->filter_matrix)) r = "filter";
    else r = "other";
    snprintf(buf, cap, "%s:%s", what, r);
    return buf;
}

static float stroke_pad(const megler_gfx_paint *p)
{
    float pad = p->style != MEGLER_GFX_FILL ? (p->stroke_width > 0 ? p->stroke_width : 1) * (p->join == MEGLER_GFX_JOIN_MITER ? p->miter_limit : 1) : 0;
    if (p->shadow_radius > 0) pad += p->shadow_radius * 3 + fabsf(p->shadow_dx) + fabsf(p->shadow_dy);
    return pad + 1;
}

/* base draws it for the GPU, in the box (l, t, r, b) can touch; kept as `key` where that is not 0 and it comes again. */
#define BASE_DRAWS(l, t, r, b, pad, blend, key, call)                                                                  \
    do {                                                                                                               \
        int whole_[4], box_[4];                                                                                        \
        bool over_ = over_safe(blend);                                                                                 \
        box_whole(c, (l), (t), (r), (b), (pad), whole_);                                                               \
        memcpy(box_, whole_, sizeof(box_));                                                                            \
        box_and(box_, top(c)->clip);                                                                                   \
        if (patch_begin(c, box_, over_)) {                                                                             \
            call;                                                                                                      \
            patch_end(c, box_, over_, kept_again(c, (key), box_) ? kept_new(c, (key), whole_, box_) : 0);              \
        }                                                                                                              \
    } while (0)

/* A filled rectangle, in a colour (premultiplied), through the matrix; unturned, on the stand-in's own pixels. */
static void rect_native(gcan *c, float l, float t, float r, float b, const float *col)
{
    gstate *s = top(c);
    float pos[8], uv[8] = { 0 }, *v;
    g_kind = K_COLOR;
    g_said.native++;
    if (s->m[1] == 0 && s->m[3] == 0) {
        float x0 = s->m[0] * l + s->m[2], x1 = s->m[0] * r + s->m[2], y0 = s->m[4] * t + s->m[5], y1 = s->m[4] * b + s->m[5];
        float bx0 = ceilf((x0 < x1 ? x0 : x1) - 0.5f), bx1 = ceilf((x0 < x1 ? x1 : x0) - 0.5f);
        float by0 = ceilf((y0 < y1 ? y0 : y1) - 0.5f), by1 = ceilf((y0 < y1 ? y1 : y0) - 0.5f);
        rect_cut(c, 0, bx0, by0, bx1, by1, 0, 0, 0, 0, col, NULL, 1);
        return;
    }
    if (!(v = room(c, g_prog_color, 0, 1, 6))) return;
    quad_mapped(c, s->m, l, t, r, b, pos);
    quad_vtx(v, pos, uv, col, NULL, 1);
}

/*
 * A shape with smooth edges in a colour by another blend mode than SRC_OVER, where OpenGL's blending of the colour made so much fainter at an edge is that mode laid on in part: what is under
 * it stays as it is, or by so much less as the colour covers. A hole with round corners (CLEAR), what is outside a circle taken off a layer (DST_IN, DST_OUT): base drew them over the pixels
 * read back. The blending (st_blend) and the paint to draw with; 0: not such a one.
 */
static int soft_mix(const megler_gfx_paint *p, void *shader, megler_gfx_paint *as)
{
    const uint32_t a = p->color >> 24;
    int mode = p->blend;
    if (shader || p->filter_mode >= 0 || p->filter_matrix || p->shadow_radius > 0) return 0;
    *as = *p;
    if (mode == MEGLER_GFX_BLEND_CLEAR || (mode == MEGLER_GFX_BLEND_SRC && a == 0)) mode = MEGLER_GFX_BLEND_DST_OUT, as->color = 0xFF000000u;
    else if (mode == MEGLER_GFX_BLEND_DST_IN) mode = MEGLER_GFX_BLEND_DST_OUT, as->color = (255 - a) << 24;
    else if (a == 255 && mode == MEGLER_GFX_BLEND_SRC) mode = MEGLER_GFX_BLEND_SRC_OVER;
    else if (a == 255 && mode == MEGLER_GFX_BLEND_SRC_IN) mode = MEGLER_GFX_BLEND_SRC_ATOP;
    else if (a == 255 && mode == MEGLER_GFX_BLEND_SRC_OUT) mode = MEGLER_GFX_BLEND_XOR;
    else if (a == 255 && mode == MEGLER_GFX_BLEND_DST_ATOP) mode = MEGLER_GFX_BLEND_DST_OVER;
    as->blend = MEGLER_GFX_BLEND_SRC_OVER;
    switch (mode) {
    case MEGLER_GFX_BLEND_SRC_OVER: return 1;
    case MEGLER_GFX_BLEND_DST_OUT:
    case MEGLER_GFX_BLEND_DST_OVER:
    case MEGLER_GFX_BLEND_SRC_ATOP:
    case MEGLER_GFX_BLEND_XOR:
    case MEGLER_GFX_BLEND_SCREEN: return 2 + mode;
    default: return 0;
    }
}

/* A round rectangle (an oval: radii of half its size) filled with a colour, its edges smoothed. */
static void round_native(gcan *c, float l, float t, float r, float b, float rx, float ry, const megler_gfx_paint *paint)
{
    gstate *s = top(c);
    float col[4], pos[8], uv[8], ex[4], hw = (r - l) / 2, hh = (b - t) / 2, scale = sqrtf(fabsf(s->m[0] * s->m[4] - s->m[1] * s->m[3]));
    float px = scale > 0 ? 1.0f / scale : 1.0f, *v;
    /* (A pixel more each way, for the smoothing: the uv the shape's own units, from its centre.) */
    float el = l - px, er = r + px, et = t - px, eb = b + px;
    premul(paint->color, col);
    if (rx > hw) rx = hw;
    if (ry > hh) ry = hh;
    if (rx < 0.01f) rx = 0.01f;
    if (ry < 0.01f) ry = 0.01f;
    quad_mapped(c, s->m, el, et, er, eb, pos);
    uv[0] = el - (l + hw), uv[1] = et - (t + hh), uv[2] = er - (l + hw), uv[3] = et - (t + hh);
    uv[4] = el - (l + hw), uv[5] = eb - (t + hh), uv[6] = er - (l + hw), uv[7] = eb - (t + hh);
    ex[0] = hw, ex[1] = hh, ex[2] = rx, ex[3] = ry;
    g_kind = K_ROUND;
    g_said.native++;
    if (s->m[1] == 0 && s->m[3] == 0) {
        rect_cut(c, 0, s->m[0] * el + s->m[2], s->m[4] * et + s->m[5], s->m[0] * er + s->m[2], s->m[4] * eb + s->m[5], uv[0], uv[1], uv[2], uv[5], col, ex,
                 scale > 0 ? scale : 1);
        return;
    }
    if (!(v = room(c, g_prog_round, 0, g_mix, 6))) return;
    quad_vtx(v, pos, uv, col, ex, scale > 0 ? scale : 1);
}

/*
 * The outline of a round rectangle whose corners are quarters of a circle, or of a circle, in a colour: by its distance from the line's middle, on the four
 * strips it lies in where there is something to be left out between them (a card's outline over the screen: nearly all of its box). False: not such a one.
 */
static bool ring_native(gcan *c, float l, float t, float r, float b, float rx, float ry, const megler_gfx_paint *paint)
{
    gstate *s = top(c);
    const float *m = s->m, hw = (r - l) / 2, hh = (b - t) / 2, scale = sqrtf(fabsf(m[0] * m[4] - m[1] * m[3])), wide = sqrtf(m[0] * m[0] + m[3] * m[3]);
    float col[4], ex[4], half, out, in, px, box[4][4];
    int i, k, n = 1;
    if (rx > hw) rx = hw;
    if (ry > hh) ry = hh;
    if (!(scale > 1e-6f) || fabsf(wide - scale) > 0.001f * scale || fabsf(rx - ry) > 0.02f * (rx + ry) || !(rx * scale > 0.5f)) return false;
    px = 1.0f / scale;
    half = paint->stroke_width > 0 ? paint->stroke_width / 2 : px / 2;
    premul(paint->color, col);
    if (half * scale < 0.5f) {
        /* (Less than a pixel wide: a pixel's line, so much fainter.) */
        for (i = 0; i < 4; i++) col[i] *= half * scale * 2;
        half = px / 2;
    }
    out = half + px;
    in = (rx > out ? rx : out) + px;
    ex[0] = hw, ex[1] = hh, ex[2] = rx, ex[3] = half;
    box[0][0] = -hw - out, box[0][1] = -hh - out, box[0][2] = hw + out, box[0][3] = hh + out;
    if ((hw - in) * scale > 6 && (hh - out - px) * scale > 6 && (hh - in) * scale > 2) {
        const float top_ = -(hh - in), side = hw - out - px;
        n = 4;
        box[1][0] = box[0][0], box[1][1] = -top_, box[1][2] = box[0][2], box[1][3] = box[0][3];
        box[2][0] = box[0][0], box[2][1] = top_, box[2][2] = -side, box[2][3] = -top_;
        box[3][0] = side, box[3][1] = top_, box[3][2] = box[0][2], box[3][3] = -top_;
        box[0][3] = top_;
    }
    g_kind = K_RING;
    g_said.native++;
    for (i = 0; i < n; i++) {
        const float *q = box[i], x0 = l + hw + q[0], y0 = t + hh + q[1], x1 = l + hw + q[2], y1 = t + hh + q[3];
        if (m[1] == 0 && m[3] == 0) {
            rect_cut(c, 0, m[0] * x0 + m[2], m[4] * y0 + m[5], m[0] * x1 + m[2], m[4] * y1 + m[5], q[0], q[1], q[2], q[3], col, ex, scale);
        } else {
            float pos[8], uv[8], *v = room(c, g_prog_ring, 0, g_mix, 6);
            if (!v) return true;
            quad_mapped(c, m, x0, y0, x1, y1, pos);
            for (k = 0; k < 4; k++) uv[2 * k] = q[k & 1 ? 2 : 0], uv[2 * k + 1] = q[k & 2 ? 3 : 1];
            quad_vtx(v, pos, uv, col, ex, scale);
        }
    }
    return true;
}

/*
 * Gradients (shaders.c's) on the GPU: a rectangle filled with a linear or a radial one that clamps, its table a texture
 * of 256 x 1 kept by the gradient's serial. A linear one's t is the same function of the canvas's x and y everywhere (the
 * matrices are affine), so the vertices carry it and the bitmaps' program draws it; a radial one's point from its centre
 * likewise, and its program takes the length. TikTok Lite's shades over its videos, 720x216 and 720x840 every frame and a
 * full-screen one in some, were base's then uploaded: 5 to 30 ms of the render thread's each frame.
 */
#define GRADS 32
static struct {
    unsigned serial;
    GLuint tex;
    long long used;
} g_grads[GRADS];

static GLuint grad_tex(const player_gradient *pg)
{
    int i, slot = 0;
    for (i = 0; i < GRADS; i++)
        if (g_grads[i].tex && g_grads[i].serial == pg->serial) {
            g_grads[i].used = now_us();
            return g_grads[i].tex;
        }
    for (i = 0; i < GRADS; i++) {
        if (!g_grads[i].tex) {
            slot = i;
            break;
        }
        if (g_grads[i].used < g_grads[slot].used) slot = i;
    }
    batch_flush();
    st_forget();
    if (!g_grads[slot].tex) {
        p_glGenTextures(1, &g_grads[slot].tex);
        p_glBindTexture(GL_TEXTURE_2D, g_grads[slot].tex);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    } else {
        p_glBindTexture(GL_TEXTURE_2D, g_grads[slot].tex);
    }
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, pg->table);
    st_forget();
    g_grads[slot].serial = pg->serial;
    g_grads[slot].used = now_us();
    return g_grads[slot].tex;
}

/* The rectangle through the matrix: its corners' own where that turns it. */
static void rect_mapped(const float *m, float l, float t, float r, float b, float *out)
{
    const float x[4] = { l, r, l, r }, y[4] = { t, t, b, b };
    int i;
    out[0] = out[1] = 1e6f;
    out[2] = out[3] = -1e6f;
    for (i = 0; i < 4; i++) {
        const float px = m[0] * x[i] + m[1] * y[i] + m[2], py = m[3] * x[i] + m[4] * y[i] + m[5];
        out[0] = fminf(out[0], px), out[1] = fminf(out[1], py), out[2] = fmaxf(out[2], px), out[3] = fmaxf(out[3], py);
    }
    out[0] = fmaxf(out[0], -1e6f), out[1] = fmaxf(out[1], -1e6f), out[2] = fminf(out[2], 1e6f), out[3] = fminf(out[3], 1e6f);
}

/* The pixels a rectangle to draw in is: each edge at ceil(x - 0.5), as the stand-in has it (pixel_box). */
static void box_exact(const float *m, float l, float t, float r, float b, int *box)
{
    float f[4];
    int i;
    rect_mapped(m, l, t, r, b, f);
    for (i = 0; i < 4; i++) box[i] = (int)ceilf(f[i] - 0.5f);
}

/* The pixels a shape within it touches, no more: a layer's box is cut to that, and what is blurred begins at it. */
static void box_touched(const float *m, float l, float t, float r, float b, int *box)
{
    float f[4];
    rect_mapped(m, l, t, r, b, f);
    box[0] = (int)floorf(f[0] + 0.004f);
    box[1] = (int)floorf(f[1] + 0.004f);
    box[2] = (int)ceilf(f[2] - 0.004f);
    box[3] = (int)ceilf(f[3] - 0.004f);
}

/* A gradient the GPU has a program for: ours, linear or radial, clamped. */
static bool grad_ours(void *shader, player_gradient *pg)
{
    if (!shader || !player_shader_gradient(shader, pg)) return false;
    if (pg->tile != MEGLER_GFX_TILE_CLAMP) return false;
    if (pg->kind == PLAYER_GRADIENT_LINEAR) {
        if (!((pg->c - pg->a) * (pg->c - pg->a) + (pg->d - pg->b) * (pg->d - pg->b) > 0)) return false;
    } else if (pg->kind != PLAYER_GRADIENT_RADIAL || !(pg->c > 0)) {
        return false;
    }
    return true;
}

/* A paint that fills with it and does nothing else: SRC_OVER, no filter, no shadow. */
static bool grad_fill(const megler_gfx_paint *p, void *shader, player_gradient *pg)
{
    return grad_ours(shader, pg) && p->style == MEGLER_GFX_FILL && p->blend == MEGLER_GFX_BLEND_SRC_OVER && p->filter_mode < 0 && !p->filter_matrix && p->shadow_radius <= 0;
}

/* The gradient's uv at a point of the drawing's coordinates. */
static void grad_uv(const player_gradient *pg, double x, double y, float *uv)
{
    double u = pg->inv[0] * x + pg->inv[1] * y + pg->inv[2], v = pg->inv[3] * x + pg->inv[4] * y + pg->inv[5];
    if (pg->kind == PLAYER_GRADIENT_LINEAR) {
        double dx = pg->c - pg->a, dy = pg->d - pg->b, t = ((u - pg->a) * dx + (v - pg->b) * dy) / (dx * dx + dy * dy);
        /* (Clamped well past the ends, for the floats: the texture clamps the rest.) */
        if (t < -4) t = -4;
        if (t > 5) t = 5;
        uv[0] = (float)(t * (255.0 / 256.0) + 0.5 / 256.0);
        uv[1] = 0.5f;
    } else {
        uv[0] = (float)((u - pg->a) / pg->c);
        uv[1] = (float)((v - pg->b) / pg->c);
    }
}

static bool grad_native(gcan *c, float l, float t, float r, float b, const megler_gfx_paint *paint, const player_gradient *pg)
{
    gstate *s = top(c);
    const float *m = s->m;
    float pos[8], uv[8], col[4], *v;
    double det = (double)m[0] * m[4] - (double)m[1] * m[3];
    GLuint tex;
    int i;
    if (!(fabs(det) > 1e-30)) return true;
    if (!(tex = grad_tex(pg))) return false;
    col[0] = col[1] = col[2] = 1;
    col[3] = (float)((paint->color >> 24) & 255) / 255.0f;
    g_kind = pg->kind == PLAYER_GRADIENT_RADIAL ? K_RADIAL : K_BITMAP;
    g_said.native++;
    if (m[1] == 0 && m[3] == 0) {
        /* (Unturned: on the pixels base would fill, each corner's uv at the drawing's point there.) */
        float x0 = m[0] * l + m[2], x1 = m[0] * r + m[2], y0 = m[4] * t + m[5], y1 = m[4] * b + m[5];
        float bx[2] = { ceilf((x0 < x1 ? x0 : x1) - 0.5f), ceilf((x0 < x1 ? x1 : x0) - 0.5f) };
        float by[2] = { ceilf((y0 < y1 ? y0 : y1) - 0.5f), ceilf((y0 < y1 ? y1 : y0) - 0.5f) };
        if (bx[1] <= bx[0] || by[1] <= by[0]) return true;
        for (i = 0; i < 4; i++) {
            float X = bx[i & 1], Y = by[i >> 1];
            to_gl(c, X, Y, pos + 2 * i);
            grad_uv(pg, (X - m[2]) / m[0], (Y - m[5]) / m[4], uv + 2 * i);
        }
    } else {
        float x[4] = { l, r, l, r }, y[4] = { t, t, b, b };
        quad_mapped(c, m, l, t, r, b, pos);
        for (i = 0; i < 4; i++) grad_uv(pg, x[i], y[i], uv + 2 * i);
    }
    if (!(v = room(c, g_kind == K_RADIAL ? g_prog_radial : g_prog_tex, tex, 1, 6))) return false;
    quad_vtx(v, pos, uv, col, NULL, 1);
    return true;
}

/*
 * A rectangle filled with a colour or a gradient by one of the blend modes OpenGL has (blend_funcs), alone: the edge of a list that fades (a gradient put on a layer by DST_OUT or
 * DST_IN), a hole cut out (CLEAR). base drew them, over the pixels read back from the GPU first, a wait for all it was given: 150 in ten seconds of Reddit's feed. False: not such a one.
 */
static bool rect_blended(gcan *c, float l, float t, float r, float b, const megler_gfx_paint *p, void *shader)
{
    static const float none[8] = { 0 };
    gstate *s = top(c);
    const float *m = s->m;
    player_gradient pg;
    GLenum bs, bd;
    float pos[8], uv[8], col[4] = { 1, 1, 1, 1 };
    GLuint tex = 0;
    int box[4], i;
    if (p->style != MEGLER_GFX_FILL || p->blend == MEGLER_GFX_BLEND_SRC_OVER || p->filter_mode >= 0 || p->filter_matrix || p->shadow_radius > 0 || m[1] != 0 || m[3] != 0 ||
        !(m[0] != 0 && m[4] != 0) || !blend_funcs(p->blend, &bs, &bd) || (shader && !grad_ours(shader, &pg)))
        return false;
    box_exact(m, l, t, r, b, box);
    for (i = 0; i < 4; i++) {
        const float X = (float)box[i & 1 ? 2 : 0], Y = (float)box[i & 2 ? 3 : 1];
        to_gl(c, X, Y, pos + 2 * i);
        if (shader) grad_uv(&pg, (X - m[2]) / m[0], (Y - m[5]) / m[4], uv + 2 * i);
    }
    box_and(box, s->clip);
    if (box[2] <= box[0] || box[3] <= box[1]) return true;
    if (shader && !(tex = grad_tex(&pg))) return false;
    /* (A clip's soft corners would be a colour laid on in part, which only SRC_OVER takes for that: the stencil's, then.) */
    round_solid(c);
    if (s->complex) clip_make(c);
    bind(c, box);
    if (s->complex) st_stencil(1);
    st_blend(2 + p->blend);
    if (shader) {
        col[3] = (float)((p->color >> 24) & 255) / 255.0f;
        st_prog(pg.kind == PLAYER_GRADIENT_RADIAL ? g_prog_radial : g_prog_tex);
        st_tex(tex);
    } else {
        premul(p->color, col);
        st_prog(g_prog_color);
    }
    direct_attribs(pos, shader ? uv : none, col, shader ? K_BITMAP : K_COLOR);
    step_begin();
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    step_end(P_BATCH);
    g_said.draws++;
    g_said.native++;
    return true;
}

/* ------------------------------------------------------------------------------------------ programs of an app's own */

/*
 * An AGSL program (RuntimeShader's) is GLSL ES but for its types' names, its main and a color's layout: it is given those by the preprocessor, and made as every program here. The core asks for one on
 * the thread that draws the app's views (w_shader_program), OpenGL's context is the render thread's: the first asking puts it down, that thread makes it after a frame (agsl_make), and it is there
 * from then on; until then, and where the driver does not take it, the core works its colours out. The flag gfx-gpu-no-programs: none.
 */
#define AGSL 24
#define AGSL_UNIFORMS 48
typedef struct gagsl {
    char *source;
    int state;                               /* 0 asked for, 1 there, -1 not to be had */
    GLuint prog;
    int n;
    struct { char name[48]; int rows, columns, count; bool whole; GLint at; } u[AGSL_UNIFORMS];
} gagsl;
static gagsl g_agsl[AGSL];
static int g_nagsl;
static volatile bool g_agsl_asked;
static pthread_mutex_t g_agsl_lock = PTHREAD_MUTEX_INITIALIZER;

static void *MEGLER_CB w_shader_program(void *user, const megler_gfx_program *p)
{
    int i, k, state = 0;
    (void)user;
    if (!g_window || !p->source || p->count > AGSL_UNIFORMS) return NULL;
    pthread_mutex_lock(&g_agsl_lock);
    for (i = 0; i < g_nagsl && strcmp(g_agsl[i].source, p->source); i++) { }
    if (i < g_nagsl) {
        state = g_agsl[i].state;
    } else if (i < AGSL) {
        gagsl *a = &g_agsl[i];
        memset(a, 0, sizeof(*a));
        a->n = p->count;
        for (k = 0; k < p->count; k++) {
            const megler_gfx_uniform *u = &p->uniforms[k];
            snprintf(a->u[k].name, sizeof(a->u[k].name), "%s", u->name);
            a->u[k].rows = u->rows;
            a->u[k].columns = u->columns;
            a->u[k].count = u->count;
            a->u[k].whole = u->whole;
            if (strlen(u->name) >= sizeof(a->u[k].name) || u->rows < 1 || u->rows > 4 || (u->columns > 1 && u->columns != u->rows)) a->state = -1;
        }
        if ((a->source = strdup(p->source))) g_nagsl++, g_agsl_asked = true;
    }
    pthread_mutex_unlock(&g_agsl_lock);
    return state > 0 ? player_shader_program_new(p, i) : NULL;
}

/* Those asked for since made, on the thread that has the context, between two frames. */
static void agsl_make(void)
{
    static const char *const head =
        "precision highp float; precision highp int;\n"
        "varying highp vec2 v_uv; varying mediump vec4 v_color;\n"
        "#define half float\n#define half2 vec2\n#define half3 vec3\n#define half4 vec4\n#define float2 vec2\n#define float3 vec3\n#define float4 vec4\n"
        "#define short int\n#define int2 ivec2\n#define int3 ivec3\n#define int4 ivec4\n#define short2 ivec2\n#define short3 ivec3\n#define short4 ivec4\n"
        "#define bool2 bvec2\n#define bool3 bvec3\n#define bool4 bvec4\n#define half2x2 mat2\n#define half3x3 mat3\n#define half4x4 mat4\n#define float2x2 mat2\n#define float3x3 mat3\n"
        "#define float4x4 mat4\n#define saturate(x) clamp(x, 0.0, 1.0)\n#define main agsl_main\n";
    static const char *const tail =
        "\n#undef main\nvoid main() { vec4 agsl_c = clamp(agsl_main(v_uv), 0.0, 1.0); gl_FragColor = vec4(min(agsl_c.bgr, vec3(agsl_c.a)), agsl_c.a) * v_color.a; }\n";
    static int calls = -1;
    int i, k;
    if (!g_agsl_asked) return;
    g_agsl_asked = false;
    if (calls < 0) {
        struct stat st;
        calls = stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-no-programs", &st) != 0 && uniform_calls();
    }
    for (i = 0; i < AGSL; i++) {
        gagsl *a = &g_agsl[i];
        const long long t0 = now_us();
        char *src, *at;
        bool mine;
        pthread_mutex_lock(&g_agsl_lock);
        mine = i < g_nagsl && a->state == 0;
        pthread_mutex_unlock(&g_agsl_lock);
        if (!mine) continue;
        src = calls ? (char *)malloc(strlen(head) + strlen(a->source) + strlen(tail) + 1) : NULL;
        a->prog = 0;
        if (src) {
            strcpy(src, head);
            strcat(src, a->source);
            for (at = src + strlen(head); *at; at++) if ((unsigned char)*at > 126) *at = ' ';
            for (at = src; (at = strstr(at, "layout(color)")) != NULL;) memset(at, ' ', 13);
            strcat(src, tail);
            a->prog = program_one(src);
            free(src);
            st_forget();
            for (k = 0; a->prog && k < a->n; k++) a->u[k].at = p_glGetUniformLocation(a->prog, a->u[k].name);
        }
        player_log("gpu: a RuntimeShader's program of %d characters and %d uniforms %s (%d ms)", (int)strlen(a->source), a->n,
                   a->prog ? "is run by the graphics processor" : "is not one for the graphics processor: the core runs it", (int)((now_us() - t0) / 1000));
        pthread_mutex_lock(&g_agsl_lock);
        a->state = a->prog ? 1 : -1;
        pthread_mutex_unlock(&g_agsl_lock);
    }
}

/* A rectangle filled by such a program, through the matrix and the clip; false: not one of those, or not drawn so. */
static bool agsl_draw(gcan *c, float l, float t, float r, float b, const megler_gfx_paint *p, void *shader)
{
    gstate *s = top(c);
    const float *m = s->m, *v;
    const bool upright = m[1] == 0 && m[3] == 0;
    float pos[8], uv[8], col[4] = { 1, 1, 1, 1 };
    player_program pg;
    const gagsl *a;
    int box[4], i, k;
    if (!shader || !player_shader_program(shader, &pg) || p->style != MEGLER_GFX_FILL || p->blend != MEGLER_GFX_BLEND_SRC_OVER || p->filter_mode >= 0 || p->filter_matrix || p->shadow_radius > 0)
        return false;
    a = &g_agsl[pg.number];
    if (a->state <= 0 || !(fabs((double)m[0] * m[4] - (double)m[1] * m[3]) > 1e-30)) return false;
    if (upright) box_exact(m, l, t, r, b, box), box_and(box, s->clip);
    else memcpy(box, s->clip, sizeof(box));
    if (box[2] <= box[0] || box[3] <= box[1]) return true;
    if (!upright) quad_mapped(c, m, l, t, r, b, pos);
    for (i = 0; i < 4; i++) {
        const float X = (float)box[i & 1 ? 2 : 0], Y = (float)box[i & 2 ? 3 : 1];
        const double x = upright ? (X - m[2]) / m[0] : i & 1 ? r : l, y = upright ? (Y - m[5]) / m[4] : i & 2 ? b : t;
        if (upright) to_gl(c, X, Y, pos + 2 * i);
        uv[2 * i] = (float)(pg.inv[0] * x + pg.inv[1] * y + pg.inv[2]);
        uv[2 * i + 1] = (float)(pg.inv[3] * x + pg.inv[4] * y + pg.inv[5]);
    }
    col[3] = (float)((p->color >> 24) & 255) / 255.0f;
    round_solid(c);
    if (s->complex) clip_make(c);
    bind(c, box);
    if (s->complex) st_stencil(1);
    st_blend(1);
    st_prog(a->prog);
    for (k = 0, v = pg.values; k < a->n; k++) {
        const int n = a->u[k].count ? a->u[k].count : 1, words = a->u[k].rows * a->u[k].columns * n;
        if (a->u[k].whole) {
            int32_t whole[64];
            for (i = 0; i < words && i < 64; i++) whole[i] = (int32_t)v[i];
            if (words <= 64) say_uniform(a->u[k].at, a->u[k].rows, 1, true, n, whole);
        } else {
            say_uniform(a->u[k].at, a->u[k].rows, a->u[k].columns, false, n, v);
        }
        v += words;
    }
    direct_attribs(pos, uv, col, K_BITMAP);
    step_begin();
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    step_end(P_BATCH);
    g_said.draws++;
    g_said.native++;
    g_said.programs++;
    return true;
}

/* ------------------------------------------------------------------------------------------------- the host's calls */

#define C ((gcan *)canvas)

static void *MEGLER_CB w_canvas_new(void *user, void *pixels, int width, int height, int stride)
{
    gcan *c = (gcan *)calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->soft = B.canvas_new(user, pixels, width, height, stride);
    if (!c->soft) {
        free(c);
        return NULL;
    }
    c->px = (uint8_t *)pixels;
    c->w = width;
    c->h = height;
    c->stride = stride;
    return c;
}

static void MEGLER_CB w_canvas_free(void *user, void *canvas)
{
    gcan *c = C;
    if (!c) return;
    pthread_mutex_lock(&g_lock);
    if (c->g) {
        const bool here = p_eglGetCurrentContext() == g_ctx;
        if (here) batch_flush();
        if (g_window == c || !g_window) pool_none(here);
        here ? target_free(&c->g->pic) : target_gone(&c->g->pic);
        free(c->g);
        c->g = NULL;
        if (g_window == c) {
            g_window = NULL;
            window_hide();
        }
    }
    pthread_mutex_unlock(&g_lock);
    B.canvas_free(user, c->soft);
    free(c);
}

/*
 * Whether the canvas is the GPU's, and this another thread than draws it: neither its picture nor its memory is to be had here. The main
 * thread asks so of the window's canvas only as it lets go of it.
 */
static bool of_another(gcan *c)
{
    static bool said;
    if (!c->g || p_eglGetCurrentContext() == g_ctx) return false;
    if (!said) player_log("gpu: the window's memory is asked for by a thread that does not draw it: it stays as it was");
    said = true;
    return true;
}

static void MEGLER_CB w_flush(void *user, void *canvas)
{
    gcan *c = C;
    if (of_another(c)) return;
    if (gpu_ready(c) && c == g_window && c->g->depth == 0) {
        /*
         * The window's memory asked for between frames: the core shows it the memory's way from now on -- the app's OpenGL
         * frames composed with the views (mg_java_gl.c) into the app's own window, under the child window. The window goes
         * back to base, its picture into the memory, the child hidden: a GL test's triangle was under a blank picture.
         */
        pthread_mutex_lock(&g_lock);
        batch_flush();
        from_gpu(c);
        g_window = NULL;
        pthread_mutex_unlock(&g_lock);
        player_log("gpu: the window's memory is shown from now on (OpenGL frames composed with it): drawn by base again");
        if (B.flush) B.flush(user, c->soft);
        return;
    }
    if (gpu_ready(c)) {
        int all[4] = { 0, 0, c->w, c->h };
        /* (What is outside the layers: the picture's own.) */
        read_back(c, c->g->pic.fbo, all);
        return;
    }
    if (B.flush) B.flush(user, c->soft);
}

static void MEGLER_CB w_touched(void *user, void *canvas)
{
    gcan *c = C;
    if (of_another(c)) return;
    if (c == g_window) g_frame_other = true;
    if (gpu_ready(c)) {
        int all[4] = { 0, 0, c->w, c->h };
        upload(c, c->g->pic.tex, all, 0, 0);
        return;
    }
    if (B.touched) B.touched(user, c->soft);
}

static void MEGLER_CB w_save(void *user, void *canvas)
{
    gcan *c = C;
    if (c == g_window && c->g && !c->g->depth) sig_begin();
    sig_add(c, SIG_SAVE, NULL, 0);
    B.save(user, c->soft);
    if (c->g) {
        gpu_canvas *g = c->g;
        if (g->lost || g->depth + 1 >= MAX_DEPTH) {
            g->lost++;
            return;
        }
        g->st[g->depth + 1] = g->st[g->depth];
        g->depth++;
        g->st[g->depth].layer = -1;
    }
}

/*
 * `reach`: how many pixels round what is seen of it the layer has to hold too, for it is blurred before the clip cuts it (megler.h, save_layer_blur): a part of the screen drawn again
 * is the whole's part then, and shows no seam where it ends. The clip is that much wider in the layer, and a box; what it is, w_restore puts the layer on through.
 */
static void layer_open(void *user, gcan *c, const float *bounds, int alpha, int blend, int reach)
{
    gpu_canvas *g = c->g;
    gstate *s;
    glayer *l;
    int box[4];
    bool fits;
    /* base's canvas: a save and a clip to the bounds, the layer itself the GPU's. (Without a layer, base draws at once what is drawn from here on: its clip stays what it is then.) */
    B.save(user, c->soft);
    fits = !g->lost && g->depth + 1 < MAX_DEPTH && g->nlayers < MAX_LAYERS && gpu_ready(c);
    if (fits && reach > 0) mg_gfx_standin_widen(c->soft, reach);
    if (bounds) B.clip_rect(user, c->soft, bounds[0], bounds[1], bounds[2], bounds[3], MEGLER_GFX_CLIP_INTERSECT);
    if (!fits) {
        g->lost++;
        return;
    }
    /* (What is drawn so far is put down with the stencil as it is.) */
    batch_flush();
    g->st[g->depth + 1] = g->st[g->depth];
    g->depth++;
    s = &g->st[g->depth];
    if (reach > 0) {
        if (s->clip[2] > s->clip[0] && s->clip[3] > s->clip[1]) {
            const int whole[4] = { 0, 0, c->w, c->h };
            s->clip[0] -= reach, s->clip[1] -= reach, s->clip[2] += reach, s->clip[3] += reach;
            box_and(s->clip, whole);
        }
        s->complex = false;
        s->from = s->nclips;
    }
    if (bounds) {
        box_exact(s->m, bounds[0], bounds[1], bounds[2], bounds[3], box);
        box_and(s->clip, box);
    }
    if (s->clip[2] < s->clip[0]) s->clip[2] = s->clip[0];
    if (s->clip[3] < s->clip[1]) s->clip[3] = s->clip[1];
    l = &g->layers[g->nlayers];
    memcpy(l->box, s->clip, sizeof(l->box));
    if ((l->pool = pool_take(c, l->box[2] - l->box[0] > 0 ? l->box[2] - l->box[0] : 1, l->box[3] - l->box[1] > 0 ? l->box[3] - l->box[1] : 1)) < 0) {
        /* (None to be had: what it holds is drawn by base, and lost, as where there are too many layers.) */
        g->depth--;
        g->lost++;
        return;
    }
    {
        gpooled *p = &g_pool[l->pool];
        l->t = p->t;
        l->tw = p->w;
        l->th = p->h;
        l->ox = p->ox = l->box[0];
        l->oy = p->oy = l->box[1];
        p->open = true;
        p->ready = false;
        p->reader = -1;
        p->used = now_us();
        g_rec[1 + g->nlayers].fbo = g_rec_on ? p->t.fbo : 0;
        g_rec[1 + g->nlayers].fresh = g_rec_on;
        g_rec[1 + g->nlayers].n = 0;
        st_forget();
    }
    l->clips_made = g_clips_made;
    l->clips_from = g_clips_from;
    g_clips_made = -1;
    g_said.layer_pixels += (double)(l->box[2] - l->box[0]) * (double)(l->box[3] - l->box[1]);
    l->alpha = alpha < 0 ? 0 : alpha > 255 ? 255 : alpha;
    l->blend = blend;
    l->filter.kind = FILTER_NONE;
    l->sx = l->sy = 0;
    s->layer = g->nlayers;
    s->target = ++g->nlayers;
    s->rounded = false;                      /* (What is drawn into it is cut as it is put on, once.) */
    /* Transparent to begin with, in its box (rec_run does it where there is a list). */
    if (!g_rec_on && l->box[2] > l->box[0] && l->box[3] > l->box[1]) {
        bind(c, l->box);
        p_glClearColor(0, 0, 0, 0);
        step_begin();
        p_glClear(GL_COLOR_BUFFER_BIT);
        step_end(P_CLEAR);
    }
    g_said.layers++;
}

static void MEGLER_CB w_save_layer(void *user, void *canvas, const float *bounds, int alpha, int blend)
{
    gcan *c = C;
    const int how[3] = { alpha, blend, bounds != NULL };
    sig_add(c, SIG_LAYER, how, sizeof(how));
    if (bounds) sig_add(c, SIG_LAYER, bounds, 4 * sizeof(float));
    if (!c->g) {
        B.save_layer(user, c->soft, bounds, alpha, blend);
        return;
    }
    layer_open(user, c, bounds, alpha, blend, 0);
}

/* A layer put on through the paint's colour filter (a whole screen shown in grey): kept with the layer until its restore. */
static void MEGLER_CB w_save_layer_paint(void *user, void *canvas, const float *bounds, const megler_gfx_paint *paint)
{
    gcan *c = C;
    int lost;
    sig_add(c, SIG_LAYER_PAINT, bounds, bounds ? 4 * sizeof(float) : 0);
    sig_paint(c, paint, NULL);
    if (!c->g) {
        B.save_layer_paint(user, c->soft, bounds, paint);
        return;
    }
    lost = c->g->lost;
    layer_open(user, c, bounds, (int)(paint->color >> 24), paint->blend, 0);
    if (c->g->lost == lost && top(c)->layer >= 0 && !filter_of(paint, &c->g->layers[top(c)->layer].filter)) {
        static bool said;
        if (!said) player_log("gpu: a layer's colour filter by the blend mode %d is left out", paint->filter_mode);
        said = true;
    }
}

static void MEGLER_CB w_save_layer_blur(void *user, void *canvas, const float *bounds, int alpha, float rx, float ry, bool clamp)
{
    gcan *c = C;
    const float *m, how[4] = { (float)alpha, rx, ry, clamp };
    float scale, sx, sy;
    int lost;
    sig_add(c, SIG_LAYER_BLUR, how, sizeof(how));
    if (bounds) sig_add(c, SIG_LAYER_BLUR, bounds, 4 * sizeof(float));
    if (!c->g) {
        if (B.save_layer_blur) B.save_layer_blur(user, c->soft, bounds, alpha, rx, ry, clamp);
        else B.save_layer(user, c->soft, bounds, alpha, MEGLER_GFX_BLEND_SRC_OVER);
        return;
    }
    lost = c->g->lost;
    m = top(c)->m;
    scale = sqrtf(fabsf(m[0] * m[4] - m[1] * m[3]));
    if (!(scale > 0)) scale = 1;
    /* (Android's radius to a standard deviation as Skia has it: megler.h.) */
    sx = rx > 0 && rx < 1e6f ? fminf((0.57735f * rx + 0.5f) * scale, 250) : 0;
    sy = ry > 0 && ry < 1e6f ? fminf((0.57735f * ry + 0.5f) * scale, 250) : 0;
    layer_open(user, c, bounds, alpha, MEGLER_GFX_BLEND_SRC_OVER, sx > 0 || sy > 0 ? (int)ceilf(3 * fmaxf(sx, sy)) + 1 : 0);
    if (c->g->lost == lost && top(c)->layer >= 0) {
        glayer *l = &c->g->layers[top(c)->layer];
        l->sx = sx;
        l->sy = sy;
        l->clamp = clamp;
    }
}

/* ---------------------------------------------------------------------------------------------- a layer blurred */

/*
 * A blurred layer's passes: its box made small, for what a standard deviation of more than three texels blurs has nothing finer in it; blurred across and then down by a Gaussian,
 * two of its texels to each read by the texture's own filter; and put on (w_restore) made large again by that filter. What lies outside the box is nothing, or the box's edge
 * where it is clamped: each read of the texture sees to it (k_fs_at), as the read of two texels at once does at the edge between them. What making it small and large blurs of its
 * own is taken off the Gaussian's.
 */
static const char *const k_fs_at =
    "precision highp float; varying vec2 v_uv; uniform sampler2D u_tex; uniform vec4 u_f[10];\n"
    "vec4 at(vec2 p) {\n"
    "  vec2 i = clamp(min(p - u_f[1].xy, u_f[1].zw - p) * u_f[2].xy + 1.0, 0.0, 1.0);\n"
    "  return texture2D(u_tex, clamp(p, u_f[1].xy, u_f[1].zw)) * mix(1.0, i.x * i.y, u_f[2].z);\n"
    "}\n";
static const char *const k_fs_small =
    "void main() { vec2 d = u_f[0].xy, e = vec2(d.x, -d.y); gl_FragColor = (at(v_uv + d) + at(v_uv - d) + at(v_uv + e) + at(v_uv - e)) * 0.25; }\n";
/* (Each pair by its number: an Adreno 225 reads a uniform array wrong by a loop's counter, core/src/ndk/mg_egl.c, w_loops_source.) */
static const char *const k_fs_blur =
    "#define PAIR(k) { vec2 o = u_f[0].xy * u_f[k].x; c += (at(v_uv + o) + at(v_uv - o)) * u_f[k].y; }\n"
    "void main() {\n"
    "  vec4 c = at(v_uv) * u_f[0].z;\n"
    "  PAIR(3) PAIR(4) PAIR(5) PAIR(6) PAIR(7) PAIR(8) PAIR(9)\n"
    "  gl_FragColor = c;\n"
    "}\n";
#define BLUR_PAIRS 7
#define BLUR_FLOATS 40                       /* u_f's */
static GLuint g_prog_small, g_prog_blur;
static GLint g_small_f, g_blur_f;

typedef struct gblur {
    gtarget t;
    int w, h;
    long long used;
} gblur;
static gblur g_blur[2];

static bool blur_programs(void)
{
    static int made = -1;
    char src[1600];
    if (made >= 0) return made > 0;
    made = 0;
    snprintf(src, sizeof(src), "%s%s", k_fs_at, k_fs_small);
    g_prog_small = program_one(src);
    snprintf(src, sizeof(src), "%s%s", k_fs_at, k_fs_blur);
    g_prog_blur = program_one(src);
    st_forget();
    if (!g_prog_small || !g_prog_blur) {
        player_log("gpu: no programs for a blurred layer: it is drawn sharp");
        return false;
    }
    g_small_f = p_glGetUniformLocation(g_prog_small, "u_f");
    g_blur_f = p_glGetUniformLocation(g_prog_blur, "u_f");
    made = 1;
    return true;
}

static void blur_forget(gblur *b)
{
    if (b->t.fbo || b->t.tex) target_free(&b->t);
    memset(b, 0, sizeof(*b));
}

/* A texture of w x h or more to draw a pass into. */
static bool blur_target(gblur *b, int w, int h)
{
    b->used = now_us();
    if (b->t.fbo && b->w >= w && b->h >= h) return true;
    w = (w + 31) & ~31;
    h = (h + 31) & ~31;
    if (w < b->w) w = b->w;
    if (h < b->h) h = b->h;
    blur_forget(b);
    p_glGenTextures(1, &b->t.tex);
    p_glBindTexture(GL_TEXTURE_2D, b->t.tex);
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    p_glGenFramebuffers(1, &b->t.fbo);
    p_glBindFramebuffer(GL_FRAMEBUFFER, b->t.fbo);
    p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, b->t.tex, 0);
    st_forget();
    b->w = w;
    b->h = h;
    b->used = now_us();
    if (p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) return true;
    blur_forget(b);
    return false;
}

/* What a pass reads: a texture, how large it is, and what of it is the picture's (left, top, right, bottom, in its texels). */
typedef struct gblurred {
    GLuint tex;
    int w, h;
    float in[4];
} gblurred;

/* `from` into the w x h first texels of `to`, whose first one's middle is at (x, y) of `from`, each `step` of its texels on. `v`: the program's numbers, its own ones filled in. */
static void blur_pass(bool small, const gblurred *from, const gblur *to, int w, int h, float x, float y, float step, float *v, bool clamp)
{
    static const float white[4] = { 1, 1, 1, 1 };
    const int box[4] = { 0, 0, w, h };
    const float r = 2.0f * (float)w / (float)to->w - 1, b = 2.0f * (float)h / (float)to->h - 1;
    const float u0 = (x - step / 2) / (float)from->w, v0 = (y - step / 2) / (float)from->h;
    const float u1 = (x + ((float)w - 0.5f) * step) / (float)from->w, v1 = (y + ((float)h - 0.5f) * step) / (float)from->h;
    const float pos[8] = { -1, -1, r, -1, -1, b, r, b }, uv[8] = { u0, v0, u1, v0, u0, v1, u1, v1 };
    v[4] = (from->in[0] + 0.5f) / (float)from->w;
    v[5] = (from->in[1] + 0.5f) / (float)from->h;
    v[6] = (from->in[2] - 0.5f) / (float)from->w;
    v[7] = (from->in[3] - 0.5f) / (float)from->h;
    v[8] = (float)from->w;
    v[9] = (float)from->h;
    v[10] = clamp ? 0 : 1;
    st_fbo(to->t.fbo, to->w, to->h);
    st_box(box);
    st_stencil(0);
    st_round(NULL);
    st_blend(0);
    st_prog(small ? g_prog_small : g_prog_blur);
    p_glUniform4fv(small ? g_small_f : g_blur_f, BLUR_FLOATS / 4, v);
    st_tex(from->tex);
    direct_attribs(pos, uv, white, K_BITMAP);
    step_begin();
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    step_end(P_LAYER);
    g_said.draws++;
}

/* A Gaussian's weights (its standard deviation in texels): the middle's, then of each two texels on one side what both weigh and where between them one read has them so. */
static void blur_weights(float *v, float s)
{
    float w[2 * BLUR_PAIRS + 1], total;
    int i;
    for (i = 0, total = 0; i <= 2 * BLUR_PAIRS; i++) {
        w[i] = s > 0.05f ? expf(-(float)(i * i) / (2 * s * s)) : i == 0;
        total += i ? 2 * w[i] : w[i];
    }
    v[2] = w[0] / total;
    for (i = 0; i < BLUR_PAIRS; i++) {
        const float a = w[2 * i + 1] / total, b = w[2 * i + 2] / total;
        v[12 + 4 * i] = (float)(2 * i + 1) + (a + b > 1e-9f ? b / (a + b) : 0);
        v[13 + 4 * i] = a + b;
    }
}

/* The layer's box blurred: where it is then, and which of that texture's texels are the box (`src`: left, top, right, bottom). False: no memory or no programs for it, and it stays sharp. */
static bool layer_blurred(gcan *c, glayer *l, gblurred *out, float *src)
{
    const float most = l->sx > l->sy ? l->sx : l->sy;
    float x0 = (float)l->box[0], y0 = (float)l->box[1], scale = 1, v[BLUR_FLOATS], own;
    int w = l->box[2] - l->box[0], h = l->box[3] - l->box[1], small = 1, left, n = 0, k;
    gblurred at = { l->t.tex, l->tw, l->th, { (float)(l->box[0] - l->ox), (float)(l->box[1] - l->oy), (float)(l->box[2] - l->ox), (float)(l->box[3] - l->oy) } };
    bool ok = true;
    if (!blur_programs()) return false;
    while (small == 1 ? most > 2 : most > 3 * (float)small) small *= 2;
    batch_flush();
    /* (Another's is still to be put on from there.) */
    if (rec_uses(g_blur[0].t.tex) || rec_uses(g_blur[1].t.tex)) rec_run_all();
    st_tex(l->t.tex);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    for (left = small; ok && left > 1;) {
        /* (A texel more on each side: what the blur carries out of the box there is seen between it and the box's own. And the first begins at a multiple of all the pixels a texel
           is to stand for in the end, wherever the box does: a part of the layer drawn again has the very texels the whole had.) */
        const int step = left >= 4 ? 4 : 2;
        const float ox = scale > 1 ? 0 : (float)l->ox, oy = scale > 1 ? 0 : (float)l->oy;
        const float fx = (scale > 1 ? -(float)step : (float)(l->box[0] / small * small - step)) - ox, fy = (scale > 1 ? -(float)step : (float)(l->box[1] / small * small - step)) - oy;
        w = (int)ceilf((at.in[2] - fx) / (float)step) + 1;
        h = (int)ceilf((at.in[3] - fy) / (float)step) + 1;
        if (!(ok = blur_target(&g_blur[n], w, h))) break;
        memset(v, 0, sizeof(v));
        v[0] = (float)step / 4 / (float)at.w;
        v[1] = (float)step / 4 / (float)at.h;
        blur_pass(true, &at, &g_blur[n], w, h, fx + (float)step / 2, fy + (float)step / 2, (float)step, v, l->clamp);
        x0 = scale > 1 ? x0 + fx * scale : fx + ox;
        y0 = scale > 1 ? y0 + fy * scale : fy + oy;
        scale *= (float)step;
        left /= step;
        at.tex = g_blur[n].t.tex, at.w = g_blur[n].w, at.h = g_blur[n].h;
        at.in[0] = at.in[1] = 0, at.in[2] = (float)w, at.in[3] = (float)h;
        n ^= 1;
    }
    /* (A mean of `small` pixels, and a straight line between two texels as it is made large.) */
    own = small > 1 ? ((float)(small * small) - 1) / 12 + (float)(small * small) / 6 : 0;
    for (k = 0; ok && k < 2; k++) {
        const float s = k ? l->sy : l->sx;
        if (!(ok = blur_target(&g_blur[n], w, h))) break;
        memset(v, 0, sizeof(v));
        v[k] = 1 / (float)(k ? at.h : at.w);
        blur_weights(v, s * s > own ? sqrtf(s * s - own) / (float)small : 0);
        blur_pass(false, &at, &g_blur[n], w, h, at.in[0] + 0.5f, at.in[1] + 0.5f, 1, v, l->clamp);
        at.tex = g_blur[n].t.tex, at.w = g_blur[n].w, at.h = g_blur[n].h;
        at.in[0] = at.in[1] = 0, at.in[2] = (float)w, at.in[3] = (float)h;
        n ^= 1;
    }
    st_tex(l->t.tex);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    *out = at;
    src[0] = ((float)l->box[0] - x0) / scale;
    src[1] = ((float)l->box[1] - y0) / scale;
    src[2] = ((float)l->box[2] - x0) / scale;
    src[3] = ((float)l->box[3] - y0) / scale;
    return ok;
}

static void MEGLER_CB w_restore(void *user, void *canvas)
{
    gcan *c = C;
    sig_add(c, SIG_RESTORE, NULL, 0);
    B.restore(user, c->soft);
    if (c->g) {
        gpu_canvas *g = c->g;
        gstate *s;
        float m[6];
        if (g->lost) {
            g->lost--;
            return;
        }
        if (g->depth <= 0) return;
        s = &g->st[g->depth];
        if (s->layer >= 0 && gpu_ready(c)) {
            glayer *l = &g->layers[s->layer];
            float src[4];
            GLenum bs, bd;
            int seen[4];
            static bool said;
            const int list = 1 + s->layer;
            bool nothing;
            batch_flush();
            /* (Nothing drawn into it, and laid over: there is nothing to put on.) */
            nothing = g_rec_on && g_rec[list].fresh && !g_rec[list].work && l->blend == MEGLER_GFX_BLEND_SRC_OVER && l->filter.kind == FILTER_NONE;
            g->depth--;
            g_clips_made = l->clips_made;
            g_clips_from = l->clips_from;
            if (g_clips_made > g->st[g->depth].nclips) g_clips_made = -1;
            memcpy(seen, l->box, sizeof(seen));
            box_and(seen, g->st[g->depth].clip);
            if (nothing || box_none(seen)) {
                g_rec[list].n = 0;
                g_rec[list].nused = 0;
                g_rec[list].work = false;
                g_rec[list].fresh = false;
                pool_done(list);
            } else if (g_rec_on) {
                rec_run(list);
            }
            g_rec[list].fbo = 0;
            if (g_rec_at == list) g_rec_at = -1, g_rec_fbo = l->t.fbo;
            st_forget();
            if (!nothing && !box_none(seen)) {
                gblurred from = { l->t.tex, l->tw, l->th, { 0, 0, 0, 0 } };
                src[0] = (float)(l->box[0] - l->ox);
                src[1] = (float)(l->box[1] - l->oy);
                src[2] = (float)(l->box[2] - l->ox);
                src[3] = (float)(l->box[3] - l->oy);
                if (l->sx > 0 || l->sy > 0) {
                    gblurred made;
                    float there[4];
                    if (layer_blurred(c, l, &made, there)) from = made, memcpy(src, there, sizeof(there));
                }
                if (l->blend != MEGLER_GFX_BLEND_SRC_OVER) round_solid(c);
                if (g->st[g->depth].complex) clip_make(c);
                bind(c, seen);
                if (g->st[g->depth].complex) st_stencil(1);
                if (g->st[g->depth].rounded) st_round(g->st[g->depth].rc);
                if (!blend_funcs(l->blend, &bs, &bd)) {
                    if (!said) {
                        said = true;
                        player_log("gpu: a layer's blend mode %d is put on as SRC_OVER", l->blend);
                    }
                    st_blend(1);
                } else {
                    st_blend(2 + l->blend);
                }
                draw_tex_box(c, from.tex, from.w, from.h, src, l->box, (float)l->alpha / 255.0f, &l->filter);
                g_pool[l->pool].reader = g_rec_at;
            }
            g_pool[l->pool].open = false;
            g->nlayers--;
            return;
        }
        /* (The matrix is not the save's to keep, megler.h: the one in force stays.) */
        memcpy(m, s->m, sizeof(m));
        g->depth--;
        memcpy(g->st[g->depth].m, m, sizeof(m));
        if (g_clips_made > g->st[g->depth].nclips) g_clips_made = -1;
    }
}

static void MEGLER_CB w_set_matrix(void *user, void *canvas, const float *matrix)
{
    gcan *c = C;
    sig_add(c, SIG_MATRIX, matrix, 6 * sizeof(float));
    B.set_matrix(user, c->soft, matrix);
    if (c->g && !c->g->lost) memcpy(top(c)->m, matrix, sizeof(float) * 6);
}

static void MEGLER_CB w_clip_rect(void *user, void *canvas, float l, float t, float r, float b, int op)
{
    gcan *c = C;
    const float how[5] = { l, t, r, b, (float)op };
    sig_add(c, SIG_CLIP, how, sizeof(how));
    B.clip_rect(user, c->soft, l, t, r, b, op);
    if (c->g && !c->g->lost) {
        gstate *s = top(c);
        if (op == MEGLER_GFX_CLIP_INTERSECT && s->m[1] == 0 && s->m[3] == 0) {
            int box[4];
            box_exact(s->m, l, t, r, b, box);
            box_and(s->clip, box);
        } else {
            float rp[] = { MEGLER_GFX_PATH_MOVE, l, t, MEGLER_GFX_PATH_LINE, r, t, MEGLER_GFX_PATH_LINE, r, b, MEGLER_GFX_PATH_LINE, l, b, MEGLER_GFX_PATH_CLOSE };
            if (op == MEGLER_GFX_CLIP_INTERSECT) {
                int box[4];
                box_touched(s->m, l, t, r, b, box);
                box_and(s->clip, box);
            }
            if (s->clip[2] < s->clip[0]) s->clip[2] = s->clip[0];
            if (s->clip[3] < s->clip[1]) s->clip[3] = s->clip[1];
            clip_add(c, rp, (int)(sizeof(rp) / sizeof(rp[0])), MEGLER_GFX_WINDING, op);
        }
        if (s->clip[2] < s->clip[0]) s->clip[2] = s->clip[0];
        if (s->clip[3] < s->clip[1]) s->clip[3] = s->clip[1];
    }
}

static void path_bounds(const float *path, int count, float *out)
{
    int i = 0;
    out[0] = out[1] = 1e30f;
    out[2] = out[3] = -1e30f;
    while (i < count) {
        int verb = (int)path[i++], n = verb == MEGLER_GFX_PATH_MOVE || verb == MEGLER_GFX_PATH_LINE ? 1 : verb == MEGLER_GFX_PATH_QUAD ? 2 : verb == MEGLER_GFX_PATH_CUBIC ? 3 : 0, k;
        for (k = 0; k < n && i + 1 < count; k++, i += 2) {
            if (path[i] < out[0]) out[0] = path[i];
            if (path[i] > out[2]) out[2] = path[i];
            if (path[i + 1] < out[1]) out[1] = path[i + 1];
            if (path[i + 1] > out[3]) out[3] = path[i + 1];
        }
    }
    if (out[0] > out[2]) out[0] = out[1] = out[2] = out[3] = 0;
}

static void MEGLER_CB w_clip_path(void *user, void *canvas, const float *path, int count, int fill, int op)
{
    gcan *c = C;
    const int how[3] = { count, fill, op };
    sig_add(c, SIG_CLIP_PATH, how, sizeof(how));
    sig_add(c, SIG_CLIP_PATH, path, (size_t)count * sizeof(float));
    B.clip_path(user, c->soft, path, count, fill, op);
    if (c->g && !c->g->lost) {
        gstate *s = top(c);
        if (op == MEGLER_GFX_CLIP_INTERSECT) {
            float pb[4];
            int box[4];
            path_bounds(path, count, pb);
            box_touched(s->m, pb[0], pb[1], pb[2], pb[3], box);
            box_and(s->clip, box);
        }
        if (s->clip[2] < s->clip[0]) s->clip[2] = s->clip[0];
        if (s->clip[3] < s->clip[1]) s->clip[3] = s->clip[1];
        if (op != MEGLER_GFX_CLIP_INTERSECT || !round_clip(c, path, count)) clip_add(c, path, count, fill, op);
    }
}

/* Whether a native drawing may be done now: on the GPU, something to draw in (a clip more than a rectangle: the stencil's). */
static bool native_ok(gcan *c)
{
    gstate *s;
    if (!gpu_ready(c)) return false;
    s = top(c);
    return s->clip[2] > s->clip[0] && s->clip[3] > s->clip[1];
}

/* A round rectangle, and a path, by one of soft_mix's blend modes. */
static bool round_blended(gcan *c, float l, float t, float r, float b, float rx, float ry, const megler_gfx_paint *paint, void *shader)
{
    megler_gfx_paint as;
    float path[PLAYER_ROUND_FLOATS];
    bool ok = true;
    if (paint->blend == MEGLER_GFX_BLEND_SRC_OVER || !(r > l) || !(b > t) || !(g_mix = soft_mix(paint, shader, &as))) {
        g_mix = 1;
        return false;
    }
    if (as.style == MEGLER_GFX_FILL) round_native(c, l, t, r, b, rx, ry, &as);
    else ok = (as.flags & MEGLER_GFX_ANTI_ALIAS) && path_mask(c, path, player_smooth_round(path, l, t, r, b, rx, ry), MEGLER_GFX_WINDING, &as);
    g_mix = 1;
    return ok;
}

static bool path_blended(gcan *c, const float *path, int count, int fill, const megler_gfx_paint *paint, void *shader)
{
    megler_gfx_paint as;
    bool ok;
    if (paint->blend == MEGLER_GFX_BLEND_SRC_OVER || !(paint->flags & MEGLER_GFX_ANTI_ALIAS) || !(g_mix = soft_mix(paint, shader, &as))) {
        g_mix = 1;
        return false;
    }
    ok = path_mask(c, path, count, fill, &as);
    g_mix = 1;
    return ok;
}

static void MEGLER_CB w_draw_color(void *user, void *canvas, uint32_t color, int blend)
{
    gcan *c = C;
    const uint32_t how[2] = { color, (uint32_t)blend };
    sig_add(c, SIG_COLOR, how, sizeof(how));
    if (c == g_window && blend != MEGLER_GFX_BLEND_CLEAR) g_frame_other = true;
    if (c->g && !c->g->lost) {
        gstate *s;
        float col[4];
        if (!gpu_ready(c)) {
            B.draw_color(user, c->soft, color, blend);
            return;
        }
        s = top(c);
        if (s->clip[2] <= s->clip[0] || s->clip[3] <= s->clip[1]) return;
        premul(blend == MEGLER_GFX_BLEND_CLEAR ? 0 : color, col);
        if (!s->complex && !s->rounded && (blend == MEGLER_GFX_BLEND_SRC || blend == MEGLER_GFX_BLEND_CLEAR)) {
            bind(c, s->clip);
            p_glClearColor(col[0], col[1], col[2], col[3]);
            step_begin();
            p_glClear(GL_COLOR_BUFFER_BIT);
            step_end(P_CLEAR);
            g_said.native++;
            return;
        }
        if (blend == MEGLER_GFX_BLEND_SRC_OVER) {
            g_kind = K_COLOR;
            rect_cut(c, 0, (float)s->clip[0], (float)s->clip[1], (float)s->clip[2], (float)s->clip[3], 0, 0, 0, 0, col, NULL, 1);
            g_said.native++;
            return;
        }
        {
            int box[4];
            bool over = over_safe(blend);
            why(s->complex ? "color:clip" : "color:blend");
            memcpy(box, s->clip, sizeof(box));
            if (patch_begin(c, box, over)) {
                B.draw_color(user, c->soft, color, blend);
                patch_end(c, box, over, 0);
            }
        }
        return;
    }
    B.draw_color(user, c->soft, color, blend);
}

static void MEGLER_CB w_draw_rect(void *user, void *canvas, float l, float t, float r, float b, const megler_gfx_paint *paint, void *shader)
{
    gcan *c = C;
    const float how[4] = { l, t, r, b };
    sig_add(c, SIG_RECT, how, sizeof(how));
    sig_paint(c, paint, shader);
    if (c == g_window) g_frame_other = true;
    if (c->g && !c->g->lost && gpu_ready(c)) {
        char rb[48];
        player_gradient pg;
        uint64_t key;
        if (native_ok(c) && plain_fill(paint, shader)) {
            float col[4];
            premul(paint->color, col);
            rect_native(c, l, t, r, b, col);
            return;
        }
        if (native_ok(c) && grad_fill(paint, shader, &pg) && grad_native(c, l, t, r, b, paint, &pg)) return;
        if (native_ok(c) && rect_blended(c, l, t, r, b, paint, shader)) return;
        if (native_ok(c) && shader && pattern_native(c, l, t, r, b, NULL, paint, shader)) return;
        if (native_ok(c) && agsl_draw(c, l, t, r, b, paint, shader)) return;
        key = kept_key(c, KEPT_RECT, paint, shader, NULL, (const float[]){ l, t, r, b }, 4, NULL, 0);
        if (kept_draw(c, key)) return;
        why(reason(c, paint, shader, "rect", rb, sizeof(rb)));
        BASE_DRAWS(l, t, r, b, stroke_pad(paint), paint->blend, key, B.draw_rect(user, c->soft, l, t, r, b, paint, shader));
        return;
    }
    B.draw_rect(user, c->soft, l, t, r, b, paint, shader);
}

static void MEGLER_CB w_draw_round_rect(void *user, void *canvas, float l, float t, float r, float b, float rx, float ry, const megler_gfx_paint *paint,
                                        void *shader)
{
    gcan *c = C;
    const float how[6] = { l, t, r, b, rx, ry };
    sig_add(c, SIG_ROUND, how, sizeof(how));
    sig_paint(c, paint, shader);
    if (c == g_window) g_frame_other = true;
    if (c->g && !c->g->lost && gpu_ready(c)) {
        char rb[48];
        float rc[8];
        uint64_t key;
        if (native_ok(c) && plain_fill(paint, shader) && r > l && b > t) {
            round_native(c, l, t, r, b, rx, ry, paint);
            return;
        }
        if (native_ok(c) && plain_smooth(paint, shader) && r > l && b > t) {
            float path[PLAYER_ROUND_FLOATS];
            if (paint->style == MEGLER_GFX_STROKE && ring_native(c, l, t, r, b, rx, ry, paint)) return;
            if (path_mask(c, path, player_smooth_round(path, l, t, r, b, rx, ry), MEGLER_GFX_WINDING, paint)) return;
        }
        if (native_ok(c) && shader && round_shape(c, l, t, r, b, rx, ry, rc) && pattern_native(c, l, t, r, b, rc, paint, shader)) return;
        if (native_ok(c) && round_blended(c, l, t, r, b, rx, ry, paint, shader)) return;
        key = kept_key(c, KEPT_ROUND, paint, shader, NULL, (const float[]){ l, t, r, b, rx, ry }, 6, NULL, 0);
        if (kept_draw(c, key)) return;
        why(reason(c, paint, shader, "round", rb, sizeof(rb)));
        BASE_DRAWS(l, t, r, b, stroke_pad(paint), paint->blend, key, B.draw_round_rect(user, c->soft, l, t, r, b, rx, ry, paint, shader));
        return;
    }
    B.draw_round_rect(user, c->soft, l, t, r, b, rx, ry, paint, shader);
}

static void MEGLER_CB w_draw_oval(void *user, void *canvas, float l, float t, float r, float b, const megler_gfx_paint *paint, void *shader)
{
    gcan *c = C;
    const float how[4] = { l, t, r, b };
    sig_add(c, SIG_OVAL, how, sizeof(how));
    sig_paint(c, paint, shader);
    if (c == g_window) g_frame_other = true;
    if (c->g && !c->g->lost && gpu_ready(c)) {
        char rb[48];
        float rc[8];
        uint64_t key;
        if (native_ok(c) && plain_fill(paint, shader) && r > l && b > t) {
            round_native(c, l, t, r, b, (r - l) / 2, (b - t) / 2, paint);
            return;
        }
        if (native_ok(c) && plain_smooth(paint, shader) && r > l && b > t) {
            float path[PLAYER_ROUND_FLOATS];
            if (paint->style == MEGLER_GFX_STROKE && fabsf((r - l) - (b - t)) < 0.01f * (r - l) && ring_native(c, l, t, r, b, (r - l) / 2, (b - t) / 2, paint)) return;
            if (path_mask(c, path, player_smooth_round(path, l, t, r, b, (r - l) / 2, (b - t) / 2), MEGLER_GFX_WINDING, paint)) return;
        }
        if (native_ok(c) && shader && round_shape(c, l, t, r, b, (r - l) / 2, (b - t) / 2, rc) && pattern_native(c, l, t, r, b, rc, paint, shader)) return;
        if (native_ok(c) && round_blended(c, l, t, r, b, (r - l) / 2, (b - t) / 2, paint, shader)) return;
        key = kept_key(c, KEPT_OVAL, paint, shader, NULL, (const float[]){ l, t, r, b }, 4, NULL, 0);
        if (kept_draw(c, key)) return;
        why(reason(c, paint, shader, "oval", rb, sizeof(rb)));
        BASE_DRAWS(l, t, r, b, stroke_pad(paint), paint->blend, key, B.draw_oval(user, c->soft, l, t, r, b, paint, shader));
        return;
    }
    B.draw_oval(user, c->soft, l, t, r, b, paint, shader);
}

static void MEGLER_CB w_draw_path(void *user, void *canvas, const float *path, int count, int fill, const megler_gfx_paint *paint, void *shader)
{
    gcan *c = C;
    const int how[2] = { count, fill };
    sig_add(c, SIG_PATH, how, sizeof(how));
    sig_add(c, SIG_PATH, path, (size_t)count * sizeof(float));
    sig_paint(c, paint, shader);
    if (c == g_window) g_frame_other = true;
    if (c->g && !c->g->lost && gpu_ready(c)) {
        float pb[4], rc[8];
        char rb[48];
        uint64_t key;
        if (native_ok(c) && plain_smooth(paint, shader) && path_mask(c, path, count, fill, paint)) return;
        if (native_ok(c) && plain_fill(paint, shader) && path_native(c, path, count, fill, paint)) return;
        if (native_ok(c) && shader && round_of(path, count, top(c)->m, rc) && pattern_native(c, 0, 0, 1, 1, rc, paint, shader)) return;
        if (native_ok(c) && path_blended(c, path, count, fill, paint, shader)) return;
        key = kept_key(c, KEPT_PATH, paint, shader, NULL, (const float[]){ (float)fill }, 1, path, (size_t)count * sizeof(float));
        if (kept_draw(c, key)) return;
        path_bounds(path, count, pb);
        why(reason(c, paint, shader, "path", rb, sizeof(rb)));
        BASE_DRAWS(pb[0], pb[1], pb[2], pb[3], stroke_pad(paint), paint->blend, key, B.draw_path(user, c->soft, path, count, fill, paint, shader));
        return;
    }
    B.draw_path(user, c->soft, path, count, fill, paint, shader);
}

/* ------------------------------------------------------------------------------------------------------ bitmaps */

typedef struct gbitmap {
    uint32_t id, version;
    GLuint tex;
    int w, h, filter, tile;                  /* (what is past its edges: MEGLER_GFX_TILE_*) */
    size_t bytes;
    long long used;
} gbitmap;

#define BITMAPS 512
static gbitmap g_bitmaps[BITMAPS];
#define BITMAP_BUDGET ((size_t)64 << 20)

static gbitmap *bitmap_of(const megler_gfx_image *im)
{
    gbitmap *b = NULL, *oldest;
    int i;
    for (i = 0; i < BITMAPS; i++) {
        if (g_bitmaps[i].id == im->id && g_bitmaps[i].tex) {
            b = &g_bitmaps[i];
            break;
        }
    }
    if (b && b->version == im->version && b->w == im->width && b->h == im->height) {
        b->used = now_us();
        return b;
    }
    batch_flush();
    if (!b) {
        for (i = 0; i < BITMAPS && !b; i++)
            if (!g_bitmaps[i].tex) b = &g_bitmaps[i];
        /* (Over the budget, or no room: the least used lately goes, as often as needed.) */
        while (!b || g_bitmap_bytes + (size_t)im->width * (size_t)im->height * 4 > BITMAP_BUDGET) {
            oldest = NULL;
            for (i = 0; i < BITMAPS; i++)
                if (g_bitmaps[i].tex && &g_bitmaps[i] != b && (!oldest || g_bitmaps[i].used < oldest->used)) oldest = &g_bitmaps[i];
            if (!oldest) break;
            p_glDeleteTextures(1, &oldest->tex);
            g_bitmap_bytes -= oldest->bytes;
            memset(oldest, 0, sizeof(*oldest));
            if (!b) b = oldest;
        }
        if (!b) return NULL;
    }
    st_forget();
    if (!b->tex || b->w != im->width || b->h != im->height) {
        if (b->tex) {
            p_glDeleteTextures(1, &b->tex);
            g_bitmap_bytes -= b->bytes;
        }
        p_glGenTextures(1, &b->tex);
        p_glBindTexture(GL_TEXTURE_2D, b->tex);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        b->filter = GL_NEAREST;
        b->tile = MEGLER_GFX_TILE_CLAMP;
        p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, im->width, im->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        b->w = im->width;
        b->h = im->height;
        b->bytes = (size_t)im->width * (size_t)im->height * 4;
        g_bitmap_bytes += b->bytes;
    }
    p_glBindTexture(GL_TEXTURE_2D, b->tex);
    step_begin();
    if (im->stride == im->width * 4) {
        p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, im->width, im->height, GL_RGBA, GL_UNSIGNED_BYTE, im->pixels);
    } else {
        uint8_t *r = rows_buf((size_t)im->width * (size_t)im->height * 4);
        int y;
        if (!r) return NULL;
        for (y = 0; y < im->height; y++) memcpy(r + (size_t)y * (size_t)im->width * 4, (const uint8_t *)im->pixels + (size_t)y * (size_t)im->stride, (size_t)im->width * 4);
        p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, im->width, im->height, GL_RGBA, GL_UNSIGNED_BYTE, r);
    }
    step_end(P_UPLOAD);
    st_forget();
    b->id = im->id;
    b->version = im->version;
    b->used = now_us();
    g_said.bitmaps_made++;
    return b;
}

/*
 * The bitmaps gone since the last frame: any thread says so, the collector's among them, while the render thread draws from the textures.
 * Theirs go as that thread has shown its frame (gone_settle). (Deleted here only where the context was current -- never, with a render
 * thread: each such texture stayed for good.)
 */
static uint32_t *g_gone;
static int g_ngone, g_gone_cap;

static void MEGLER_CB w_bitmap_gone(void *user, uint32_t id)
{
    if (g_ctx != EGL_NO_CONTEXT) {
        pthread_mutex_lock(&g_gone_lock);
        if (g_ngone == g_gone_cap) {
            uint32_t *more = (uint32_t *)realloc(g_gone, (size_t)(g_gone_cap * 2 + 256) * sizeof(*more));
            if (more) {
                g_gone = more;
                g_gone_cap = g_gone_cap * 2 + 256;
            }
        }
        if (g_ngone < g_gone_cap) g_gone[g_ngone++] = id;
        pthread_mutex_unlock(&g_gone_lock);
    }
    if (B.bitmap_gone) B.bitmap_gone(user, id);
}

/* The phone is short of memory: what no frame of the last second drew goes, between two frames. */
static volatile int g_trim;
static void MEGLER_CB trim_now(void *user);
void player_gpu_trim(void)
{
    g_trim = 1;
    megler_between_frames(trim_now, NULL);
}

static void trim(void)
{
    const long long old = now_us() - 1000000;
    const size_t before = g_bitmap_bytes + g_kept_bytes;
    int i;
    for (i = 0; i < BITMAPS; i++) {
        if (!g_bitmaps[i].tex || g_bitmaps[i].used >= old) continue;
        p_glDeleteTextures(1, &g_bitmaps[i].tex);
        g_bitmap_bytes -= g_bitmaps[i].bytes;
        memset(&g_bitmaps[i], 0, sizeof(g_bitmaps[i]));
    }
    for (i = 0; i < KEPT; i++)
        if (g_kept[i].key && g_kept[i].used < old) kept_drop(&g_kept[i]);
    for (i = 0; i < 2; i++)
        if (g_blur[i].t.fbo && g_blur[i].used < old) blur_forget(&g_blur[i]);
    pool_trim(old);
    player_log("gpu: the phone is short of memory: %.1f MB of pictures given back, %.1f kept", (double)(before - g_bitmap_bytes - g_kept_bytes) / 1048576,
               (double)(g_bitmap_bytes + g_kept_bytes) / 1048576);
    st_forget();
}

/* What other threads let go of, deleted: with the context current, between two frames. */
static void gone_settle(void)
{
    int i, k;
    if (__sync_lock_test_and_set(&g_trim, 0)) trim();
    if (!g_ngone && !g_ngone_targets) return;
    pthread_mutex_lock(&g_gone_lock);
    for (i = 0; i < g_ngone_targets; i++) target_free(&g_gone_targets[i]);
    g_ngone_targets = 0;
    for (i = 0; i < BITMAPS; i++) {
        if (!g_bitmaps[i].tex) continue;
        for (k = 0; k < g_ngone && g_gone[k] != g_bitmaps[i].id; k++) { }
        if (k == g_ngone) continue;
        p_glDeleteTextures(1, &g_bitmaps[i].tex);
        g_bitmap_bytes -= g_bitmaps[i].bytes;
        memset(&g_bitmaps[i], 0, sizeof(g_bitmaps[i]));
        g_said.bitmaps_gone++;
    }
    g_ngone = 0;
    pthread_mutex_unlock(&g_gone_lock);
    st_forget();
}

/* (An app that draws nothing just now, one out of sight among them, has no frame for the trim to wait for.) */
static void MEGLER_CB trim_now(void *user)
{
    (void)user;
    pthread_mutex_lock(&g_lock);
    if (g_ctx != EGL_NO_CONTEXT && current()) gone_settle();
    pthread_mutex_unlock(&g_lock);
}

/* A bitmap's texture read so from now on: between its pixels or not, and past its edges by the tile. */
static void bitmap_read(gbitmap *b, int filter, int tile)
{
    if (b->filter == filter && b->tile == tile) return;
    batch_flush();
    st_tex(b->tex);
    if (b->filter != filter) {
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        b->filter = filter;
    }
    if (b->tile != tile) {
        const GLint past = tile == MEGLER_GFX_TILE_REPEAT ? GL_REPEAT : tile == MEGLER_GFX_TILE_MIRROR ? GL_MIRRORED_REPEAT : GL_CLAMP_TO_EDGE;
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, past);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, past);
        b->tile = tile;
    }
}

/* Whether a texture of that size may be repeated: OpenGL ES 2.0 does it for powers of two, and for any with an extension. */
static bool pattern_repeats(int w, int h)
{
    static int any = -1;
    if (!(w & (w - 1)) && !(h & (h - 1))) return true;
    if (any < 0) {
        const char *has = (const char *)p_glGetString(GL_EXTENSIONS), *is = (const char *)p_glGetString(GL_VERSION);
        any = (has && strstr(has, "GL_OES_texture_npot")) || (is && strstr(is, "OpenGL ES 3"));
        if (!any) player_log("gpu: a picture is repeated only in powers of two here: patterns are drawn by the processor");
    }
    return any;
}

/*
 * A shape filled with a picture (Android's BitmapShader, shaders.c's): a rectangle, or an upright one with round corners -- a circle is one -- given as `rc` (gstate.rc), its edge smoothed by the
 * programs as a clip's is. The processor drew them: a face made round once and kept (kept_draw), but what is too large to keep at every frame anew. WhatsApp's chats have such a one behind them, the
 * whole screen in a small picture repeated: 80 ms of each frame on a BlackBerry Passport. False: not such a one, the processor's.
 */
static bool pattern_native(gcan *c, float l, float t, float r, float b, const float *rc, const megler_gfx_paint *p, void *shader)
{
    gstate *s = top(c);
    const float *m = s->m;
    const bool tint = p->filter_mode == MEGLER_GFX_BLEND_SRC_IN && !p->filter_matrix, upright = m[1] == 0 && m[3] == 0;
    const double det = (double)m[0] * m[4] - (double)m[1] * m[3];
    const float alpha = (float)((p->color >> 24) & 255) / 255.0f;
    gfilter through = { FILTER_NONE, { 0 } };
    player_bitmap_shader is;
    megler_gfx_image im;
    gbitmap *of;
    double u[4], v[4], lu = 1e30, lv = 1e30;
    float pos[8], uv[8], col[4] = { 1, 1, 1, alpha }, *to;
    bool cut = false;
    int i;
    if (p->style != MEGLER_GFX_FILL || p->blend != MEGLER_GFX_BLEND_SRC_OVER || p->shadow_radius > 0 || (rc && (!upright || !g_round_ok)) || !player_shader_bitmap(shader, &is) ||
        !player_shader_image(shader, &im) || im.width > 4096 || im.height > 4096 || !(tint || filter_of(p, &through)) || (is.tile != MEGLER_GFX_TILE_CLAMP && !pattern_repeats(im.width, im.height)))
        return false;
    if (!(fabs(det) > 1e-30)) return true;
    if (upright) {
        /* (On the pixels it fills, or touches where its edge is smoothed; no more of them than the clip has: a pattern may be asked for without end.) */
        float at[4];
        int box[4];
        rect_mapped(m, l, t, r, b, at);
        for (i = 0; i < 4; i++) box[i] = (int)(rc ? (i < 2 ? floorf(rc[i] - rc[2 + i]) : ceilf(rc[i - 2] + rc[i])) : ceilf(at[i] - 0.5f));
        box_and(box, s->clip);
        if (box[2] <= box[0] || box[3] <= box[1]) return true;
        for (i = 0; i < 4; i++) {
            const float X = (float)box[i & 1 ? 2 : 0], Y = (float)box[i & 2 ? 3 : 1];
            to_gl(c, X, Y, pos + 2 * i);
            u[i] = (X - m[2]) / m[0], v[i] = (Y - m[5]) / m[4];
        }
    } else {
        quad_mapped(c, m, l, t, r, b, pos);
        for (i = 0; i < 4; i++) u[i] = i & 1 ? r : l, v[i] = i & 2 ? b : t;
    }
    for (i = 0; i < 4; i++) {
        const double x = u[i], y = v[i];
        u[i] = (is.inv[0] * x + is.inv[1] * y + is.inv[2]) / im.width;
        v[i] = (is.inv[3] * x + is.inv[4] * y + is.inv[5]) / im.height;
        lu = fmin(lu, u[i]), lv = fmin(lv, v[i]);
    }
    /* (From the first of the repeats it shows.) */
    if (is.tile != MEGLER_GFX_TILE_CLAMP) {
        lu = 2 * floor(lu / 2), lv = 2 * floor(lv / 2);
        for (i = 0; i < 4; i++) u[i] -= lu, v[i] -= lv;
    }
    for (i = 0; i < 4; i++) {
        if (!(fabs(u[i]) < 500 && fabs(v[i]) < 500)) return false;
        uv[2 * i] = (float)u[i], uv[2 * i + 1] = (float)v[i];
    }
    if (!(of = bitmap_of(&im))) return false;
    bitmap_read(of, GL_LINEAR, is.tile);
    if (tint) {
        premul(p->filter_color, col);
        for (i = 0; i < 4; i++) col[i] *= alpha;
    }
    if (rc && !(s->rounded && !memcmp(s->rc, rc, sizeof(s->rc)))) {
        /* (A clip with round corners of its own is the stencil's meanwhile, as where one is within another.) */
        if (s->rounded) round_solid(c);
        s->rounded = cut = true;
        memcpy(s->rc, rc, sizeof(s->rc));
    }
    if (through.kind) {
        if (s->complex) clip_make(c);
        bind(c, s->clip);
        if (s->complex) st_stencil(1);
        if (s->rounded) st_round(s->rc);
        st_blend(1);
        draw_filtered(of->tex, pos, uv, alpha, &through);
    } else {
        g_kind = tint ? K_TINTED : K_BITMAP;
        if ((to = room(c, tint ? g_prog_pattern_tint : g_prog_pattern, of->tex, 1, 6)) != NULL) quad_vtx(to, pos, uv, col, NULL, 1);
    }
    if (cut) s->rounded = false;
    g_said.native++;
    return true;
}

/* A round rectangle of the drawing's as the programs cut one (gstate.rc): upright, its corners quarters of circles in pixels. */
static bool round_shape(gcan *c, float l, float t, float r, float b, float rx, float ry, float *rc)
{
    const float *m = top(c)->m;
    float at[4], q;
    int i;
    if (m[1] != 0 || m[3] != 0 || !(r > l) || !(b > t)) return false;
    rect_mapped(m, l, t, r, b, at);
    rc[0] = (at[0] + at[2]) / 2, rc[1] = (at[1] + at[3]) / 2, rc[2] = (at[2] - at[0]) / 2, rc[3] = (at[3] - at[1]) / 2;
    rx = fminf(fabsf(rx * m[0]), rc[2]), ry = fminf(fabsf(ry * m[4]), rc[3]);
    if (fabsf(rx - ry) > 0.25f) return false;
    q = fminf((rx + ry) / 2, fminf(rc[2], rc[3]));
    for (i = 4; i < 8; i++) rc[i] = q;
    return true;
}

static void MEGLER_CB w_draw_bitmap(void *user, void *canvas, const megler_gfx_image *im, const float *src, const float *dst, const megler_gfx_paint *paint)
{
    gcan *c = C;
    const uint32_t how[4] = { im->id, im->version, (uint32_t)im->width, (uint32_t)im->height };
    sig_add(c, SIG_BITMAP, how, sizeof(how));
    if (src) sig_add(c, SIG_BITMAP, src, 4 * sizeof(float));
    if (dst) sig_add(c, SIG_BITMAP, dst, 4 * sizeof(float));
    sig_paint(c, paint, NULL);
    if (c == g_window) g_frame_other = true;
    if (c->g && !c->g->lost && gpu_ready(c)) {
        bool tint = paint->filter_mode == MEGLER_GFX_BLEND_SRC_IN && !paint->filter_matrix;
        gfilter through = { FILTER_NONE, { 0 } };
        char rb[48];
        if (native_ok(c) && im && im->pixels && im->width > 0 && im->height > 0 && im->width <= 4096 && im->height <= 4096 &&
            paint->blend == MEGLER_GFX_BLEND_SRC_OVER && (tint || filter_of(paint, &through)) && paint->shadow_radius <= 0) {
            gstate *s = top(c);
            gbitmap *b = bitmap_of(im);
            if (b) {
                float pos[8], uv[8], col[4], ex[4] = { tint ? 1.0f : 0.0f, 0, 0, 0 }, *v;
                int filter = (paint->flags & MEGLER_GFX_FILTER_BITMAP) ? GL_LINEAR : GL_NEAREST;
                bitmap_read(b, filter, MEGLER_GFX_TILE_CLAMP);
                quad_mapped(c, s->m, dst[0], dst[1], dst[2], dst[3], pos);
                uv[0] = src[0] / im->width, uv[1] = src[1] / im->height, uv[2] = src[2] / im->width, uv[3] = src[1] / im->height;
                uv[4] = src[0] / im->width, uv[5] = src[3] / im->height, uv[6] = src[2] / im->width, uv[7] = src[3] / im->height;
                if (tint) {
                    premul(paint->filter_color, col);
                    /* (The paint's alpha with it, as base's.) */
                    {
                        float a = (float)((paint->color >> 24) & 255) / 255.0f;
                        col[0] *= a, col[1] *= a, col[2] *= a, col[3] *= a;
                    }
                } else {
                    col[0] = col[1] = col[2] = 1;
                    col[3] = (float)((paint->color >> 24) & 255) / 255.0f;
                }
                if (through.kind) {
                    /* (By a program of its own, whose numbers no batch has: drawn at once, within the clip.) */
                    if (s->complex) clip_make(c);
                    bind(c, s->clip);
                    if (s->complex) st_stencil(1);
                    if (s->rounded) st_round(s->rc);
                    st_blend(1);
                    draw_filtered(b->tex, pos, uv, (float)((paint->color >> 24) & 255) / 255.0f, &through);
                    g_said.native++;
                    return;
                }
                g_kind = tint ? K_TINTED : K_BITMAP;
                g_said.native++;
                if (s->m[1] == 0 && s->m[3] == 0) {
                    rect_cut(c, b->tex, s->m[0] * dst[0] + s->m[2], s->m[4] * dst[1] + s->m[5], s->m[0] * dst[2] + s->m[2], s->m[4] * dst[3] + s->m[5], uv[0],
                             uv[1], uv[2], uv[5], col, ex, 1);
                    return;
                }
                if ((v = room(c, tint ? g_prog_tint : g_prog_tex, b->tex, 1, 6)) != NULL) quad_vtx(v, pos, uv, col, ex, 1);
                return;
            }
        }
        {
            /* (Kept as the others are, by the picture's number and version: Facebook Lite's icons have a shadow each, some twenty-five of them a frame, and each was drawn and put into a texture every time.) */
            const uint32_t which[2] = { im ? im->id : 0, im ? im->version : 0 };
            const float at[8] = { src[0], src[1], src[2], src[3], dst[0], dst[1], dst[2], dst[3] };
            const uint64_t key = which[0] ? kept_key(c, KEPT_BITMAP, paint, NULL, NULL, at, 8, which, sizeof(which)) : 0;
            if (kept_draw(c, key)) return;
            why(reason(c, paint, NULL, "bitmap", rb, sizeof(rb)));
            BASE_DRAWS(dst[0], dst[1], dst[2], dst[3], stroke_pad(paint), paint->blend, key, B.draw_bitmap(user, c->soft, im, src, dst, paint));
        }
        return;
    }
    B.draw_bitmap(user, c->soft, im, src, dst, paint);
}

/* -------------------------------------------------------------------------------------------------------- text */

/*
 * The glyphs' masks, in an atlas of alpha (rows of glyphs, shelf by shelf); emptied when full or when gfx.c's masks go. Its lower half has the paths' (path_mask),
 * by shelves of its own: what is drawn of the two is one batch.
 */
#define ATLAS 1024
#define ATLAS_ROWS 2048
static GLuint g_atlas;
static unsigned g_atlas_gen;
static int g_shelf_x, g_shelf_y, g_shelf_h;
typedef struct gglyph {
    const void *key;
    int x, y;
} gglyph;
#define GLYPHS 4096
static gglyph g_glyphs[GLYPHS];
static int g_nglyphs;

static void atlas_empty(void)
{
    g_shelf_x = g_shelf_y = g_shelf_h = 0;
    g_nglyphs = 0;
    memset(g_glyphs, 0, sizeof(g_glyphs));
}

static gglyph *glyph_find(const void *key)
{
    unsigned h = (unsigned)((uintptr_t)key >> 4) * 2654435761u, i;
    for (i = 0; i < GLYPHS; i++) {
        gglyph *g = &g_glyphs[(h + i) & (GLYPHS - 1)];
        if (!g->key || g->key == key) return g;
    }
    return NULL;
}

/* The paths' masks: each known by all that says how it looks (path_mask), and where it is in the atlas and from the whole pixel the matrix moves by. */
typedef struct gmask {
    uint64_t key;                            /* 0: none */
    short x, y, w, h;
    int left, top;
} gmask;
#define MASKS 2048
static gmask g_masks[MASKS];
static int g_nmasks, g_mask_x, g_mask_y = ATLAS, g_mask_h;

static void masks_empty(void)
{
    g_mask_x = g_mask_h = g_nmasks = 0;
    g_mask_y = ATLAS;
    memset(g_masks, 0, sizeof(g_masks));
}

static gmask *mask_find(uint64_t key)
{
    unsigned h = (unsigned)(key >> 20), i;
    for (i = 0;; i++) {
        gmask *g = &g_masks[(h + i) & (MASKS - 1)];
        if (!g->key || g->key == key) return g;
    }
}

static void atlas_ready(void)
{
    if (!g_atlas) {
        batch_flush();
        p_glGenTextures(1, &g_atlas);
        /* (On texture unit 1, there for good: the drawings' program reads the glyphs there, bitmaps on unit 0.) */
        p_glActiveTexture(GL_TEXTURE1);
        p_glBindTexture(GL_TEXTURE_2D, g_atlas);
        p_glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, ATLAS, ATLAS_ROWS, 0, GL_ALPHA, GL_UNSIGNED_BYTE, NULL);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        p_glActiveTexture(GL_TEXTURE0);
        st_forget();
        atlas_empty();
        masks_empty();
    }
}

/*
 * What an app nobody sees holds of the graphics processor's memory (hidden.c says when): the bitmaps' textures, base's drawings kept, the atlas, the layers' pictures -- one of the
 * canvas's size for each layer within a layer there ever was --, the window's own picture and the stencil; and the canvas's memory, which base draws a part into only for the
 * GPU to take it from there. All of it is made again by who next draws with it. What stays are the window's two buffers, the last picture shown in one of them: the home
 * screen's card shows it, and the window until its first frame after.
 */
static void MEGLER_CB hidden_give(void *user)
{
    const long long t0 = now_us();
    size_t pictures = 0, own = 0, screen;
    gcan *c;
    int i, layers = 0;
    (void)user;
    pthread_mutex_lock(&g_lock);
    c = g_window;
    if (!player_is_hidden() || g_ctx == EGL_NO_CONTEXT || !current()) {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    batch_flush();
    rec_run_all();
    tiling_end();
    __sync_lock_test_and_set(&g_trim, 0);
    gone_settle();
    pictures = g_bitmap_bytes + g_kept_bytes;
    for (i = 0; i < BITMAPS; i++)
        if (g_bitmaps[i].tex) p_glDeleteTextures(1, &g_bitmaps[i].tex);
    memset(g_bitmaps, 0, sizeof(g_bitmaps));
    g_bitmap_bytes = 0;
    for (i = 0; i < KEPT; i++)
        if (g_kept[i].key) kept_drop(&g_kept[i]);
    for (i = 0; i < 2; i++) blur_forget(&g_blur[i]);
    if (g_atlas) {
        p_glDeleteTextures(1, &g_atlas);
        g_atlas = 0;
        atlas_empty();
        masks_empty();
        pictures += ATLAS * ATLAS_ROWS;
    }
    if (c && c->g && !c->g->depth && !c->g->lost && c->g->pic.fbo) {
        screen = (size_t)c->w * (size_t)c->h * 4;
        own = pool_bytes();
        layers = pool_trim(now_us() + 1);
        own -= pool_bytes();
        target_free(&c->g->pic);
        rec_drop();
        for (i = 0; i < REC_LISTS; i++) {
            free(g_rec[i].w);
            g_rec[i].w = NULL;
            g_rec[i].cap = 0;
        }
        g_tile_fbo = 0;
        p_glDeleteRenderbuffers(1, &g_stencil);
        g_stencil = 0;
        own += screen + screen / (g_stencil_packed ? 1 : 4) + px_forget(c);
    }
    free(g_rows);
    g_rows = NULL;
    g_rows_cap = 0;
    st_forget();
    p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    p_glFinish();
    st_forget();
    pthread_mutex_unlock(&g_lock);
    player_log("gpu: out of sight: %.1f MB of pictures given back, and %.1f of the window's own and of %d layers', in %d ms", (double)pictures / 1048576, (double)own / 1048576, layers,
               (int)((now_us() - t0) / 1000));
}

bool player_gpu_give(void) { return megler_between_frames(hidden_give, NULL); }

#define MASK_SIDE 720
#define MASK_AREA (192 * 1024)

/*
 * A path in a colour, its edges smooth: filled, stroked, or both. Its mask is made by the processor once (raster.c), to a quarter of a pixel, and is one more
 * glyph of the atlas from then on: an app's icons are the same from frame to frame, and each was two passes of the stencil and a batch's end before. One that
 * changes as it is drawn -- a spinner's arc -- is made anew each time, some hundredths of a millisecond for an icon's size. False: too large, not to be made.
 */
static bool path_mask(gcan *c, const float *path, int count, int fill, const megler_gfx_paint *paint)
{
    static int off = -1;
    gstate *s = top(c);
    const float x = s->m[2], y = s->m[5];
    float m[6], b[4], col[4];
    int px = (int)floorf(x), py = (int)floorf(y), qx = (int)((x - (float)px) * 4 + 0.5f), qy = (int)((y - (float)py) * 4 + 0.5f), box[4], w, h;
    const bool line = paint->style != MEGLER_GFX_FILL;
    const int how[6] = { count, fill, paint->style, line ? paint->cap : 0, line ? paint->join : 0, 0 };
    uint64_t key = 0xCBF29CE484222325ull;
    gmask *g;
    if (off < 0) {
        struct stat st;
        off = stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-stencil-paths", &st) == 0;
    }
    if (off || !(fabsf(x) < 100000) || !(fabsf(y) < 100000)) return false;
    if (qx == 4) qx = 0, px++;
    if (qy == 4) qy = 0, py++;
    memcpy(m, s->m, sizeof(m));
    m[2] = (float)qx / 4;
    m[5] = (float)qy / 4;
    player_raster_bounds(path, count, paint, m, b);
    if (!(b[0] > -100000 && b[1] > -100000 && b[2] < 100000 && b[3] < 100000)) return false;
    box[0] = (int)floorf(b[0]), box[1] = (int)floorf(b[1]), box[2] = (int)ceilf(b[2]), box[3] = (int)ceilf(b[3]);
    w = box[2] - box[0];
    h = box[3] - box[1];
    if (w <= 0 || h <= 0) return true;
    if (box[0] + px >= s->clip[2] || box[2] + px <= s->clip[0] || box[1] + py >= s->clip[3] || box[3] + py <= s->clip[1]) return true;
    if (w > MASK_SIDE || h > MASK_SIDE || w * h > MASK_AREA) return false;
    key = mix(key, how, sizeof(how));
    key = mix(key, m, sizeof(m));
    if (line) key = mix(mix(key, &paint->stroke_width, sizeof(float)), &paint->miter_limit, sizeof(float));
    key = mix(key, path, (size_t)count * sizeof(float));
    if (!key) key = 1;
    atlas_ready();
    g = mask_find(key);
    if (!g->key) {
        uint8_t *r;
        bool made;
        if (g_mask_x + w + 1 > ATLAS) g_mask_x = 0, g_mask_y += g_mask_h + 1, g_mask_h = 0;
        if (g_mask_y + h + 1 > ATLAS_ROWS || g_nmasks > MASKS * 3 / 4) {
            /* (Full: begun again, what is drawn from it drawn first.) */
            batch_flush();
            rec_run_all();
            masks_empty();
            g = mask_find(key);
        }
        if (!(r = rows_buf((size_t)w * (size_t)h))) return false;
        memset(r, 0, (size_t)w * (size_t)h);
        made = player_raster_mask(path, count, fill, paint, m, box, r, w);
        if (!made) return false;
        g->key = key;
        g->x = (short)g_mask_x, g->y = (short)g_mask_y, g->w = (short)w, g->h = (short)h;
        g->left = box[0], g->top = box[1];
        g_nmasks++;
        g_mask_x += w + 1;
        if (h > g_mask_h) g_mask_h = h;
        p_glActiveTexture(GL_TEXTURE1);
        step_begin();
        p_glTexSubImage2D(GL_TEXTURE_2D, 0, g->x, g->y, w, h, GL_ALPHA, GL_UNSIGNED_BYTE, r);
        step_end(P_UPLOAD);
        p_glActiveTexture(GL_TEXTURE0);
        g_said.masks_made++;
    }
    premul(paint->color, col);
    g_kind = K_GLYPH;
    g_said.native++;
    rect_cut(c, 0, (float)(g->left + px), (float)(g->top + py), (float)(g->left + px + g->w), (float)(g->top + py + g->h), (float)g->x / ATLAS, (float)g->y / ATLAS_ROWS,
             (float)(g->x + g->w) / ATLAS, (float)(g->y + g->h) / ATLAS_ROWS, col, NULL, 1);
    return true;
}

/* A run's glyphs: their quads (pixels, uv), drawn once all are in the atlas; and its pictures (emoji), textures as bitmaps are. */
typedef struct text_run {
    gcan *c;
    float *q;                                /* per glyph: x0, y0, x1, y1, u0, v0, u1, v1 */
    int n, cap;
    bool failed;
    struct { GLuint tex; int x, y, w, h; } pics[32];
    int npics;
} text_run;

static void picture_put(void *user, const megler_gfx_image *im, int px, int py)
{
    text_run *t = (text_run *)user;
    gbitmap *b;
    if (t->failed) return;
    if (t->npics == 32 || !(b = bitmap_of(im))) {
        t->failed = true;
        return;
    }
    t->pics[t->npics].tex = b->tex;
    t->pics[t->npics].x = px;
    t->pics[t->npics].y = py;
    t->pics[t->npics].w = im->width;
    t->pics[t->npics++].h = im->height;
}

static void glyph_put(void *user, const void *key, unsigned gen, const uint8_t *mask, int w, int h, int pitch, int px, int py)
{
    text_run *t = (text_run *)user;
    gglyph *g;
    float *q;
    if (t->failed || w <= 0 || h <= 0) return;
    if (w > 256 || h > 256) {
        t->failed = true;
        return;
    }
    if (gen != g_atlas_gen) {
        batch_flush();
        rec_run_all();
        atlas_empty();
        g_atlas_gen = gen;
    }
    g = glyph_find(key);
    if (!g || g_nglyphs > GLYPHS * 3 / 4) {
        batch_flush();
        rec_run_all();
        atlas_empty();
        t->failed = t->n > 0;            /* (the run's glyphs before this one are gone from the atlas: base draws it) */
        if (t->failed) return;
        g = glyph_find(key);
    }
    if (!g->key) {
        if (g_shelf_x + w + 1 > ATLAS) {
            g_shelf_x = 0;
            g_shelf_y += g_shelf_h + 1;
            g_shelf_h = 0;
        }
        if (g_shelf_y + h + 1 > ATLAS) {
            /* (Full: begun again, and this run drawn by base: its glyphs before this one are gone from it.) */
            batch_flush();
            rec_run_all();
            atlas_empty();
            t->failed = true;
            return;
        }
        g->key = key;
        g->x = g_shelf_x;
        g->y = g_shelf_y;
        g_shelf_x += w + 1;
        if (h > g_shelf_h) g_shelf_h = h;
        g_nglyphs++;
        {
            uint8_t *r = rows_buf((size_t)w * (size_t)h);
            int y;
            if (!r) {
                t->failed = true;
                return;
            }
            for (y = 0; y < h; y++) memcpy(r + (size_t)y * (size_t)w, mask + (size_t)y * (size_t)pitch, (size_t)w);
            /* (Added where nothing of the atlas in use is: a batch that draws from it need not be flushed. On unit 1.) */
            p_glActiveTexture(GL_TEXTURE1);
            step_begin();
            p_glTexSubImage2D(GL_TEXTURE_2D, 0, g->x, g->y, w, h, GL_ALPHA, GL_UNSIGNED_BYTE, r);
            step_end(P_UPLOAD);
            p_glActiveTexture(GL_TEXTURE0);
        }
        g_said.glyphs_made++;
    }
    if (t->n == t->cap) {
        int cap = t->cap * 2 + 32;
        float *grown = (float *)realloc(t->q, sizeof(float) * 8 * (size_t)cap);
        if (!grown) {
            t->failed = true;
            return;
        }
        t->q = grown;
        t->cap = cap;
    }
    q = t->q + 8 * t->n++;
    q[0] = (float)px, q[1] = (float)py, q[2] = (float)(px + w), q[3] = (float)(py + h);
    q[4] = (float)g->x / ATLAS, q[5] = (float)g->y / ATLAS_ROWS, q[6] = (float)(g->x + w) / ATLAS, q[7] = (float)(g->y + h) / ATLAS_ROWS;
}

static bool text_native(gcan *c, const uint16_t *text, int count, float x, float y, const megler_gfx_paint *paint, void *tf, void *shader)
{
    text_run t;
    gstate *s = top(c);
    float col[4], *v;
    bool ok;
    int i;
    if (shader || paint->blend != MEGLER_GFX_BLEND_SRC_OVER || paint->filter_mode >= 0 || paint->filter_matrix || paint->shadow_radius > 0) return false;
    atlas_ready();
    memset(&t, 0, sizeof(t));
    t.c = c;
    premul(paint->color, col);
    ok = player_gfx_text_masks(text, count, x, y, paint, tf, s->m, glyph_put, picture_put, &t);
    (void)v;
    if (ok && !t.failed && t.n) {
        g_kind = K_GLYPH;
        for (i = 0; i < t.n; i++) {
            const float *q = t.q + 8 * i;
            rect_cut(c, 0, q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7], col, NULL, 1);
        }
        g_said.native++;
    }
    if (ok && !t.failed && t.npics) {
        col[0] = col[1] = col[2] = 1;
        col[3] = (float)((paint->color >> 24) & 255) / 255.0f;
        g_kind = K_BITMAP;
        for (i = 0; i < t.npics; i++)
            rect_cut(c, t.pics[i].tex, (float)t.pics[i].x, (float)t.pics[i].y, (float)(t.pics[i].x + t.pics[i].w), (float)(t.pics[i].y + t.pics[i].h), 0, 0, 1, 1, col, NULL, 1);
        g_said.native++;
    }
    free(t.q);
    return ok && !t.failed;
}

static void MEGLER_CB w_draw_text(void *user, void *canvas, const uint16_t *text, int count, float x, float y, const megler_gfx_paint *paint, void *tf,
                                  void *shader)
{
    gcan *c = C;
    const float how[3] = { (float)count, x, y };
    sig_add(c, SIG_TEXT, how, sizeof(how));
    sig_add(c, SIG_TEXT, &tf, sizeof(tf));
    sig_add(c, SIG_TEXT, text, (size_t)count * sizeof(*text));
    sig_paint(c, paint, shader);
    if (c == g_window) g_frame_other = true;
    if (c->g && !c->g->lost && gpu_ready(c)) {
        float w, size = paint->text_size, l, r, pad;
        char rb[48];
        gstate *s = top(c);
        uint64_t key;
        if (native_ok(c) && text_native(c, text, count, x, y, paint, tf, shader)) return;
        key = kept_key(c, KEPT_TEXT, paint, shader, tf, (const float[]){ x, y }, 2, text, (size_t)count * sizeof(*text));
        if (kept_draw(c, key)) return;
        why(reason(c, paint, shader, s->m[1] != 0 || s->m[3] != 0 || s->m[0] != s->m[4] ? "text-turned" : "text", rb, sizeof(rb)));
        w = B.text_measure ? B.text_measure(user, text, count, paint, tf) : size * (float)count;
        l = paint->text_align == MEGLER_GFX_ALIGN_CENTER ? x - w / 2 : paint->text_align == MEGLER_GFX_ALIGN_RIGHT ? x - w : x;
        r = l + w;
        pad = stroke_pad(paint) + size * 0.3f + fabsf(paint->text_skew_x) * size;
        BASE_DRAWS(l, y - size * 1.3f, r, y + size * 0.6f, pad, paint->blend, key, B.draw_text(user, c->soft, text, count, x, y, paint, tf, shader));
        return;
    }
    B.draw_text(user, c->soft, text, count, x, y, paint, tf, shader);
}

/* --------------------------------------------------------------------------------------------- the rest of it */

/* ------------------------------------------------------------------------------------------------------- videos */

/*
 * A decoder's pictures (video.c), drawn in a view's place: among the views, a texture as it lies in the decoder's window's buffer; or, once a view has drawn it
 * STILL times in the same place, upright, opaque, whole and straight onto the window's picture, as a hole in them, the video's window under it. What is on the
 * screen changes with the views' showing (videos_before, videos_after), whose hole it is: the window is put there, with its newest picture, before the views are
 * shown with the hole, and taken away after they were shown without it.
 */
#define STILL 3
typedef struct gvideo {
    int id;
    int place[4], seen[4];                   /* where it was last drawn, and the most of it the views let through there */
    int still;                               /* showings of the views in a row that had it there */
    int hole[4];                             /* under them: what they leave open */
    bool under, fresh, gone;
    bool drawn, holed;                       /* by the drawing of the views going on: at all; as a hole */
    int now[4], open[4];
} gvideo;
static gvideo g_videos[8];
static bool g_see_through;                   /* the views' window is put over what is under it by its alpha */
static player_vframe *g_drew[2][8];          /* the pictures the views' last two frames drew: the driver may still read them */
static int g_ndrew[2];

static gvideo *video_of(int id)
{
    gvideo *room = NULL;
    int i;
    for (i = 0; i < 8; i++) {
        if (g_videos[i].id == id) return &g_videos[i];
        if (!g_videos[i].id && !room) room = &g_videos[i];
    }
    for (i = 0; i < 8 && !room; i++)
        if (!g_videos[i].under && !g_videos[i].drawn && !g_videos[i].gone) room = &g_videos[i];
    if (!room) return NULL;
    memset(room, 0, sizeof(*room));
    room->id = id;
    return room;
}

static bool box_empty(const int *b) { return b[2] <= b[0] || b[3] <= b[1]; }
static bool boxes_meet(const int *a, const int *b) { return a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3]; }
static bool box_within(const int *in, const int *out) { return box_empty(in) || (in[0] >= out[0] && in[1] >= out[1] && in[2] <= out[2] && in[3] <= out[3]); }

static void box_or(int *box, const int *with)
{
    if (box_empty(box)) {
        memcpy(box, with, 4 * sizeof(int));
        return;
    }
    if (with[0] < box[0]) box[0] = with[0];
    if (with[1] < box[1]) box[1] = with[1];
    if (with[2] > box[2]) box[2] = with[2];
    if (with[3] > box[3]) box[3] = with[3];
}

/* The picture's texture, made at its first drawing. */
static bool video_tex(player_vframe *f)
{
    GLuint t = 0;
    if (f->tex) return true;
    batch_flush();
    p_glGenTextures(1, &t);
    p_glActiveTexture(GL_TEXTURE2);
    p_glBindTexture(GL_TEXTURE_EXTERNAL_OES, t);
    p_glEGLImageTargetTexture2DOES(GL_TEXTURE_EXTERNAL_OES, (GLeglImageOES)f->image);
    p_glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    p_glActiveTexture(GL_TEXTURE0);
    if (p_glGetError() != GL_NO_ERROR) {
        p_glDeleteTextures(1, &t);
        return false;
    }
    f->tex = t;
    return true;
}

static void video_tex_gone(unsigned tex)
{
    const GLuint t = tex;
    p_glDeleteTextures(1, &t);
}

/*
 * The WebView's pages (mg_java_webview.c, mg_java_gl_shares_textures): the render thread draws a page into a texture of its
 * context, and the window's context shares it by name (the two are of one share group, g_shared). texture_frame hands the
 * texture's name over (the id's picture); the views draw it as a bitmap, its rows bottom first as OpenGL has them.
 */
typedef struct gwebview {
    int id;
    GLuint tex;
    int w, h;                                /* the texture's size */
    unsigned version;                        /* each new picture of the id */
} gwebview;
static gwebview g_webviews[8];
static gwebview *webview_of(int id, bool make);
/* The table's own lock: the WebView's render thread hands a picture over (w_texture_frame) while the render thread shows a
   frame (w_present holds g_lock through the swap), and it must not wait for that. */
static pthread_mutex_t g_wv_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * A page in a window of its own (megler_gfx_host.webview_window; Alex Nguyen's idea, and his measures on a Classic): the WebView's render thread draws the page straight into it and
 * swaps, with no texture, no fence and nothing for the views to draw but that they let it be seen. It lies under the views' window, as a video's does (gvideo), all of it where the page is
 * drawn, and what the views' picture is transparent in shows it: so what a view does to a page as it is drawn -- a fade, round corners, a clip of any shape, another view over it -- is right
 * by itself. The views' drawing takes away of what is in their picture there as much as it would have put of the page (w_draw_texture, DST_OUT).
 *
 * What it cannot be: turned, or drawn into anything but the window's own picture (a layer, a bitmap); or over another page, or a film, whose window is under the views already: which of the two
 * lies over the other is the views' order, and one of them among the views is always right. Then the page has to be a texture again: the render thread is given no window for its
 * next frames, the app is asked for one at once, and until it is there the page stays where it was. After some drawings that a window would have done for, it has its window again.
 *
 * Its state is under g_wv_lock: the WebView's render thread asks for the window and says what it drew (w_webview_window, w_webview_window_shown), the views' render thread places it.
 */
#define PAGES 8
#define PAGE_AGAIN 3
typedef struct gpage {
    int id;                                  /* the page's picture id; 0: none */
    screen_window_t win, was;                /* its window, and the one of another size before it, seen until the new one has been drawn into */
    int w, h;                                /* its buffers' size */
    bool direct;                             /* the page's next frame may go into the window */
    bool shown;                              /* its newest picture is the window's, not a texture's */
    int fit;                                 /* drawings in a row that a window would have done for, while it is a texture */
    bool drawn;                              /* by the drawing of the views going on */
    int now[4], open[4];                     /* ... where, and what of it they let through, in the canvas's pixels */
    bool under, placed;                      /* it is seen under the views; it is where it is to be */
    int place[4], hole[4];                   /* ... where it lies, and what the views leave open of it */
    int at[4];                               /* ... in the pixels of the app's window */
    bool whole;                              /* in the drawing going on nothing of the views is left where they let it through: not faded, not cut round */
    int clear[4];                            /* where the views' window, as it was last shown, has nothing but this page to be seen */
} gpage;
static gpage g_pages[PAGES];

static gpage *page_of(int id, bool make)
{
    gpage *room = NULL;
    int i;
    for (i = 0; i < PAGES; i++) {
        if (g_pages[i].id == id) return &g_pages[i];
        if (!g_pages[i].id && !room) room = &g_pages[i];
    }
    if (!make || !room) return NULL;
    memset(room, 0, sizeof(*room));
    room->id = id;
    room->direct = true;
    return room;
}

/* A window of w x h in the app's group for OpenGL ES to draw into, under the views, opaque and not seen yet; `what` it is for. */
static screen_window_t gl_child_window_buffers(int w, int h, int format, int usage, const char *what, int buffers)
{
    const int size[2] = { w, h }, z = UNDER_Z, hidden = 0, untouched = SCREEN_SENSITIVITY_NEVER, opaque = SCREEN_TRANSPARENCY_NONE;
    screen_window_t win = NULL;
    char group[64];
    if (screen_create_window_type(&win, g_player.ctx, SCREEN_CHILD_WINDOW) != 0) {
        player_log("gpu: no window for %s (errno %d)", what, errno);
        return NULL;
    }
    snprintf(group, sizeof(group), "megler-%d", (int)getpid());
    screen_join_window_group(win, group);
    screen_set_window_property_iv(win, SCREEN_PROPERTY_USAGE, &usage);
    screen_set_window_property_iv(win, SCREEN_PROPERTY_FORMAT, &format);
    screen_set_window_property_iv(win, SCREEN_PROPERTY_BUFFER_SIZE, size);
    screen_set_window_property_iv(win, SCREEN_PROPERTY_SOURCE_SIZE, size);
    screen_set_window_property_iv(win, SCREEN_PROPERTY_ZORDER, &z);
    screen_set_window_property_iv(win, SCREEN_PROPERTY_TRANSPARENCY, &opaque);
    screen_set_window_property_iv(win, SCREEN_PROPERTY_SENSITIVITY, &untouched);
    screen_set_window_property_iv(win, SCREEN_PROPERTY_VISIBLE, &hidden);
    if (screen_create_window_buffers(win, buffers) != 0) {
        player_log("gpu: the buffers of a window of %dx%d for %s refused (errno %d)", w, h, what, errno);
        screen_destroy_window(win);
        return NULL;
    }
    player_log("gpu: %s has a window of its own, %dx%d", what, w, h);
    return win;
}

static screen_window_t gl_child_window(int w, int h, int format, int usage, const char *what)
{
    return gl_child_window_buffers(w, h, format, usage, what, 3);
}

static screen_window_t page_window(int w, int h)
{
    /* (With webview-vsync the window is double-buffered: the phone's EGL lets a swap return before the refresh with three buffers.) */
    const int buffers = webview_vsync_on() ? 2 : 3;
    return gl_child_window_buffers(w, h, SCREEN_FORMAT_RGBA8888, SCREEN_USAGE_OPENGL_ES2, "a page", buffers);
}

/* megler_gfx_host.webview_window: the window the page's next frame of width x height is to be drawn into; NULL: a texture. (The WebView's render thread; it has let go of its surface on one of another size.) */
static void *MEGLER_CB w_webview_window(void *user, int id, int width, int height)
{
    gpage *p;
    void *win = NULL;
    (void)user;
    if (g_ctx == EGL_NO_CONTEXT || !g_prog_present_holes || width <= 0 || height <= 0 || width > 4096 || height > 4096) return NULL;
    pthread_mutex_lock(&g_wv_lock);
    p = page_of(id, true);
    if (p && p->direct) {
        if (p->win && (p->w != width || p->h != height)) {
            if (p->was) screen_destroy_window(p->was);
            p->was = p->win;
            p->win = NULL;
        }
        if (!p->win) {
            p->win = page_window(width, height);
            p->w = width;
            p->h = height;
            p->placed = false;
            if (!p->win) p->direct = false;
        }
        win = p->win;
    }
    pthread_mutex_unlock(&g_wv_lock);
    return win;
}

/* megler_gfx_host.webview_window_shown: that frame is in the window. */
static void MEGLER_CB w_webview_window_shown(void *user, int id)
{
    gpage *p;
    gwebview *v;
    (void)user;
    pthread_mutex_lock(&g_wv_lock);
    if ((p = page_of(id, false)) != NULL) p->shown = true;
    if ((v = webview_of(id, false)) != NULL) memset(v, 0, sizeof(*v));      /* (the texture has an older one) */
    pthread_mutex_unlock(&g_wv_lock);
}

/* megler_gfx_host.webview_window_gone: the page is done with, and nothing draws into its window any more. */
static void MEGLER_CB w_webview_window_gone(void *user, int id)
{
    gpage *p;
    (void)user;
    pthread_mutex_lock(&g_wv_lock);
    if ((p = page_of(id, false)) != NULL) {
        if (p->win) screen_destroy_window(p->win);
        if (p->was) screen_destroy_window(p->was);
        memset(p, 0, sizeof(*p));
    }
    pthread_mutex_unlock(&g_wv_lock);
}

static void in_window(const gcan *c, const int *box, int *out);

/* Before the views are shown, `part` of them drawn again: the pages they let be seen are put where they are, the window see-through where there is one. How many. */
static int pages_before(gcan *c, const int *part)
{
    int i, n = 0;
    pthread_mutex_lock(&g_wv_lock);
    for (i = 0; i < PAGES; i++) {
        gpage *p = &g_pages[i];
        int left[4];
        if (!p->id) continue;
        memcpy(left, p->hole, sizeof(left));
        box_and(left, part);
        if (p->drawn) {
            if (!p->under || memcmp(p->place, p->now, sizeof(p->place))) {
                memcpy(p->place, p->now, sizeof(p->place));
                memcpy(p->hole, p->open, sizeof(p->hole));
                p->placed = false;
            } else {
                box_or(p->hole, p->open);
            }
            p->under = true;
        } else if (p->under && !box_empty(left)) {
            /* (Its place was drawn again without it. Where only something else was, it stays as it is.) */
            p->under = false;
        }
        p->drawn = false;
        if (p->under && p->win && !p->placed) {
            const int seen = 1;
            int size[2];
            in_window(c, p->place, p->at);
            size[0] = p->at[2] - p->at[0];
            size[1] = p->at[3] - p->at[1];
            screen_set_window_property_iv(p->win, SCREEN_PROPERTY_POSITION, p->at);
            screen_set_window_property_iv(p->win, SCREEN_PROPERTY_SIZE, size);
            screen_set_window_property_iv(p->win, SCREEN_PROPERTY_VISIBLE, &seen);
            p->placed = true;
        }
        if (p->under) n++;
    }
    pthread_mutex_unlock(&g_wv_lock);
    return n;
}

/* Whether what lies under the views is where it is to be, and nothing of it waits for the views' next picture: videos_before and pages_before have looked. */
static bool settled(void)
{
    bool all = true;
    int i;
    for (i = 0; i < 8; i++) all = all && !g_videos[i].fresh && !g_videos[i].gone;
    pthread_mutex_lock(&g_wv_lock);
    for (i = 0; i < PAGES; i++) {
        const gpage *p = &g_pages[i];
        if (p->id) all = all && p->under == p->placed && !p->was;
    }
    pthread_mutex_unlock(&g_wv_lock);
    return all;
}

/* After they were shown: those they no longer let through are hidden, and a page's window of before its new size goes. */
static void pages_after(void)
{
    const int hidden = 0;
    int i;
    pthread_mutex_lock(&g_wv_lock);
    for (i = 0; i < PAGES; i++) {
        gpage *p = &g_pages[i];
        if (!p->id) continue;
        if (!p->under && p->placed) {
            if (p->win) screen_set_window_property_iv(p->win, SCREEN_PROPERTY_VISIBLE, &hidden);
            p->placed = false;
        }
        if (p->was && (!p->under || (p->shown && p->placed))) {
            screen_destroy_window(p->was);
            p->was = NULL;
        }
    }
    pthread_mutex_unlock(&g_wv_lock);
}

/* The views' window goes: no page is seen under it. */
static void pages_none(void)
{
    int i;
    pthread_mutex_lock(&g_wv_lock);
    for (i = 0; i < PAGES; i++) {
        const int hidden = 0;
        gpage *p = &g_pages[i];
        if (p->win) screen_set_window_property_iv(p->win, SCREEN_PROPERTY_VISIBLE, &hidden);
        if (p->was) screen_destroy_window(p->was);
        p->was = NULL;
        p->under = p->placed = p->drawn = false;
        memset(p->clear, 0, sizeof(p->clear));
    }
    pthread_mutex_unlock(&g_wv_lock);
}

/* Whether a page that this drawing of the views has drawn already is seen under them in some of `box`. (g_wv_lock held.) */
static bool page_drawn_in(const int *box, const gpage *but)
{
    int i;
    for (i = 0; i < PAGES; i++)
        if (&g_pages[i] != but && g_pages[i].id && g_pages[i].drawn && boxes_meet(g_pages[i].now, box)) return true;
    return false;
}

/*
 * Whether a window under the views could be what is drawn here: upright, straight into the window's own picture, in one place, and nothing that has a window drawn before it there. That place,
 * in the canvas's pixels, goes to `box`. (g_wv_lock held.)
 */
static bool page_fits(gcan *c, const gpage *p, float l, float t, float r, float b, int *box)
{
    const gstate *s;
    const float *m;
    int i;
    if (!c->g || c != g_window || c->g->lost) return false;
    s = top(c);
    m = s->m;
    if (m[1] != 0 || m[3] != 0 || m[0] <= 0 || m[4] <= 0 || s->target != 0) return false;
    box[0] = (int)lroundf(m[0] * l + m[2]), box[1] = (int)lroundf(m[4] * t + m[5]);
    box[2] = (int)lroundf(m[0] * r + m[2]), box[3] = (int)lroundf(m[4] * b + m[5]);
    if (p->drawn && memcmp(p->now, box, sizeof(p->now)) != 0) return false;
    if (page_drawn_in(box, p)) return false;
    for (i = 0; i < 8; i++)
        if (g_videos[i].id && g_videos[i].holed && boxes_meet(g_videos[i].now, box)) return false;
    return true;
}

/*
 * The page's place in the views' drawing: as much taken from their picture as the page would have covered of it, for the window under it to be seen there. False: a window cannot be what is
 * drawn here. (g_wv_lock held.)
 */
static bool page_let_through(gcan *c, gpage *p, float l, float t, float r, float b, int alpha)
{
    gstate *s;
    float a, col[4] = { 0, 0, 0, 0 }, ex[4] = { 0, 0, 0, 0 }, pos[8], uv[8] = { 0 }, *q;
    int now[4], open[4];
    if (!page_fits(c, p, l, t, r, b, now) || !gpu_ready(c) || !native_ok(c)) return false;
    s = top(c);
    memcpy(p->now, now, sizeof(p->now));
    memcpy(open, p->now, sizeof(open));
    box_and(open, s->clip);
    if (box_empty(open)) return true;        /* (none of it in what is drawn: it stays as it is) */
    a = (float)(alpha < 0 ? 0 : alpha > 255 ? 255 : alpha) / 255.0f;
    col[3] = a;
    g_kind = K_COLOR;
    if ((q = room_box(c, g_prog_color, 0, 2 + MEGLER_GFX_BLEND_DST_OUT, 6, false))) {
        to_gl(c, (float)open[0], (float)open[1], pos);
        to_gl(c, (float)open[2], (float)open[1], pos + 2);
        to_gl(c, (float)open[0], (float)open[3], pos + 4);
        to_gl(c, (float)open[2], (float)open[3], pos + 6);
        quad_vtx(q, pos, uv, col, ex, 1);
    }
    {
        /* (Drawn over everything before it there, it leaves nothing of that -- where it lies: page_alone asks whether that is all that was drawn again.) */
        const bool whole = alpha >= 255 && !s->complex && !s->rounded;
        if (p->drawn) p->whole = p->whole && whole && box_within(open, p->open);
        else p->whole = whole, g_frame_other = false;
    }
    if (!p->drawn) memcpy(p->open, open, sizeof(open));
    else box_or(p->open, open);
    p->drawn = true;
    return true;
}

/*
 * Whether the views' window has the frame about to be shown already: of `part`, which was drawn again, nothing came but a page's place let through, and it was so when the window was last
 * shown. A page that moves by itself -- a film in it, an animation -- has the app draw such a frame for each of its own, and the page's own window has shown that by then or does so by itself.
 * What the window has once this one is in it is kept for the next (gpage.clear). By vietsman (pull request 11), who measured what showing them all took from the pages.
 */
static bool page_alone(const int *part)
{
    bool alone = false;
    int i, open[4], was[4];
    pthread_mutex_lock(&g_wv_lock);
    for (i = 0; i < PAGES; i++) {
        gpage *p = &g_pages[i];
        if (g_window_new) memset(p->clear, 0, sizeof(p->clear));
        if (!p->id) continue;
        if (!p->drawn || !p->whole || g_frame_other) {
            if (boxes_meet(p->clear, part)) memset(p->clear, 0, sizeof(p->clear));
            continue;
        }
        alone = alone || (box_within(part, p->open) && box_within(part, p->clear) && p->win && p->under && p->placed && !memcmp(p->place, p->now, sizeof(p->place)));
        memcpy(open, p->open, sizeof(open));
        box_and(open, part);
        memcpy(was, p->clear, sizeof(was));
        box_and(was, part);
        /* (What was so before stays, where that is more: this frame had only a part of it, or none.) */
        if (box_within(p->clear, open) || (!box_empty(was) && !box_within(was, open))) memcpy(p->clear, open, sizeof(open));
    }
    g_window_new = false;
    pthread_mutex_unlock(&g_wv_lock);
    return alone;
}

static gwebview *webview_of(int id, bool make)
{
    gwebview *room = NULL;
    int i;
    for (i = 0; i < 8; i++) {
        if (g_webviews[i].id == id) return &g_webviews[i];
        if (!g_webviews[i].id && !room) room = &g_webviews[i];
    }
    if (!make || !room) return NULL;
    memset(room, 0, sizeof(*room));
    room->id = id;
    return room;
}

/* The id's picture as the render thread last handed it over: false where there is none. (g_wv_lock held.) */
/*
 * Pictures that an app's OpenGL ES drew for a TextureView (megler_gfx_host.gl_memory, gl_memory_show): each a pixmap of Screen's, drawn by the views straight from there, as an EGLImage's
 * texture, its rows from the top. Under g_wv_lock. One that its surface has given up stays while it is a texture's newest, and is let go of by the render thread, whose the texture is.
 */
typedef struct gmem {
    screen_pixmap_t pix;
    const void *px;
    int w, h, stride;
    EGLImageKHR image;
    GLuint tex;                              /* the window's context's */
    long long used;                          /* when it was last drawn by the views, or stopped being a texture's newest */
    bool gone, refused;
} gmem;
static gmem *g_gmems[32];
static struct { int id; gmem *m; unsigned version; } g_gmem_ids[8];
#define GMEM_RESTS 34                        /* ms after that the driver may still read it: two showings of the window */

static long long gmem_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static gmem *gmem_of(const void *pix)
{
    int i;
    for (i = 0; i < 32; i++) if (g_gmems[i] && g_gmems[i]->pix == (screen_pixmap_t)pix) return g_gmems[i];
    return NULL;
}

static bool gmem_newest(const gmem *m)
{
    int i;
    for (i = 0; i < 8; i++) if (g_gmem_ids[i].m == m) return true;
    return false;
}

static void gmem_forget(int id)
{
    int i;
    for (i = 0; i < 8; i++)
        if (g_gmem_ids[i].id == id && id) {
            if (g_gmem_ids[i].m) g_gmem_ids[i].m->used = gmem_ms();
            memset(&g_gmem_ids[i], 0, sizeof(g_gmem_ids[i]));
        }
}

static void gmem_free(gmem *m)
{
    int i;
    for (i = 0; i < 32; i++) if (g_gmems[i] == m) g_gmems[i] = NULL;
    if (m->image != EGL_NO_IMAGE_KHR) {
        EGLBoolean (*unmake)(EGLDisplay, EGLImageKHR) = (EGLBoolean(*)(EGLDisplay, EGLImageKHR))player_egl_resolve("eglDestroyImageKHR");
        if (unmake) unmake(g_dpy, m->image);
    }
    screen_destroy_pixmap(m->pix);
    free(m);
}

/* The render thread, its context current, after the views were shown. */
static void gmems_settle(void)
{
    int i;
    const long long now = gmem_ms();
    pthread_mutex_lock(&g_wv_lock);
    for (i = 0; i < 32; i++) {
        gmem *m = g_gmems[i];
        if (!m || !m->gone || gmem_newest(m) || now - m->used < 4 * GMEM_RESTS) continue;
        if (m->tex) p_glDeleteTextures(1, &m->tex);
        gmem_free(m);
    }
    pthread_mutex_unlock(&g_wv_lock);
}

static bool MEGLER_CB w_gl_memory_show(void *user, void *memory, int id)
{
    static EGLImageKHR (*make)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *);
    gmem *m;
    int i, at = -1;
    (void)user;
    if (!g_window || !g_ctx || !p_glEGLImageTargetTexture2DOES || id <= 0) return false;
    if (!make && !(make = (EGLImageKHR(*)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *))player_egl_resolve("eglCreateImageKHR"))) return false;
    pthread_mutex_lock(&g_wv_lock);
    m = gmem_of(memory);
    if (m && m->image == EGL_NO_IMAGE_KHR && !m->refused) {
        m->image = make(g_dpy, EGL_NO_CONTEXT, EGL_NATIVE_PIXMAP_KHR, (EGLClientBuffer)m->pix, NULL);
        if (m->image == EGL_NO_IMAGE_KHR) m->refused = true;
    }
    if (m && !m->refused) {
        for (i = 0; i < 8; i++) if (g_gmem_ids[i].id == id) at = i;
        for (i = 0; i < 8 && at < 0; i++) if (!g_gmem_ids[i].id) at = i;
    }
    if (at >= 0) {
        gpage *p = page_of(id, false);
        if (g_gmem_ids[at].m) g_gmem_ids[at].m->used = gmem_ms();
        g_gmem_ids[at].id = id;
        g_gmem_ids[at].m = m;
        g_gmem_ids[at].version++;
        if (p) p->shown = false;
    }
    pthread_mutex_unlock(&g_wv_lock);
    return at >= 0;
}

static bool MEGLER_CB w_gl_memory_free(void *user, void *memory)
{
    gmem *m;
    bool is;
    (void)user;
    pthread_mutex_lock(&g_wv_lock);
    m = gmem_of(memory);
    is = m && !gmem_newest(m) && gmem_ms() - m->used >= GMEM_RESTS;
    pthread_mutex_unlock(&g_wv_lock);
    return is;
}

/* Such a picture drawn in a view's place. (g_wv_lock held; lets go of it.) False: the id has none, and the lock is held still. */
static bool gmem_draw(gcan *c, int id, const float *how, size_t how_size, float l, float t, float r, float b, int alpha)
{
    gmem *m = NULL;
    int i;
    for (i = 0; i < 8 && !m; i++)
        if (g_gmem_ids[i].id == id && (m = g_gmem_ids[i].m)) {
            sig_add(c, SIG_TEXTURE, how, how_size);
            sig_add(c, SIG_TEXTURE, &g_gmem_ids[i].version, sizeof(g_gmem_ids[i].version));
        }
    if (!m) return false;
    m->used = gmem_ms();
    if (c->g) {
        gstate *s = top(c);
        const float *mx = s->m, a = (float)(alpha < 0 ? 0 : alpha > 255 ? 255 : alpha) / 255.0f, col[4] = { a, a, a, a }, ex[4] = { 0, 0, 0, 0 };
        if (c->g->lost || !gpu_ready(c) || !native_ok(c)) {
            pthread_mutex_unlock(&g_wv_lock);
            return true;
        }
        if (!m->tex) {
            batch_flush();
            p_glGenTextures(1, &m->tex);
            p_glActiveTexture(GL_TEXTURE2);
            p_glBindTexture(GL_TEXTURE_2D, m->tex);
            p_glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, (GLeglImageOES)m->image);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            p_glActiveTexture(GL_TEXTURE0);
            {
                const GLenum e = p_glGetError();
                static bool said;
                if (!said) player_log("gpu: a TextureView's frames of %dx%d drawn from the memory the app drew them in (error 0x%x)", m->w, m->h, e);
                said = true;
                if (e != GL_NO_ERROR) m->refused = true;
            }
        }
        g_kind = K_BITMAP_BGRA;
        if (mx[1] == 0 && mx[3] == 0 && mx[0] > 0 && mx[4] > 0) {
            rect_cut(c, m->tex, mx[0] * l + mx[2], mx[4] * t + mx[5], mx[0] * r + mx[2], mx[4] * b + mx[5], 0, 0, 1, 1, col, ex, 1);
        } else {
            static const float whole[8] = { 0, 0, 1, 0, 0, 1, 1, 1 };
            float pos[8], *q = room(c, g_prog_tex_bgra, m->tex, 1, 6);
            quad_mapped(c, mx, l, t, r, b, pos);
            if (q) quad_vtx(q, pos, whole, col, ex, 1);
        }
        g_said.native++;
    } else {
        /* (Onto a canvas in the memory: a view drawn into a bitmap.) */
        const float src[4] = { 0, 0, (float)m->w, (float)m->h }, dst[4] = { l, t, r, b };
        static uint32_t version;
        megler_gfx_paint paint;
        megler_gfx_image im;
        memset(&paint, 0, sizeof(paint));
        memset(&im, 0, sizeof(im));
        paint.color = (uint32_t)(alpha < 0 ? 0 : alpha > 255 ? 255 : alpha) << 24;
        paint.flags = MEGLER_GFX_FILTER_BITMAP;
        paint.blend = MEGLER_GFX_BLEND_SRC_OVER;
        paint.filter_mode = -1;
        paint.miter_limit = 4;
        paint.text_scale_x = 1;
        im.pixels = (void *)m->px;
        im.width = m->w;
        im.height = m->h;
        im.stride = m->stride;
        im.id = 0xFFFFFF01u;
        im.version = ++version;
        B.draw_bitmap(NULL, c->soft, &im, src, dst, &paint);
    }
    pthread_mutex_unlock(&g_wv_lock);
    return true;
}

static bool webview_get(int id, gwebview *out)
{
    gwebview *v = webview_of(id, false);
    if (!v || !v->tex) return false;
    *out = *v;
    return true;
}

static void webview_forget(int id)
{
    gwebview *v = webview_of(id, false);
    if (v) memset(v, 0, sizeof(*v));
}

/* A page's texture drawn in a view's place: the whole of it, its row 0 at the bottom (OpenGL's rows), premultiplied. */
static void webview_draw(gcan *c, const gwebview *wv, float l, float t, float r, float b, int alpha)
{
    gstate *s = top(c);
    const float *m = s->m, a = (float)(alpha < 0 ? 0 : alpha > 255 ? 255 : alpha) / 255.0f, col[4] = { a, a, a, a }, ex[4] = { 0, 0, 0, 0 };
    const bool upright = m[1] == 0 && m[3] == 0 && m[0] > 0 && m[4] > 0;
    const float x0 = m[0] * l + m[2], y0 = m[4] * t + m[5], x1 = m[0] * r + m[2], y1 = m[4] * b + m[5];
    /*
     * The picture's fence (mg_java_webview_fence): the WebView's render thread drew the page into the texture and made a fence
     * sync of its commands; the texture is whole once it is signaled. Waited for here, on this thread, before the texture is
     * drawn -- the UI thread that asked for the draw does not wait for the graphics processor (it was glFinish there).
     */
    {
        void *fence = mg_java_webview_fence(wv->id);
        if (fence) {
            if (p_eglClientWaitSyncKHR) {
                static unsigned late;
                EGLint r = p_eglClientWaitSyncKHR(g_dpy, fence, 0, 100000000ull);
                if (r != 0x30F6 /* EGL_CONDITION_SATISFIED_KHR */ && (++late <= 3 || late % 100 == 0))
                    player_log("gpu: the WebView's picture fence was not signaled in 100 ms (0x%x): drawn as it is, for the %uth time", (unsigned)r, late);
            }
            if (p_eglDestroySyncKHR) p_eglDestroySyncKHR(g_dpy, fence);
        }
    }
    g_kind = K_BITMAP_BGRA;
    if (upright) {
        rect_cut(c, wv->tex, x0, y0, x1, y1, 0, 1, 1, 0, col, ex, 1);
    } else {
        static const float whole[8] = { 0, 1, 1, 1, 0, 0, 1, 0 };
        float pos[8], *q = room(c, g_prog_tex_bgra, wv->tex, 1, 6);
        quad_mapped(c, m, l, t, r, b, pos);
        if (q) quad_vtx(q, pos, whole, col, ex, 1);
    }
    g_said.native++;
}

static bool video_over_page(const int *place)
{
    bool over;
    pthread_mutex_lock(&g_wv_lock);
    over = page_drawn_in(place, NULL);
    pthread_mutex_unlock(&g_wv_lock);
    return over;
}

static void MEGLER_CB w_draw_texture(void *user, void *canvas, int id, float l, float t, float r, float b, int alpha)
{
    gcan *c = C;
    player_vframe *f;
    gwebview wv;
    gpage *p;
    const float how[6] = { (float)id, l, t, r, b, (float)alpha };
    pthread_mutex_lock(&g_wv_lock);
    p = page_of(id, false);
    if (p && p->win && p->shown) {
        const bool fits = page_let_through(c, p, l, t, r, b, alpha);
        const bool ask = !fits && p->direct;
        if (ask) p->direct = false;
        if (fits) sig_add(c, SIG_PAGE, how, sizeof(how));
        else if (c == g_window) g_sig_vague = true;
        pthread_mutex_unlock(&g_wv_lock);
        if (ask) megler_redraw();
        return;
    }
    if (c == g_window) g_frame_other = true;
    if (gmem_draw(c, id, how, sizeof(how), l, t, r, b, alpha)) return;
    if (webview_get(id, &wv)) {
        if (p) {
            int box[4];
            p->fit = page_fits(c, p, l, t, r, b, box) ? p->fit + 1 : 0;
            if (p->fit >= PAGE_AGAIN) p->direct = true;
        }
        pthread_mutex_unlock(&g_wv_lock);
        sig_add(c, SIG_TEXTURE, how, sizeof(how));
        sig_add(c, SIG_TEXTURE, &wv.version, sizeof(wv.version));
        if (c->g && !c->g->lost && gpu_ready(c) && native_ok(c)) {
            webview_draw(c, &wv, l, t, r, b, alpha);
            /* (The page's own thread may draw into the texture again, or let go of it: not kept waiting.) */
            batch_flush();
            rec_run_all();
        }
        return;
    }
    pthread_mutex_unlock(&g_wv_lock);
    f = player_video_newest(id);
    if (!f) return;
    if (c->g && !c->g->lost && gpu_ready(c)) {
        gstate *s = top(c);
        const float *m = s->m, a = (float)(alpha < 0 ? 0 : alpha > 255 ? 255 : alpha) / 255.0f, col[4] = { a, a, a, a }, ex[4] = { 0, 0, 0, 0 };
        const bool upright = m[1] == 0 && m[3] == 0 && m[0] > 0 && m[4] > 0;
        const float x0 = m[0] * l + m[2], y0 = m[4] * t + m[5], x1 = m[0] * r + m[2], y1 = m[4] * b + m[5];
        gvideo *v;
        if (!native_ok(c)) {
            player_video_release(f);
            return;
        }
        if (upright && alpha >= 255 && !s->complex && !s->rounded && s->target == 0 && c == g_window && (v = video_of(id))) {
            const int place[4] = { (int)lroundf(x0), (int)lroundf(y0), (int)lroundf(x1), (int)lroundf(y1) };
            int open[4];
            memcpy(open, place, sizeof(open));
            box_and(open, s->clip);
            if (box_empty(open)) {
                player_video_release(f);
                return;
            }
            v->drawn = true;
            memcpy(v->now, place, sizeof(place));
            if (memcmp(v->place, place, sizeof(place)) != 0) {
                memcpy(v->place, place, sizeof(place));
                memset(v->seen, 0, sizeof(v->seen));
                v->still = 0;
            }
            box_or(v->seen, open);
            /* (Under them from a drawing on that draws all of it there is to see: a part of the window drawn again for something else leaves the rest as it was. Not over a page whose window is
               there already: gpage.) */
            if (v->still >= STILL && (v->under || !memcmp(v->seen, open, sizeof(open))) && !video_over_page(place)) {
                static const float none[4] = { 0, 0, 0, 0 };
                float pos[8], uv[8] = { 0 }, *q;
                g_kind = K_COLOR;
                if ((q = room_box(c, g_prog_color, 0, 0, 6, false))) {
                    to_gl(c, (float)open[0], (float)open[1], pos);
                    to_gl(c, (float)open[2], (float)open[1], pos + 2);
                    to_gl(c, (float)open[0], (float)open[3], pos + 4);
                    to_gl(c, (float)open[2], (float)open[3], pos + 6);
                    quad_vtx(q, pos, uv, none, NULL, 1);
                }
                if (!v->holed) memset(v->open, 0, sizeof(v->open));
                box_or(v->open, open);
                v->holed = true;
                sig_add(c, SIG_HOLE, how, sizeof(how));
                player_video_release(f);
                return;
            }
        }
        if (c == g_window) g_sig_vague = true;       /* (its newest picture, whatever was drawn before) */
        if (video_tex(f)) {
            g_kind = K_VIDEO;
            if (upright) {
                rect_cut(c, f->tex, x0, y0, x1, y1, 0, 0, 1, 1, col, ex, 1);
            } else {
                static const float whole[8] = { 0, 0, 1, 0, 0, 1, 1, 1 };
                float pos[8], *q = room(c, g_prog_video, f->tex, 1, 6);
                quad_mapped(c, m, l, t, r, b, pos);
                if (q) quad_vtx(q, pos, whole, col, ex, 1);
            }
            g_said.native++;
            if (g_ndrew[0] < 8) {
                g_drew[0][g_ndrew[0]++] = f;     /* (held until the frame after this one is shown) */
                return;
            }
        }
        player_video_release(f);
        return;
    }
    {
        /* Onto a canvas in the memory (a view drawn into a bitmap): the picture made B, G, R, A. */
        const float src[4] = { 0, 0, (float)f->w, (float)f->h }, dst[4] = { l, t, r, b };
        megler_codec_picture pic;
        megler_gfx_paint paint;
        megler_gfx_image im;
        static uint32_t version;
        void *px = malloc((size_t)f->w * (size_t)f->h * 4);
        memset(&pic, 0, sizeof(pic));
        memset(&paint, 0, sizeof(paint));
        player_video_read(f, &pic);
        if (px && mg_mcodec_render(&pic, px, f->w, f->h, f->w * 4)) {
            paint.color = (uint32_t)(alpha < 0 ? 0 : alpha > 255 ? 255 : alpha) << 24;
            paint.flags = MEGLER_GFX_FILTER_BITMAP;
            paint.blend = MEGLER_GFX_BLEND_SRC_OVER;
            paint.filter_mode = -1;
            paint.miter_limit = 4;
            paint.text_scale_x = 1;
            im.pixels = px;
            im.width = f->w;
            im.height = f->h;
            im.stride = f->w * 4;
            im.id = 0xFFFFFF00u;
            im.version = ++version;
            B.draw_bitmap(user, c->soft, &im, src, dst, &paint);
        }
        free(px);
        player_video_release(f);
    }
}

/*
 * megler_gfx_host.texture_frame: the WebView's render thread's picture of `id` is a texture of its context, the window's to draw
 * by its name (share_handle: the texture's name, width x height); an id done with (NULL) lets its picture go.
 */
static bool MEGLER_CB w_texture_frame(void *user, int id, void *share_handle, int width, int height)
{
    (void)user;
    if (share_handle) {
        gwebview *v;
        gpage *p;
        if (!g_shared || !g_ctx || width <= 0 || height <= 0) return false;
        pthread_mutex_lock(&g_wv_lock);
        v = webview_of(id, true);
        if (v) {
            v->tex = (GLuint)(uintptr_t)share_handle;
            v->w = width;
            v->h = height;
            v->version++;
        }
        if ((p = page_of(id, false)) != NULL) p->shown = false;
        pthread_mutex_unlock(&g_wv_lock);
        return v != NULL;
    }
    pthread_mutex_lock(&g_wv_lock);
    webview_forget(id);
    gmem_forget(id);
    pthread_mutex_unlock(&g_wv_lock);
    player_video_forget(id);
    return true;
}

/* A rectangle of the canvas's in the pixels of the app's window, in which its children have their places. */
static void in_window(const gcan *c, const int *box, int *out)
{
    out[0] = box[0] * g_player.surface_w / c->w;
    out[1] = box[1] * g_player.surface_h / c->h;
    out[2] = box[2] * g_player.surface_w / c->w;
    out[3] = box[3] * g_player.surface_h / c->h;
}

/*
 * OpenGL ES views (megler_gfx_host.gl_window, gl_place): each surface an app draws on is a window of Screen's in the app's group, under the views' or over it, and Screen puts them together. The
 * views have nothing there (a SurfaceView keeps its place clear), so their picture is shown with its alpha in that place. Up to 0.1.0.87 every frame was read back and put together with the
 * views in memory, and the views were drawn by base from the app's first OpenGL surface on.
 *
 * A place is said by the thread that shows the views, before it does, and takes effect as they are shown; a window is seen from its first frame on, and the one a layer had before goes then. A
 * window that was given up is hidden at once and destroyed two seconds later: EGL's surface on it may be current on its thread still, and is only then let go of.
 */
#define GLAYERS 8
#define GLWINDOWS 12
typedef struct glwindow {
    screen_window_t win;
    int layer;
    bool alpha;
    bool shown;                              /* the layer's newest that has a frame */
    long long gone;                          /* given up then; 0: in use */
} glwindow;
static glwindow g_glwindows[GLWINDOWS];
static struct { int at[4], flags; bool on, put; } g_glayers[GLAYERS];
static int g_glayers_of[2];                  /* the size of the views' picture their places are in */
static pthread_mutex_t g_glayers_lock = PTHREAD_MUTEX_INITIALIZER;

static void glwindow_seen(glwindow *w, int seen) { screen_set_window_property_iv(w->win, SCREEN_PROPERTY_VISIBLE, &seen); }

/* (The lock held, as in the next two.) A layer's window where the layer is, and no other of its; or none of them where it shows nothing. */
static void glayer_put(int k)
{
    const int *a = g_glayers[k].at, flags = g_glayers[k].flags, cw = g_glayers_of[0] ? g_glayers_of[0] : g_player.surface_w, ch = g_glayers_of[1] ? g_glayers_of[1] : g_player.surface_h;
    int i;
    g_glayers[k].put = true;
    for (i = 0; i < GLWINDOWS; i++) {
        glwindow *w = &g_glwindows[i];
        if (!w->win || w->gone || w->layer != k) continue;
        if (w->shown && g_glayers[k].on) {
            const int pos[2] = { a[0] * g_player.surface_w / cw, a[1] * g_player.surface_h / ch },
                      size[2] = { a[2] * g_player.surface_w / cw - pos[0], a[3] * g_player.surface_h / ch - pos[1] },
                      z = flags & MEGLER_GL_ABOVE ? OVER_Z : flags & MEGLER_GL_OVERLAY ? OVERLAY_Z : UNDER_Z,
                      through = (flags & MEGLER_GL_ABOVE) && (flags & MEGLER_GL_TRANSLUCENT) && w->alpha ? SCREEN_TRANSPARENCY_SOURCE_OVER : SCREEN_TRANSPARENCY_NONE,
                      premultiplied = SCREEN_PRE_MULTIPLIED_ALPHA;
            screen_set_window_property_iv(w->win, SCREEN_PROPERTY_POSITION, pos);
            screen_set_window_property_iv(w->win, SCREEN_PROPERTY_SIZE, size);
            screen_set_window_property_iv(w->win, SCREEN_PROPERTY_ZORDER, &z);
            screen_set_window_property_iv(w->win, SCREEN_PROPERTY_ALPHA_MODE, &premultiplied);
            screen_set_window_property_iv(w->win, SCREEN_PROPERTY_TRANSPARENCY, &through);
            glwindow_seen(w, 1);
        } else {
            glwindow_seen(w, 0);
        }
    }
}

static void glwindows_bury(bool all)
{
    const long long now = now_us();
    int i;
    for (i = 0; i < GLWINDOWS; i++)
        if (g_glwindows[i].win && g_glwindows[i].gone && (all || now - g_glwindows[i].gone > 2000000)) {
            screen_destroy_window(g_glwindows[i].win);
            memset(&g_glwindows[i], 0, sizeof(g_glwindows[i]));
        }
}

/* megler_gfx_host.gl_window (the thread that makes the app's surface). */
static void *MEGLER_CB w_gl_window(void *user, int layer, int width, int height, int red, int alpha)
{
    const int format = red <= 5 ? SCREEN_FORMAT_RGB565 : alpha > 0 ? SCREEN_FORMAT_RGBA8888 : SCREEN_FORMAT_RGBX8888;
    screen_window_t win = NULL;
    int i, room = -1;
    (void)user;
    ahead_wait(false);
    /* (Its frames are seen through the views' picture alone, which this has to draw.) */
    if (g_failed || g_ctx == EGL_NO_CONTEXT || !g_prog_present_holes || layer < 0 || layer >= GLAYERS || width <= 0 || height <= 0 || width > 4096 || height > 4096) return NULL;
    pthread_mutex_lock(&g_glayers_lock);
    glwindows_bury(false);
    for (i = 0; i < GLWINDOWS && room < 0; i++)
        if (!g_glwindows[i].win) room = i;
    if (room >= 0) win = gl_child_window(width, height, format, SCREEN_USAGE_OPENGL_ES2 | SCREEN_USAGE_OPENGL_ES3, "an OpenGL view");
    if (win) {
        g_glwindows[room].win = win;
        g_glwindows[room].layer = layer;
        g_glwindows[room].alpha = format == SCREEN_FORMAT_RGBA8888;
    }
    pthread_mutex_unlock(&g_glayers_lock);
    return win;
}

/* megler_gfx_host.gl_window_shown (the thread that swapped). */
static void MEGLER_CB w_gl_window_shown(void *user, int layer, void *window)
{
    bool changed = false;
    int i;
    (void)user;
    if (layer < 0 || layer >= GLAYERS) return;
    pthread_mutex_lock(&g_glayers_lock);
    for (i = 0; i < GLWINDOWS; i++) {
        glwindow *w = &g_glwindows[i];
        if (w->win != (screen_window_t)window || w->gone || w->shown) continue;
        w->shown = changed = true;
    }
    if (changed) {
        for (i = 0; i < GLWINDOWS; i++)
            if (g_glwindows[i].win && g_glwindows[i].layer == layer && g_glwindows[i].win != (screen_window_t)window) g_glwindows[i].shown = false;
        glayer_put(layer);
        screen_flush_context(g_player.ctx, 0);
    }
    pthread_mutex_unlock(&g_glayers_lock);
}

/* megler_gfx_host.gl_window_gone. */
static void MEGLER_CB w_gl_window_gone(void *user, void *window)
{
    int i;
    (void)user;
    pthread_mutex_lock(&g_glayers_lock);
    for (i = 0; i < GLWINDOWS; i++) {
        glwindow *w = &g_glwindows[i];
        if (!w->win || w->win != (screen_window_t)window || w->gone) continue;
        /* (One that is seen stays until the layer's next has a frame, where there is one: glayer_put hides it then. It is destroyed later in any case.) */
        glwindow_seen(w, 0);
        w->shown = false;
        w->gone = now_us();
        screen_flush_context(g_player.ctx, 0);
    }
    pthread_mutex_unlock(&g_glayers_lock);
}

/*
 * megler_gfx_host.gl_memory: a pixmap of Screen's. OpenGL ES draws on it, and its memory has the frame 3 ms later (720 x 720 on a Leap, probe/pixmapsurf.c), where glReadPixels of a pbuffer takes 100 to 150.
 */
static void *MEGLER_CB w_gl_memory(void *user, int width, int height, int alpha, const void **pixels, int *stride)
{
    const int usage = SCREEN_USAGE_OPENGL_ES2 | SCREEN_USAGE_NATIVE | SCREEN_USAGE_READ, format = alpha > 0 ? SCREEN_FORMAT_RGBA8888 : SCREEN_FORMAT_RGBX8888, size[2] = { width, height };
    screen_pixmap_t p = NULL;
    screen_buffer_t b = NULL;
    void *px = NULL;
    (void)user;
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096 || screen_create_pixmap(&p, g_player.ctx) != 0) return NULL;
    screen_set_pixmap_property_iv(p, SCREEN_PROPERTY_USAGE, &usage);
    screen_set_pixmap_property_iv(p, SCREEN_PROPERTY_FORMAT, &format);
    screen_set_pixmap_property_iv(p, SCREEN_PROPERTY_BUFFER_SIZE, size);
    if (screen_create_pixmap_buffer(p) != 0 || screen_get_pixmap_property_pv(p, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)&b) != 0
        || screen_get_buffer_property_pv(b, SCREEN_PROPERTY_POINTER, &px) != 0 || screen_get_buffer_property_iv(b, SCREEN_PROPERTY_STRIDE, stride) != 0 || !px) {
        player_log("gpu: no pixmap of %dx%d for OpenGL ES to draw on (errno %d)", width, height, errno);
        screen_destroy_pixmap(p);
        return NULL;
    }
    {
        gmem *m = (gmem *)calloc(1, sizeof(*m));
        int i;
        pthread_mutex_lock(&g_wv_lock);
        for (i = 0; m && i < 32 && g_gmems[i]; i++) { }
        if (m && i < 32) {
            m->pix = p;
            m->px = px;
            m->w = width;
            m->h = height;
            m->stride = *stride;
            g_gmems[i] = m;
            m = NULL;
        }
        pthread_mutex_unlock(&g_wv_lock);
        free(m);                             /* (No room: its frames go through the memory.) */
    }
    *pixels = px;
    return p;
}

static void MEGLER_CB w_gl_memory_gone(void *user, void *memory)
{
    gmem *m;
    (void)user;
    pthread_mutex_lock(&g_wv_lock);
    m = gmem_of(memory);
    if (m && m->image == EGL_NO_IMAGE_KHR) gmem_free(m);
    else if (m) m->gone = true;
    pthread_mutex_unlock(&g_wv_lock);
    if (!m) screen_destroy_pixmap((screen_pixmap_t)memory);
}

/* megler_gfx_host.camera_picture: one of video.c's, as a decoder has them. */
static void *MEGLER_CB w_camera_picture(void *user, void **pool, int w, int h, uint8_t **luma, uint8_t **chroma, int *stride, void **image)
{
    player_vframe *f;
    (void)user;
    if (!player_gpu_shows() || !(f = player_video_new((player_vpool **)pool, w, h))) return NULL;
    *luma = f->luma;
    *chroma = f->chroma;
    *stride = f->stride;
    *image = (void *)f->image;
    return f;
}
static void MEGLER_CB w_camera_picture_done(void *user, void *picture) { (void)user; player_video_release((player_vframe *)picture); }
static void MEGLER_CB w_camera_pool_done(void *user, void **pool) { (void)user; player_video_pool_done((player_vpool **)pool); }

/* megler_gfx_host.gl_place: before the views are shown with the place for it; or at once, where the layer shows nothing any more. */
static void MEGLER_CB w_gl_place(void *user, int layer, int x, int y, int width, int height, int flags)
{
    (void)user;
    if (layer < 0 || layer >= GLAYERS) return;
    pthread_mutex_lock(&g_glayers_lock);
    g_glayers[layer].on = width > 0 && height > 0;
    g_glayers[layer].put = false;
    if (g_glayers[layer].on) {
        g_glayers[layer].at[0] = x;
        g_glayers[layer].at[1] = y;
        g_glayers[layer].at[2] = x + width;
        g_glayers[layer].at[3] = y + height;
        g_glayers[layer].flags = flags;
    } else {
        glayer_put(layer);
        screen_flush_context(g_player.ctx, 0);
    }
    pthread_mutex_unlock(&g_glayers_lock);
}

/* Before the views are shown: the OpenGL windows put where the views have them now. How many the views are to be seen through for, and where (`holes`, GLAYERS of them, empty ones too). */
static int glayers_before(const gcan *c, int (*holes)[4])
{
    int k, n = 0;
    pthread_mutex_lock(&g_glayers_lock);
    if (g_glayers_of[0] != c->w || g_glayers_of[1] != c->h) {
        g_glayers_of[0] = c->w;
        g_glayers_of[1] = c->h;
        for (k = 0; k < GLAYERS; k++) g_glayers[k].put = false;
    }
    for (k = 0; k < GLAYERS; k++) {
        memset(holes[k], 0, sizeof(holes[k]));
        if (!g_glayers[k].on) continue;
        if (!g_glayers[k].put) glayer_put(k);
        if (g_glayers[k].flags & MEGLER_GL_ABOVE) continue;
        memcpy(holes[k], g_glayers[k].at, sizeof(holes[k]));
        n++;
    }
    glwindows_bury(false);
    pthread_mutex_unlock(&g_glayers_lock);
    return n;
}

/* Whether an OpenGL view is seen just now: where it lies is told to the screen with the views' next frame. */
static bool glayers_on(void)
{
    bool on = false;
    int k;
    pthread_mutex_lock(&g_glayers_lock);
    for (k = 0; k < GLAYERS; k++) on = on || g_glayers[k].on;
    pthread_mutex_unlock(&g_glayers_lock);
    return on;
}

/* The views' window goes: nothing is seen under it, until it is shown again. */
static void glayers_none(void)
{
    int i;
    pthread_mutex_lock(&g_glayers_lock);
    for (i = 0; i < GLWINDOWS; i++)
        if (g_glwindows[i].win && !g_glwindows[i].gone) glwindow_seen(&g_glwindows[i], 0);
    for (i = 0; i < GLAYERS; i++) g_glayers[i].put = false;
    pthread_mutex_unlock(&g_glayers_lock);
}

/* Before the views are shown, `part` of them drawn again: the videos they have holes for now are put under them, the window see-through where there is one. */
static int videos_before(gcan *c, const int *part, int (*gl)[4])
{
    int i, holes = 0;
    for (i = 0; i < 8; i++) {
        gvideo *v = &g_videos[i];
        int left[4];
        if (!v->id) continue;
        if (v->drawn) v->still++;
        memcpy(left, v->hole, sizeof(left));
        box_and(left, part);
        if (v->holed) {
            if (!v->under || !player_video_placed(v->id)) {
                int at[4];
                in_window(c, v->place, at);
                if (!v->under) memset(v->hole, 0, sizeof(v->hole));
                v->under = player_video_under(v->id, at);
                v->fresh = true;
            }
            box_or(v->hole, v->open);
        } else if (v->under && (v->drawn || !box_empty(left))) {
            v->under = false;
            v->gone = true;
        }
        v->drawn = v->holed = false;
        if (v->under) holes++;
    }
    holes += pages_before(c, part) + glayers_before(c, gl);
    if (holes && !g_see_through) {
        const int over = SCREEN_TRANSPARENCY_SOURCE_OVER;
        screen_set_window_property_iv(g_child, SCREEN_PROPERTY_TRANSPARENCY, &over);
        g_see_through = true;
    }
    return holes;
}

/* After they were shown. */
static void videos_after(int holes)
{
    int i;
    for (i = 0; i < 8; i++) {
        gvideo *v = &g_videos[i];
        if (v->gone) player_video_not_under(v->id, false);
        else if (v->fresh) player_video_not_under(v->id, true);
        v->gone = v->fresh = false;
    }
    if (!holes && g_see_through) {
        const int source = SCREEN_TRANSPARENCY_SOURCE;
        screen_set_window_property_iv(g_child, SCREEN_PROPERTY_TRANSPARENCY, &source);
        g_see_through = false;
    }
    for (i = 0; i < g_ndrew[1]; i++) player_video_release(g_drew[1][i]);
    memcpy(g_drew[1], g_drew[0], sizeof(g_drew[1]));
    g_ndrew[1] = g_ndrew[0];
    g_ndrew[0] = 0;
    player_video_settle(video_tex_gone);
    gmems_settle();
}

/* The views' window goes (another canvas, base's drawing again): no video is under it. */
static void videos_none(void)
{
    int i;
    for (i = 0; i < 8; i++) {
        if (g_videos[i].under) player_video_not_under(g_videos[i].id, false);
        memset(&g_videos[i], 0, sizeof(g_videos[i]));
    }
    pages_none();
    glayers_none();
}

bool player_gpu_videos(void) { return g_window != NULL && g_prog_video != 0; }

EGLDisplay player_gpu_display(void) { return g_dpy; }

static bool MEGLER_CB w_draw_canvas(void *user, void *canvas, void *source, const float *src, const float *dst, const megler_gfx_paint *paint)
{
    gcan *c = C, *from = (gcan *)source;
    if (c == g_window) g_frame_other = true;
    {
        const void *from_p = source;
        sig_add(c, SIG_CANVAS, &from_p, sizeof(from_p));
        if (src) sig_add(c, SIG_CANVAS, src, 4 * sizeof(float));
        if (dst) sig_add(c, SIG_CANVAS, dst, 4 * sizeof(float));
        sig_paint(c, paint, NULL);
    }
    /* (On the GPU, or from one: not done here, and the layer draws the source's memory as a bitmap.) */
    if (c->g || (from && from->g) || !B.draw_canvas) return false;
    return B.draw_canvas(user, c->soft, from ? from->soft : NULL, src, dst, paint);
}

/*
 * The tiled pass opened over the frame's region (the window's canvas's clip at its first drawing into the picture): what
 * is there loaded, stored at its end. A pass begun again in the same frame (after a layer) keeps the region. The stencil
 * is not carried from one pass to the next: the clip in it is made again.
 */
static void tiling_begin(void)
{
    if (g_tiling || !p_glStartTilingQCOM || !g_window || !g_window->g) return;
    if (g_frame_new) {
        const int *clip = g_window->g->st[g_window->g->depth].clip;
        memcpy(g_tile_box, clip, sizeof(g_tile_box));
        if (g_tile_box[2] <= g_tile_box[0] || g_tile_box[3] <= g_tile_box[1]) return;
        g_frame_new = false;
    }
    p_glStartTilingQCOM((GLuint)g_tile_box[0], (GLuint)g_tile_box[1], (GLuint)(g_tile_box[2] - g_tile_box[0]), (GLuint)(g_tile_box[3] - g_tile_box[1]), TILE_COLOR);
    g_tiling = true;
    g_clips_made = -1;
}

/* Whether the window is left to base: the flag gfx-soft, Megler's shared one or the app's own. */
static bool soft_wanted(void)
{
    struct stat st;
    char own[600];
    if (stat("/accounts/1000/shared/misc/megler/flags/gfx-soft", &st) == 0) return true;
    snprintf(own, sizeof(own), "%s/flags/gfx-soft", g_player.data_dir);
    return stat(own, &st) == 0;
}

static bool g_covers;                        /* the child window's next frame is the first over the app's window */

/* What the phone's Shift and Alt have the next key be (capsule.c), over the picture's top right corner in the window's own frame: where nothing of the app's can cover it. */
static void capsule_draw(void)
{
    static GLuint tex;
    static int has, has_phone, tex_w, tex_h;
    static bool failed;
    static const float uv[8] = { 0, 0, 1, 0, 0, 1, 1, 1 }, col[4] = { 1, 1, 1, 1 };
    const int state = player_capsule_wanted();
    /* (As many pixels of the picture, which may be a smaller one that is shown large, as it is to have of the screen's.) */
    const int upright = g_player.angle == 90 || g_player.angle == 270 ? g_player.screen_h : g_player.screen_w;
    const float scale = upright > 0 ? (float)g_cw / (float)upright : 1.0f;
    float pos[8];
    if (state == PLAYER_CAPSULE_NONE || failed || g_cw <= 0 || g_ch <= 0) return;
    if (!tex) {
        p_glGenTextures(1, &tex);
        st_tex(tex);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else st_tex(tex);
    if (has != state || has_phone != player_capsule_phone()) {
        static uint32_t px[PLAYER_CAPSULE_PHONE_W * PLAYER_CAPSULE_PHONE_H];
        int w = 0, h = 0;
        if (!player_capsule_picture(state, px, &w, &h)) {
            player_log("gpu: no picture of what Shift and Alt are at");
            failed = true;
            return;
        }
        p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        has = state;
        has_phone = player_capsule_phone();
        tex_w = w;
        tex_h = h;
    }
    pos[0] = pos[4] = 1 - 2 * (float)tex_w * scale / (float)g_cw;
    pos[2] = pos[6] = 1;
    pos[1] = pos[3] = 1;
    pos[5] = pos[7] = 1 - 2 * (float)tex_h * scale / (float)g_ch;
    p_glDisable(GL_SCISSOR_TEST);
    S.scissor = false;
    st_blend(1);
    st_prog(g_prog_tex_bgra);
    direct_attribs(pos, uv, col, K_BITMAP);
    p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    st_blend(0);
}

/* The window's picture shown: the canvas moved to the GPU at its first present (unless gfx-soft), then drawn into the child window. */
static bool MEGLER_CB w_present(void *user, void *canvas, int x, int y, int width, int height)
{
    gcan *c = C;
    bool ok = false;
    if (!c->tried) ahead_wait(true);
    pthread_mutex_lock(&g_lock);
    if (!g_shell_vsync_checked && g_ctx != EGL_NO_CONTEXT && current()) {
        /* (An app that writes its own files/webview-vsync in onCreate, after the shell window was made ahead: apply it before the first swap.) */
        struct stat st;
        g_shell_vsync_checked = true;
        mg_app_flags_refresh();
        const bool vsync = stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-vsync", &st) == 0 || webview_vsync_on();
        if (vsync != g_shell_vsync) {
            g_shell_vsync = vsync;
            p_eglSwapInterval(g_dpy, vsync ? 1 : 0);
        }
    }
    if (!c->g && !c->tried && !g_failed && !g_window) {
        c->tried = true;
        if (soft_wanted()) {
            player_log("gpu: the window drawn by base (the flag gfx-soft)");
        } else {
            /* (What the canvas before had goes first: two windows' pictures are 14 MB.) */
            if (g_ctx != EGL_NO_CONTEXT && current()) gone_settle();
            if ((g_ctx != EGL_NO_CONTEXT ? window_fit(c->w, c->h) : window_make(c->w, c->h)) && current() && to_gpu(c)) {
                g_window = c;
                g_covers = g_window_new = true;
            } else {
                player_log("gpu: the window stays drawn by base");
                g_failed = true;
            }
        }
    }
    if (c->g && g_window == c && current() && (c->g->pic.fbo || picture_again(c))) {
        float pos[8] = { -1, 1, 1, 1, -1, -1, 1, -1 }, uv[8] = { 0, 0, 1, 0, 0, 1, 1, 1 }, col[4] = { 1, 1, 1, 1 };
        long long t0 = now_us(), t1;
        int part[4] = { x, y, x + width, y + height }, gl[GLAYERS][4], holes, i;
        bool same, again;
        uint64_t sig = 0;
        if (width <= 0 || height <= 0) part[0] = part[1] = 0, part[2] = c->w, part[3] = c->h;
        batch_flush();
        rec_run_all();
        tiling_end();
        if (!g_sig_vague && width > 0 && height > 0) sig = mix(g_sig, part, sizeof(part));
        again = sig && sig == g_sig_shown && !g_window_new;
        same = page_alone(part);
        g_frame_other = true;
        holes = videos_before(c, part, gl);
        g_frame_new = true;
        again = again && !same && settled() && !g_covers && !glayers_on() && g_see_through == (holes != 0) && capsule_now() == g_capsule_shown && !player_shot_wanted();
        if (again) {
            static bool said;
            if (!said) player_log("gpu: a frame of the views' not shown: it draws what the one shown last drew (%d,%d-%d,%d)", part[0], part[1], part[2], part[3]);
            said = true;
            g_skipped++;
            g_again++;
            ok = true;
            goto shown;
        }
        same = same && !g_covers && g_see_through && !glayers_on() && capsule_now() == g_capsule_shown && !player_shot_wanted();
        if (same) {
            static bool said;
            if (!said) player_log("gpu: a frame of the views' not shown: a page's place alone was drawn in it (%d,%d-%d,%d), and the window had it", part[0], part[1], part[2], part[3]);
            said = true;
            g_skipped++;
            ok = true;
            goto shown;
        }
        if (g_timing < 0) {
            struct stat st;
            g_timing = stat("/accounts/1000/shared/misc/megler/flags/gfx-gpu-timing", &st) == 0;
        }
        if (g_timing) {
            long long f0 = now_us();
            p_glFinish();
            g_said.gpu_ms += (double)(now_us() - f0) / 1000.0;
            t0 = now_us();
        }
        /* The picture the right way up (its row 0 at the window's top) and in R, G, B, A. */
        st_fbo(0, g_cw, g_ch);
        st_round(NULL);
        p_glDisable(GL_SCISSOR_TEST);
        S.scissor = false;
        st_stencil(0);
        st_blend(0);
        st_prog(g_prog_present);
        st_tex(c->g->pic.tex);
        direct_attribs(pos, uv, col, K_BITMAP);
        p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        for (i = 0; holes && i < 8; i++) {
            /* (Opaque but in the holes, whatever the app's own window lets through.) */
            const int *o = g_videos[i].hole;
            int in[4];
            if (!g_videos[i].under || box_empty(o)) continue;
            in[0] = o[0] * g_cw / c->w, in[2] = o[2] * g_cw / c->w;
            in[1] = g_ch - o[3] * g_ch / c->h, in[3] = g_ch - o[1] * g_ch / c->h;
            st_prog(g_prog_present_holes);
            st_box(in);
            p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        for (i = 0; holes && i < PAGES; i++) {
            /* (Read without its lock: what the views' drawing says of a page is this thread's.) */
            const int *o = g_pages[i].hole;
            int in[4];
            if (!g_pages[i].id || !g_pages[i].under || box_empty(o)) continue;
            in[0] = o[0] * g_cw / c->w, in[2] = o[2] * g_cw / c->w;
            in[1] = g_ch - o[3] * g_ch / c->h, in[3] = g_ch - o[1] * g_ch / c->h;
            st_prog(g_prog_present_holes);
            st_box(in);
            p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        for (i = 0; holes && i < GLAYERS; i++) {
            const int all[4] = { 0, 0, c->w, c->h };
            int o[4], in[4];
            memcpy(o, gl[i], sizeof(o));
            box_and(o, all);
            if (box_empty(o)) continue;
            in[0] = o[0] * g_cw / c->w, in[2] = o[2] * g_cw / c->w;
            in[1] = g_ch - o[3] * g_ch / c->h, in[3] = g_ch - o[1] * g_ch / c->h;
            st_prog(g_prog_present_holes);
            st_box(in);
            p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        capsule_draw();
        g_capsule_shown = capsule_now();
        if (g_timing) {
            long long f0 = now_us();
            p_glFinish();
            g_said.blit_ms += (double)(now_us() - f0) / 1000.0;
        }
        if (player_shot_wanted()) {
            /* (The flag shot: this picture, as the window has it.) */
            void *px = malloc((size_t)g_cw * (size_t)g_ch * 4);
            if (px) {
                p_glReadPixels(0, 0, g_cw, g_ch, GL_RGBA, GL_UNSIGNED_BYTE, px);
                player_shot_pixels(px, g_cw, g_ch, g_cw * 4, true, true);
                free(px);
            }
        }
        t1 = now_us();
        ok = p_eglSwapBuffers(g_dpy, g_surf) == EGL_TRUE;
        if (!ok) player_log("gpu: the swap failed (EGL error 0x%x)", p_eglGetError());
        if (!ok) g_window_new = true;
        g_sig_shown = ok ? sig : 0;
        g_said.swap_ms += (double)(now_us() - t1) / 1000.0;
        g_said.show_ms += (double)(now_us() - t0) / 1000.0;
        g_said.frames++;
        if (ok && g_first_waited != -2) {
            /* (The core's "startup: the first frame" is when it was drawn; this line's time is when it could be seen.) */
            player_log("gpu: the app's first frame is on the screen; it waited %d ms for what it is shown with", g_first_waited < 0 ? 0 : g_first_waited);
            g_first_waited = -2;
        }
        if (ok && g_covers) {
            g_covers = false;
            player_window_covered();
        }
    shown:
        videos_after(holes);
        pages_after();
        gone_settle();
        agsl_make();
        pool_trim(now_us() - POOL_KEEP);
        said_maybe();
        player_turn_shown();
    }
    pthread_mutex_unlock(&g_lock);
    if (ok) return true;
    return B.present ? B.present(user, c->soft, x, y, width, height) : false;
}

/* megler_gfx_host.gl_share_context: the window's context, which the WebView's render thread's context shares with (textures by name). */
static void *MEGLER_CB w_gl_share_context(void *user)
{
    (void)user;
    return g_ctx != EGL_NO_CONTEXT ? (void *)g_ctx : NULL;
}

/*
 * Whether a WebView's pages are drawn on the GPU here (Chromium is given the platform's draw functor: megler_gfx_host.gl_share_context). On the phones of OpenGL ES 2, as vietsman's
 * Classic has them; a Passport's graphics processor is another, of OpenGL ES 3, whose driver ended every app at a page once already (egl.c, glGetInternalformativ), and Google Play signs
 * in on one: there with the flag webview-gpu in Megler's shared folder (flags/), until somebody has tried it. The flag no-webview-gpu there leaves it out anywhere.
 */
static bool pages_on_gpu(void)
{
    struct stat st;
    const bool passport = g_player.screen_w >= 1440 && g_player.screen_h >= 1440;
    if (stat("/accounts/1000/shared/misc/megler/flags/no-webview-gpu", &st) == 0) return false;
    return !passport || stat("/accounts/1000/shared/misc/megler/flags/webview-gpu", &st) == 0;
}

/* Whether the window's pictures are the GPU's now. */
bool player_gpu_shows(void) { return g_window != NULL; }

megler_gfx_host player_gpu_host(megler_gfx_host base)
{
    megler_gfx_host h = base;
    B = base;
    h.canvas_new = w_canvas_new;
    h.canvas_free = w_canvas_free;
    h.flush = w_flush;
    h.touched = w_touched;
    h.save = w_save;
    h.save_layer = w_save_layer;
    h.save_layer_blur = w_save_layer_blur;
    h.save_layer_paint = base.save_layer_paint ? w_save_layer_paint : NULL;
    h.restore = w_restore;
    h.set_matrix = w_set_matrix;
    h.clip_rect = w_clip_rect;
    h.clip_path = w_clip_path;
    h.draw_color = w_draw_color;
    h.draw_rect = w_draw_rect;
    h.draw_round_rect = w_draw_round_rect;
    h.draw_oval = w_draw_oval;
    h.draw_path = w_draw_path;
    h.draw_bitmap = w_draw_bitmap;
    h.draw_text = w_draw_text;
    h.bitmap_gone = w_bitmap_gone;
    h.present = w_present;
    h.texture_frame = w_texture_frame;
    h.draw_texture = w_draw_texture;
    h.gl_share_context = !soft_wanted() && pages_on_gpu() ? w_gl_share_context : NULL;
    h.webview_window = h.gl_share_context ? w_webview_window : NULL;
    h.webview_window_shown = w_webview_window_shown;
    h.webview_window_gone = w_webview_window_gone;
    if (!soft_wanted()) {
        h.gl_place = w_gl_place;
        h.gl_window = w_gl_window;
        h.gl_window_shown = w_gl_window_shown;
        h.gl_window_gone = w_gl_window_gone;
        h.gl_memory = w_gl_memory;
        h.gl_memory_gone = w_gl_memory_gone;
        h.gl_memory_show = w_gl_memory_show;
        h.gl_memory_free = w_gl_memory_free;
        h.camera_picture = w_camera_picture;
        h.camera_picture_done = w_camera_picture_done;
        h.camera_pool_done = w_camera_pool_done;
    }
    if (!soft_wanted()) h.shader_program = w_shader_program;
    h.draw_canvas = w_draw_canvas;
    /* (The GPU's picture is never read back by it, and base's canvases draw into the memory.) */
    h.canvas_discard = w_canvas_free;
    return h;
}
