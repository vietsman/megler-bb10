/* BlackBerry's Screen as tools/test-gpu.py has it on a PC: its types, the names gpu.c and its headers use, and functions that do nothing (tools/test-gpu.c). */
#ifndef PC_SCREEN_H
#define PC_SCREEN_H
#include <stdbool.h>
typedef void *screen_context_t, *screen_window_t, *screen_buffer_t, *screen_pixmap_t, *screen_event_t, *screen_display_t, *screen_device_t;
enum { SCREEN_USAGE_OPENGL_ES2 = 1, SCREEN_USAGE_NATIVE, SCREEN_USAGE_READ, SCREEN_USAGE_WRITE, SCREEN_USAGE_VIDEO, SCREEN_USAGE_OPENGL_ES3, SCREEN_FORMAT_RGB565, SCREEN_FORMAT_RGBA8888, SCREEN_FORMAT_RGBX8888, SCREEN_FORMAT_NV12,
       SCREEN_PRE_MULTIPLIED_ALPHA, SCREEN_SENSITIVITY_ALWAYS, SCREEN_SENSITIVITY_NEVER, SCREEN_CHILD_WINDOW, SCREEN_PROPERTY_USAGE, SCREEN_PROPERTY_FORMAT, SCREEN_PROPERTY_ZORDER,
       SCREEN_PROPERTY_ALPHA_MODE, SCREEN_PROPERTY_SENSITIVITY, SCREEN_PROPERTY_VISIBLE, SCREEN_PROPERTY_POSITION, SCREEN_PROPERTY_SIZE, SCREEN_PROPERTY_SOURCE_SIZE, SCREEN_PROPERTY_BUFFER_SIZE,
       SCREEN_PROPERTY_TRANSPARENCY, SCREEN_PROPERTY_EGL_HANDLE, SCREEN_PROPERTY_POINTER, SCREEN_PROPERTY_STRIDE, SCREEN_PROPERTY_ROTATION, SCREEN_PROPERTY_RENDER_BUFFERS, SCREEN_TRANSPARENCY_NONE, SCREEN_TRANSPARENCY_SOURCE, SCREEN_TRANSPARENCY_SOURCE_OVER };
int screen_create_window_type(screen_window_t *w, screen_context_t c, int type);
int screen_create_window_buffers(screen_window_t w, int n);
int screen_destroy_window_buffers(screen_window_t w);
int screen_destroy_window(screen_window_t win);
int screen_join_window_group(screen_window_t w, const char *name);
int screen_set_window_property_iv(screen_window_t w, int name, const int *value);
int screen_create_pixmap(screen_pixmap_t *p, screen_context_t c);
int screen_set_pixmap_property_iv(screen_pixmap_t p, int name, const int *value);
int screen_create_pixmap_buffer(screen_pixmap_t p);
int screen_get_pixmap_property_pv(screen_pixmap_t p, int name, void **value);
int screen_get_buffer_property_pv(screen_buffer_t b, int name, void **value);
int screen_get_buffer_property_iv(screen_buffer_t b, int name, int *value);
int screen_destroy_pixmap(screen_pixmap_t p);
int screen_flush_context(screen_context_t c, int flags);
#endif
