/* Megler on BlackBerry 10: the player's parts (player.c says what each does). */
#ifndef MEGLER_BB10_PLAYER_H
#define MEGLER_BB10_PLAYER_H

#include <pthread.h>
#include <screen/screen.h>
#include <signal.h>
#include <stdbool.h>

#include "megler.h"

typedef struct player {
    char data_dir[1024];
    screen_context_t ctx;
    screen_window_t win;
    int screen_w, screen_h;            /* the whole screen, the phone upright */
    int surface_w, surface_h;          /* the app's surface, as it is turned now */
    int upright_w, upright_h;          /* ... and with the phone upright */
    int angle;                         /* the window's, the navigator's: 0, 90, 180, 270 (turn.c) */
    int density;
    int mode;                          /* 0 nothing shown yet, 1 OpenGL ES (egl.c), 2 pixels (window.c) */
} player;

extern player g_player;

void player_log(const char *fmt, ...);
/* What the log has waiting, into its file now (it is written every 200 ms otherwise). */
void player_log_flush(void);
/*
 * What is done once, by whoever comes first, the others waiting till it is. Not pthread_once: QNX's holds one lock of the C library's for every once of the process while the
 * function runs, and one that opens a library waits for the loader's, which another thread may have in a dlopen whose constructors ask pthread_once themselves (libcpp's do):
 * both wait for good.
 */
typedef struct player_once_t {
    pthread_mutex_t lock;
    volatile int done;
} player_once_t;
#define PLAYER_ONCE { PTHREAD_MUTEX_INITIALIZER, 0 }
void player_once(player_once_t *o, void (*fn)(void));

/* The main loop woken from any thread: what was just asked of it (the player_*_apply) is done now, not with its next turn. */
void player_wake(void);
void player_put_away(void);                  /* the app's window behind the others, as the phone's own apps put away theirs; any thread */

/* egl.c: the core's EGL and OpenGL ES, BB10's own but for the ANGLE calls it makes of a shell (mg_egl_set_provider). */
void *player_egl_resolve(const char *name);
void mg_egl_set_provider(void *(*resolve)(const char *name));
/* drivers/mg_java_webview.c: the WebView's render thread's EGL context, once it has one; NULL before. gpu.c's context shares
   with it (megler_gfx_host.gl_share_context), so a texture the render thread draws a page into is the window's to draw by name. */
void *mg_java_webview_context(void);
/* drivers/mg_java_webview.c: the EGL fence sync of the last picture the functor `id` handed over, for the shell to wait for
   (eglClientWaitSyncKHR) and destroy (eglDestroySyncKHR) before it draws the texture; NULL where none is owed. */
void *mg_java_webview_fence(int id);
/* The window's buffers for OpenGL ES, made once (egl.c, from acquire_target). */
bool player_window_gl(int width, int height);
/* The GPU's window covers the app's own from its first frame on: what the player keeps for that one goes (window.c). */
void player_window_covered(void);
void player_window_again(void);
/* A window's buffers of `size`, shown over all of it, and its own size as the app is held (window.c). */
bool player_window_shape(screen_window_t win, const int size[2]);

/* turn.c: the screen turned, as the app asks and the phone is held. */
void player_turn_host(megler_display_host *h);
int player_turn_first(const char *orientation);
void player_turn_surface(int angle);
void player_turn_begin(void);
void player_turn_apply(void);
void player_turn_flag(void);
/* Called first by a thread the loop starts for work of some length: at the process' own priority, not the loop's (player.c, phone_first). */
void player_thread_works(void);
void player_turn_shown(void);          /* a picture of the window's was shown: from any thread */
/* The window's buffers as the surface is now (window.c; the GPU's window over it is made so with the next canvas). */
void player_window_turned(void);

/* window.c: the window host, pixel pictures and the flags of unattended runs. */
void player_window_host(megler_window_host *host);
void player_window_flags(void);
bool player_shot_wanted(void);
/* A Java app's starting picture: its icon on black, shown at once. */
void player_splash(const char *apk, const megler_gfx_host *gfx);
void player_shot_pixels(const void *pixels, int width, int height, int stride, bool bottom_up, bool rgba);

