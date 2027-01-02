/*
 * What a program of BlackBerry 10's OpenGL ES costs to be compiled and linked, and what to be taken back from its binary (GL_OES_get_program_binary),
 * and whether it draws the same then. A Gaussian of 16 reads, as a browser's; each a little other than the last, so that no cache of the driver's helps.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <time.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static GLuint shader(GLenum t, const char *s) { GLuint n = glCreateShader(t); GLint ok = 0; glShaderSource(n, 1, &s, NULL); glCompileShader(n); glGetShaderiv(n, GL_COMPILE_STATUS, &ok); if (!ok) printf("not compiled\n"); return n; }
static GLuint draw(GLuint p)
{
    static const float v[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    float k[64]; unsigned char px[64 * 64 * 4]; unsigned h = 2166136261u; int i;
    for (i = 0; i < 64; i++) k[i] = (float)(i % 7) / 60;
    glUseProgram(p); glEnableVertexAttribArray(3); glVertexAttribPointer(3, 2, GL_FLOAT, 0, 0, v);
    glUniform4fv(glGetUniformLocation(p, "u_k"), 16, k); glUniform1i(glGetUniformLocation(p, "u_t"), 0);
    glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (i = 0; i < (int)sizeof(px); i++) h = (h ^ px[i]) * 16777619u;
    return h;
}

int main(void)
{
    static const EGLint want[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_NONE }, two[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE }, size[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
    static const char vs[] = "attribute vec2 p; varying vec2 v; void main() { v = p; gl_Position = vec4(p, 0.0, 1.0); }";
    PFNGLGETPROGRAMBINARYOESPROC get = (PFNGLGETPROGRAMBINARYOESPROC)eglGetProcAddress("glGetProgramBinaryOES");
    PFNGLPROGRAMBINARYOESPROC put = (PFNGLPROGRAMBINARYOESPROC)eglGetProcAddress("glProgramBinaryOES");
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig c; EGLint n = 0; EGLContext x; EGLSurface s; int i, k; GLuint tex; unsigned char t[16 * 16 * 4];
    double compile = 0, link = 0, take = 0, back = 0; int bytes = 0, same = 0, linked = 0, formats = 0;
    if (!eglInitialize(d, NULL, NULL) || !eglChooseConfig(d, want, &c, 1, &n) || !n) return 1;
    x = eglCreateContext(d, c, EGL_NO_CONTEXT, two); s = eglCreatePbufferSurface(d, c, size);
    if (!eglMakeCurrent(d, s, s, x)) { printf("not current\n"); return 1; }
    /* (eglGetProcAddress of this EGL knows neither.) */
    if (!get) get = (PFNGLGETPROGRAMBINARYOESPROC)dlsym(RTLD_DEFAULT, "glGetProgramBinaryOES");
    if (!put) put = (PFNGLPROGRAMBINARYOESPROC)dlsym(RTLD_DEFAULT, "glProgramBinaryOES");
    if (!get || !put) { void *g = dlopen("/usr/lib/graphics/msm8960/libGLESv2.so", RTLD_NOW); if (!g) g = dlopen("/usr/lib/graphics/msm8960/libGLESv2_adreno200.so", RTLD_NOW); printf("asked of the driver's own library: %p\n", g); if (g) { get = (PFNGLGETPROGRAMBINARYOESPROC)dlsym(g, "glGetProgramBinaryOES"); put = (PFNGLPROGRAMBINARYOESPROC)dlsym(g, "glProgramBinaryOES"); } }
    if (!get || !put) { printf("neither function is there: %p %p\n", (void *)get, (void *)put); return 1; }
    glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS_OES, &formats);
    for (i = 0; i < (int)sizeof(t); i++) t[i] = (unsigned char)(i * 37);
    glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    for (k = 0; k < 20; k++) {
        char fs[4000]; int at = sprintf(fs, "precision highp float; varying vec2 v; uniform vec4 u_k[16]; uniform sampler2D u_t; void main() { vec4 c = vec4(%d.0 / 500.0);", k);
        GLuint a, b, p, q; GLint ok = 0, len = 0; GLenum fmt = 0; void *data; double t0;
        for (i = 0; i < 16; i++) at += sprintf(fs + at, " c += texture2D(u_t, v + u_k[%d].xy) * u_k[%d].z;", i, i);
        strcpy(fs + at, " gl_FragColor = c; }");
        t0 = now(); a = shader(GL_VERTEX_SHADER, vs); b = shader(GL_FRAGMENT_SHADER, fs); compile += now() - t0;
        t0 = now(); p = glCreateProgram(); glAttachShader(p, a); glAttachShader(p, b); glBindAttribLocation(p, 3, "p"); glLinkProgram(p); glGetProgramiv(p, GL_LINK_STATUS, &ok); link += now() - t0;
        t0 = now(); glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH_OES, &len); data = malloc((size_t)len + 1); get(p, len, &len, &fmt, data); take += now() - t0; bytes += len;
        t0 = now(); q = glCreateProgram(); put(q, fmt, data, len); ok = 0; glGetProgramiv(q, GL_LINK_STATUS, &ok); back += now() - t0; linked += ok;
        if (ok) same += draw(p) == draw(q);
        free(data);
    }
    printf("%d formats; of 20: compiled %.1f ms each, linked %.1f, the binary taken %.1f (%d bytes), given back %.1f; %d linked, %d draw the same; error %x\n", formats, compile / 20, link / 20, take / 20, bytes / 20, back / 20, linked, same, glGetError());
    return 0;
}