/* audio.c: the sound, and the phone's volume as Android's media volume (the volume's part on the main loop). */
megler_audio_host player_audio_host(void);
void player_audio_path(const char *path);                                   /* the device the phone's sound goes to, by its path (devices.c) */
void player_volume_apply(void);

/* devices.c: sensors and location, mic.c: the microphone; the main loop applies what is wanted and hands over the events. */
#include <bps/bps.h>
bool player_turn_event(bps_event_t *ev);
megler_sensor_host player_sensor_host(void);
megler_location_host player_location_host(void);
megler_microphone_host player_microphone_host(void);
/* camera.c */
megler_camera_host player_camera_host(void);
/* speech.c: a Java app's TextToSpeech by eSpeak NG, its data in the Android root `root` (none: no voices). */
megler_speech_host player_speech_host(const char *root);
/* shaders.c: the drawing host's gradients, as the contract says them (the stand-in's are their first colour). */
void player_shaders_host(megler_gfx_host *h);
const char *player_shader_kind(const void *shader);
/*
 * A gradient of shaders.c's, for gpu.c: its kind, tile (MEGLER_GFX_TILE_*), ends (linear: from (a, b) to (c, d); radial and
 * sweep: centre (a, b), radius c), the drawing's coordinates to the shader's (inv, row-major a b c / d e f), and its table
 * of 256 premultiplied colours over 0..1 (B, G, R, A in memory), the same while `serial` is.
 */
enum { PLAYER_GRADIENT_LINEAR, PLAYER_GRADIENT_RADIAL, PLAYER_GRADIENT_SWEEP };
typedef struct player_gradient {
    int kind, tile;
    double a, b, c, d;
    double inv[6];
    const uint32_t *table;
    unsigned serial;
} player_gradient;
bool player_shader_gradient(const void *shader, player_gradient *out);
typedef struct player_bitmap_shader {
    double inv[6];
    uint32_t id, version;
    int w, h, tile;
} player_bitmap_shader;
bool player_shader_bitmap(const void *shader, player_bitmap_shader *out);
/* A program of the app's own (megler_gfx_host.shader_program), for gpu.c: which of gpu.c's it is, the drawing's coordinates to its own, and its uniforms' values, one after another. */
typedef struct player_program {
    int number;
    double inv[6];
    const float *values;
} player_program;
void *player_shader_program_new(const megler_gfx_program *p, int number);
bool player_shader_program(const void *shader, player_program *out);
/* A number that no other shader has had, nor this one with another matrix; 0: a shader not known here. */
uint64_t player_shader_number(const void *shader);
bool player_shader_image(const void *shader, megler_gfx_image *out);
/* drawbench.c: --tool drawbench, the stand-in's costliest calls in TikTok's feed timed. */
int player_drawbench(void);
/* omx.c: H.264 by the phone's own decoder (BB10's OpenMAX IL), codec.c's before FFmpeg. It is asked for, and comes in its own time, or not at all: whoever asks waits for a moment at the most. */
bool player_omx_available(void);
void *player_omx_ask(const megler_codec_format *fmt, bool first);
bool player_omx_answered(void *ask, bool wait, void **dec);   /* false: still to come. Else *dec, NULL where it was not had; and `ask` is no more */
void player_omx_unask(void *ask);
bool player_omx_push(void *dec, const uint8_t *data, size_t size, int64_t time_us, bool config);
bool player_omx_drain(void *dec);        /* the end of the stream: every picture is there. False: they did not come */
void *player_omx_pull(void *dec, megler_codec_picture *out);
void player_omx_release(void *pic);
void player_omx_flush(void *dec);
bool player_omx_failed(void *dec);       /* it takes nothing more: another is to be made */
void player_omx_abandon(void *dec);      /* and that one is let go of, by a thread of its own: it may take seconds */
bool player_omx_well(void);              /* the phone's decoder is worth another try: it has not failed just now */
void player_omx_end(void);               /* the process ends: the decoders still open are the phone's again */
bool player_omx_stands(void);            /* a thread of ours stands in the phone's video service */
void player_omx_leave(void);             /* the last thing before its _exit: the app's memory given back, where the phone's video service keeps the process from ending */
void player_omx_close(void *dec);
bool player_own_flag(const char *name);  /* a flag in the app's own folder: <data>/flags/<name> */
/* omxenc.c: the phone's own H.264 encoder, as megler_codec_host has an encoder. */
bool player_omxenc_limits(megler_codec_limits *l);
void *player_omxenc_open(const megler_codec_want *want);
bool player_omxenc_put(void *enc, const megler_codec_picture *p, bool key);
void player_omxenc_end(void *enc);
bool player_omxenc_pull(void *enc, megler_codec_unit *u);
void player_omxenc_bits(void *enc, int bits);
void player_omxenc_close(void *enc);
bool player_omxenc_any(void);
void player_omxenc_give_back(void);
int player_omxenc_try(int w, int h, int pictures, const char *file);   /* --tool encode */
/* wifi.c: the phone's Wi-Fi (WifiManager). */
megler_wifi_host player_wifi_host(void);
/* bluetooth.c: Bluetooth Low Energy, the central's side (android.bluetooth). */
megler_bluetooth_host player_bluetooth_host(void);
void player_devices_apply(void);
bool player_devices_event(bps_event_t *ev);
/* pushed.c: the messages Google sent this app, where megler-push takes them in. */
void player_push_begin(const char *package, const char *storage);
void player_push_look(void);
bool player_push_asked(void);
void player_push_alone(void);
bool player_push_give_way(pid_t other, pid_t (*holder)(void));
bool player_hub_show(const char *key, const char *title, const char *text, int how);
void player_hub_read(const char *key);
bool player_hub_pressed(char *key, size_t cap);
void player_notice_pressed(const char *key);     /* notices.c */
/* location.c: the phone's location (LocationManager), of which devices.c's two are asked. */
void player_location_apply(void);
bool player_location_event(bps_event_t *ev);
bool player_volume_event(bps_event_t *ev);
/* The phone's battery, network and SIM, told the core before the app starts (begin, told) and as they change (phone.c). */
void player_phone_begin(void);
void MEGLER_CB player_look_at_battery(void *user);
void player_phone_told(void);
void player_phone_apply(void);
bool player_phone_event(bps_event_t *ev);
/* The phone's text messages and calls for an app the user has given them to, and whose report says it may have them (phonewatch.c). */
void player_phonewatch(const char *package, const char *report);
megler_media_session_host player_nowplaying_host(const char *name);
void player_nowplaying_apply(void);
bool player_nowplaying_event(bps_event_t *ev);
bool player_nowplaying_has(void);                /* the app is the phone's player: BB10's Now Playing tells of it */

/* devices.c: a place set by hand in Megler's settings instead of the phone's location. */
void player_location_place(double latitude, double longitude);

/* settings.c: Megler's settings (settings.ini in the shared folder) for an app, before it runs. */
void player_settings_apply(const char *package, int *density);
/* settings.c: one setting (an app's, else Megler's; NULL where neither), a setting written, Megler's language. */
const char *player_setting(const char *package, const char *name, char *out, size_t cap);
void player_setting_set(const char *key, const char *value);
const char *player_language(void);
/* permissions.c: the app's dangerous permissions (megler_system_host.permission) and the question, asked on the main loop. */
void player_permissions_app(const char *package, const char *label);
void player_permissions_host(megler_system_host *h);
void player_permissions_apply(void);
bool player_permissions_event(bps_event_t *ev);
bool player_permitted(const char *group);           /* as the app opens the "camera" or the "microphone" (never on the main loop: it may ask the user) */
/* cards.c: the phone's file picker and camera cards (pick, open_saved), its Share (share_text, share), the library's uninstall. */
void player_cards_host(megler_system_host *h, const char *package);
void player_cards_apply(void);
bool player_cards_event(bps_event_t *ev);
/*
 * codec.c: memory for a decoded picture, of `n` bytes, and given back: a few are kept for the next ones, for a picture is a
 * mapping of its own to QNX's heap, and 1 MB of one takes 3 ms to be made and unmade on the Leap, 30 times a second.
 */
unsigned char *player_frame_mem(size_t n);
void player_frame_free(unsigned char *p);
/* codec.c: MediaCodec and MediaPlayer by FFmpeg (all zero where the player is built without it). */
megler_codec_host player_codec_host(void);
int player_codec_try(const char *path);   /* --tool decode */
megler_media_host player_media_host(void);
/* folders.c: the phone's shared folders (Download, Pictures, ...) in the app's /sdcard, as Megler's settings say. */
megler_storage_host player_storage_host(const char *package);
/* A file on the phone by its place in the app's /sdcard ("Documents/list.txt"); false where the app has no such folder. */
bool player_storage_name(const char *path, char *name, size_t cap);
/* settings.c: Google Play services for the app (Google's own from the library, or microG's) and the services framework. */
void player_services(const char *package, const char **gms, const char **gms_splits, const char **gsf, const char **backend);

/* keyboard.c: the touch keyboard and the phone's asks (links, other apps), done on the main loop. */
megler_keyboard_host player_keyboard_host(void);
megler_system_host player_system_host(void);
void player_keyboard_apply(void);
/* installs.c: APKs that the app hands over to be installed, until Megler's library has them. */
void player_installs_host(megler_system_host *h);
void player_installs_apply(void);
bool player_installs_event(bps_event_t *ev);
void player_installs_leave(void);
/* The app ends: an APK that it handed over last is waited for until Megler's library is asked to install it. Not for the main loop's thread. */
void player_installs_settle(void);
/* The app of this name, which is ending, is to be opened again: Megler's library is asked to, by the main loop, and this returns once it was (keyboard.c). */
void player_start_again(const char *package);
/* A string of Megler's by its key, in its language (permissions.c). */
void player_text(const char *key, const char *fallback, char *out, size_t cap);
/* `word` of it, "{app}" say, by what it stands for. */
void player_replace(char *s, size_t cap, const char *word, const char *value);
pthread_t player_main_loop(void);
bool player_keyboard_event(bps_event_t *ev);
bool player_keyboard_back(void);
void player_keyboard_screen(screen_event_t sev);
/* method.c: the phone's own input method for a Java app's text fields (the flag input-method). */
bool player_telex_wanted(void);             /* Megler's own Vietnamese typing is on: by the user's setting or the phone's language */
void player_method_begin(void);
void player_method_field(int kind, int flags);
void player_method_none(void);
bool player_method_on(void);
bool player_method_key(screen_event_t sev);
bool player_keyboard_arrow(int key);
bool player_keyboard_typing(void);           /* a text field has the focus: keys are text */
/* keys.c: fingers on a Passport's keys, which its keyboard feels: the app scrolls by them. `phase` is megler_touch's. */
void player_keys_begin(void);
bool player_keys_touch(screen_event_t ev, int type);
void player_keys_pressed(void);
void player_keys_gone(void);
void player_keys_screen(int phase, int id);
void player_keys_try(float x1, float y1, float x2, float y2, int ms);
/* input.c: a mouse, a game controller, a keyboard of keys. */
void player_input_begin(void);
bool player_input_screen(screen_event_t sev, int type);
bool player_input_key(screen_event_t sev, int extra);   /* `extra`: more of Android's meta than the phone's modifiers say */
bool player_input_android_key(int key, bool down, int mods, int extra);
int player_android_key(unsigned c, int *extra);         /* a character's; 0: none */
int player_key_norm(int sym, int cap);
bool player_has_keys(void);                 /* the phone has keys of its own */
/* capsule.c: what the phone's own Shift and Alt have the next key be, shown in the picture's corner (keyboard.c says it, gpu.c draws it). */
enum { PLAYER_CAPSULE_NONE, PLAYER_CAPSULE_SHIFT, PLAYER_CAPSULE_SHIFT_LOCKED, PLAYER_CAPSULE_ALT, PLAYER_CAPSULE_ALT_LOCKED, PLAYER_CAPSULE_SIDE = 72, PLAYER_CAPSULE_PHONE_W = 74, PLAYER_CAPSULE_PHONE_H = 84 };
void player_capsule_state(int state);
int player_capsule_wanted(void);
int player_capsule_phone(void);                         /* bumped when the phone's own pictures have been read; 0 until then */
bool player_capsule_picture(int state, uint32_t *px, int *w, int *h);   /* at most PLAYER_CAPSULE_PHONE_W x PLAYER_CAPSULE_PHONE_H pixels, 0xAARRGGBB, the colours times alpha; *w and *h: the size filled */
/* keyboard.c: the screen kept on while the app asks (megler_display_host), or under the flag keep-awake. */
megler_display_host player_display_host(void);
void player_awake_apply(void);

/* notices.c: the app's notifications in the BlackBerry Hub, and what the user does with them. */
megler_notification_host player_notices_host(const char *package);
void player_notices_apply(void);
bool player_notices_allowed(void);
bool player_notices_event(bps_event_t *ev);
bool player_notices_invoked(bps_event_t *ev);
/* One of Megler's own: an APK that waits to be installed (installs.c), by a key of its own; and taken away. From any thread. */
void player_notice_install(const char *key, const char *title, const char *text, const char *apk);
void player_notice_gone(const char *key);

/* tool.c: `megler-player --tool ...`, what the library app and the test kit ask (tool.c says what each does). */
int player_tool(int argc, char **argv);

/* gfx.c: the Android root's fonts first (player_gfx_fonts), then the host. */
void player_gfx_fonts(const char *android_root);
megler_gfx_host player_gfx_host(void);
/* images.c: the pictures an app decodes -- JPEG, GIF, BMP -- over the host's own (the stand-in's PNG and ICO). */
void player_images_host(megler_gfx_host *h);
megler_gfx_host player_gfx_timed(megler_gfx_host h);
/*
 * A run of text as FreeType's masks (gfx.c's, kept), for a drawing of its own (gpu.c): each glyph's grey mask -- `key` the
 * same while `gen` is -- and where its top left pixel goes on the canvas under the matrix `m`. False, nothing handed: the
 * matrix is not upright or the paint does not fill.
 */
typedef void (*player_glyph_fn)(void *user, const void *key, unsigned gen, const uint8_t *mask, int w, int h, int pitch, int px, int py);
/* A picture among the run's glyphs (a colour emoji), as large as it is drawn, to go at (px, py) of the canvas. */
int player_gfx_host_fonts(megler_host_font *out, int cap);
typedef void (*player_picture_fn)(void *user, const megler_gfx_image *picture, int px, int py);
bool player_gfx_text_masks(const uint16_t *text, int count, float x, float y, const megler_gfx_paint *paint, void *tf, const float *m,
                           player_glyph_fn fn, player_picture_fn pictures, void *user);
/* gpu.c: the drawing host with the window's canvas drawn on the GPU (unless the flag gfx-soft), the rest by `base`. */
megler_gfx_host player_gpu_host(megler_gfx_host base);
bool player_gpu_shows(void);
/* The GPU made ready for a window of that size beside the app's start (gpu.c). */
void player_gpu_ahead(int width, int height);
/* The phone is short of memory: the pictures kept in the GPU's memory and not drawn lately go, at the next frame. Any thread. */
void player_gpu_trim(void);
/* The apps' code compiled ahead of time (aot.c). */
#ifndef AOT_FOLDER
#define AOT_FOLDER "/accounts/1000/shared/misc/megler/aot"
#endif
void player_in_front(const char *package, bool now);
bool player_other_in_front(const char *beside, char *name, size_t cap);
bool player_code_put(const char *package);
bool player_code_folder(const char *package, bool background, char *out, size_t cap);
bool player_code_next(const char *package, bool in_place, char *out, size_t cap);
bool player_code_made(const char *package);
bool player_compile_rests(const char *package, const char *beside, bool in_place, unsigned least_mb, volatile sig_atomic_t *left);
int player_compile_rested(int *seconds);
void player_compile_suspended(const char *package, bool is);

/* An app out of sight gives its pictures back (hidden.c): soon, by the thread that draws, unless it is seen again before. False: that thread cannot be asked just now. */
bool player_gpu_give(void);
/* The app is out of sight now, or seen; whether it is; and the phone's memory runs short meanwhile (hidden.c). */
void player_hidden(bool hidden);
bool player_is_hidden(void);
void player_hidden_short(void);

#endif
