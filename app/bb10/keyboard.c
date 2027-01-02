/*
 * Megler on BlackBerry 10: the touch keyboard for a Java app's text fields and the phone's clipboard
 * (megler_keyboard_host), and what a Java app asks of the phone (megler_system_host): a link opened, another Megler app
 * started, an app installed, the phone's vibration.
 *
 * BB10's virtual keyboard is BPS's: shown and hidden from the thread BPS was set up on, its layout and Enter key chosen
 * for the field, its height in a BPS event; the keys it types come to the window as Screen's keyboard events, a
 * character's code in KEY_SYM, the editing keys as BB10's KEYCODE_*. The core's calls come from the app's threads: what
 * they want is kept and done by the main loop (player_keyboard_apply), as devices.c does.
 */
#include "player.h"
#include "keylayout.h"
#include "keytext.h"
#include "phonelinks.h"
#include "telex.h"

#include <bps/locale.h>
#include <bps/navigator.h>
#include <bps/navigator_invoke.h>
#include <bps/vibration.h>
#include <bps/virtualkeyboard.h>
#include <clipboard/clipboard.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/keycodes.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* (keylayout.h's layouts are BB10's own; the NDK's header is the one that decides their numbers.) */
typedef char keylayout_values_check[((int)KL_DEFAULT == (int)VIRTUALKEYBOARD_LAYOUT_DEFAULT && (int)KL_URL == (int)VIRTUALKEYBOARD_LAYOUT_URL
    && (int)KL_EMAIL == (int)VIRTUALKEYBOARD_LAYOUT_EMAIL && (int)KL_NUM_PUNC == (int)VIRTUALKEYBOARD_LAYOUT_NUM_PUNC && (int)KL_PHONE == (int)VIRTUALKEYBOARD_LAYOUT_PHONE
    && (int)KL_PIN == (int)VIRTUALKEYBOARD_LAYOUT_PIN && (int)KL_PASSWORD == (int)VIRTUALKEYBOARD_LAYOUT_PASSWORD && (int)KL_NUMBER == (int)VIRTUALKEYBOARD_LAYOUT_NUMBER) ? 1 : -1];

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_want;                        /* 0 nothing, 1 show, 2 hide */
static virtualkeyboard_layout_t g_layout;
static virtualkeyboard_enter_t g_enter;
static bool g_no_help;                    /* the field's kind has no hints to give: the keyboard shows none */
static volatile bool g_num;               /* the field takes numbers only: the keys type their Alt characters, and the Alt sign is shown */
static int g_kind, g_flags;               /* what k_show was last told of the field, for the log */
static bool g_up, g_we_hid;
static volatile bool g_field;             /* a text field has the focus: keys are text */
static int g_shown[3] = { -1, -1, -1 };   /* what k_show was last told of it */
static bool g_afresh;                     /* the field asked for last is to begin afresh in: the input method's to hear of (method.c) */
static bool g_new_field, g_new_text;      /* since the last key: it is another one; the app changed what is in it */
static char g_url[2048], g_launch[512];

static bool number_keys(void);

static void MEGLER_CB k_show(void *user, int kind, int flags, int enter)
{
    virtualkeyboard_layout_t l = (virtualkeyboard_layout_t)keylayout_for(kind, flags);
    virtualkeyboard_enter_t e = VIRTUALKEYBOARD_ENTER_DEFAULT;
    const bool no_help = keylayout_no_help(kind, flags), auto_alt = keylayout_auto_alt(kind, flags);
    (void)user;
    switch (enter) {
    case MEGLER_ENTER_GO: e = VIRTUALKEYBOARD_ENTER_GO; break;
    case MEGLER_ENTER_SEARCH: e = VIRTUALKEYBOARD_ENTER_SEARCH; break;
    case MEGLER_ENTER_SEND: e = VIRTUALKEYBOARD_ENTER_SEND; break;
    case MEGLER_ENTER_NEXT: e = VIRTUALKEYBOARD_ENTER_NEXT; break;
    case MEGLER_ENTER_DONE: e = (flags & MEGLER_KEYBOARD_F_MULTILINE) ? VIRTUALKEYBOARD_ENTER_DEFAULT : VIRTUALKEYBOARD_ENTER_DONE; break;
    default: break;
    }
    pthread_mutex_lock(&g_lock);
    g_layout = l;
    g_enter = e;
    g_no_help = no_help;
    g_num = auto_alt;
    g_want = 1;
    if (!(flags & MEGLER_KEYBOARD_F_AGAIN)) g_new_text = g_afresh = true;
    flags &= ~MEGLER_KEYBOARD_F_AGAIN;
    g_kind = kind;
    g_flags = flags;
    if (!g_field || g_shown[0] != kind || g_shown[1] != flags || g_shown[2] != enter) g_new_field = true;
    g_shown[0] = kind;
    g_shown[1] = flags;
    g_shown[2] = enter;
    g_field = true;
    pthread_mutex_unlock(&g_lock);
    player_wake();
}

static void MEGLER_CB k_hide(void *user)
{
    (void)user;
    pthread_mutex_lock(&g_lock);
    g_want = 2;
    g_field = false;
    g_num = false;
    g_new_field = true;
    pthread_mutex_unlock(&g_lock);
    player_capsule_state(PLAYER_CAPSULE_NONE);
    player_wake();
}

/*
 * The phone's clipboard as Android's: its text alone (text/plain, UTF-8), written as an app copies and read as one asks --
 * a file each time, so what was copied in another app is there. Any thread; libclipboard knows of none, hence the lock.
 */
static pthread_mutex_t g_clip_lock = PTHREAD_MUTEX_INITIALIZER;

static size_t utf8_put(char *d, unsigned c)
{
    if (c < 0x80) return d[0] = (char)c, 1;
    if (c < 0x800) return d[0] = (char)(0xC0 | (c >> 6)), d[1] = (char)(0x80 | (c & 63)), 2;
    if (c < 0x10000) return d[0] = (char)(0xE0 | (c >> 12)), d[1] = (char)(0x80 | ((c >> 6) & 63)), d[2] = (char)(0x80 | (c & 63)), 3;
    return d[0] = (char)(0xF0 | (c >> 18)), d[1] = (char)(0x80 | ((c >> 12) & 63)), d[2] = (char)(0x80 | ((c >> 6) & 63)), d[3] = (char)(0x80 | (c & 63)), 4;
}

static void MEGLER_CB k_write_clipboard(void *user, const uint16_t *text, int length)
{
    char *s = (char *)malloc((size_t)(length > 0 ? length : 0) * 3 + 1);
    size_t n = 0;
    int i, r;
    (void)user;
    if (!s) return;
    for (i = 0; i < length; i++) {
        unsigned c = text[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < length && text[i + 1] >= 0xDC00 && text[i + 1] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (text[++i] - 0xDC00u);
        else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
        n += utf8_put(s + n, c);
    }
    pthread_mutex_lock(&g_clip_lock);
    r = empty_clipboard();
    if (n) r = set_clipboard_data("text/plain", (unsigned)n, s);
    if (r < 0) player_log("clipboard: not written (errno %d)", errno);
    pthread_mutex_unlock(&g_clip_lock);
    free(s);
}

static void MEGLER_CB k_read_clipboard(void *user, megler_clipboard_result result, void *context)
{
    static const uint16_t none[1];
    char *s = NULL;
    uint16_t *t;
    int n = 0, i = 0, out = 0, err;
    (void)user;
    pthread_mutex_lock(&g_clip_lock);
    errno = 0;
    n = (int)get_clipboard_data("text/plain", &s);
    err = errno;
    pthread_mutex_unlock(&g_clip_lock);
    if (n < 0 || !s) {
        /* (No text there is an empty clipboard; anything else is not known, and the app keeps what it copied itself.) */
        if (n == 0 || err == ENOENT) result(context, none, 0);
        free(s);
        return;
    }
    t = (uint16_t *)malloc(((size_t)n + 1) * sizeof(*t));
    while (t && i < n && s[i]) {
        unsigned c = (unsigned char)s[i++];
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= 0x3Fu >> more;
        while (more-- && i < n && ((unsigned char)s[i] & 0xC0) == 0x80) c = c << 6 | ((unsigned char)s[i++] & 63);
        if (c >= 0x10000) t[out++] = (uint16_t)(0xD7C0 + (c >> 10)), t[out++] = (uint16_t)(0xDC00 + (c & 0x3FF));
        else t[out++] = (uint16_t)c;
    }
    if (t) result(context, t, out);
    free(t);
    free(s);
}

megler_keyboard_host player_keyboard_host(void)
{
    megler_keyboard_host h;
    memset(&h, 0, sizeof(h));
    h.show = k_show;
    h.hide = k_hide;
    h.write_clipboard = k_write_clipboard;
    h.read_clipboard = k_read_clipboard;
    return h;
}

/* ------------------------------------------------------------------------------------------------- the phone's asks */

static void MEGLER_CB s_open_url(void *user, const char *uri)
{
    const char *link = phone_link(uri);
    (void)user;
    pthread_mutex_lock(&g_lock);
    snprintf(g_url, sizeof(g_url), "%s", link ? link : uri ? uri : "");
    pthread_mutex_unlock(&g_lock);
    player_wake();
}

/*
 * Whether the phone opens a link: asked before an app is told that something takes it. What it has is known by name (phonelinks.h), and all else is "no": an app that hears so goes its own way, from "tg:" and "fb:" to the
 * page in the web. Until 0.1.0.82 each was handed to BlackBerry 10, which refused it, and the app believed it open.
 */
static bool MEGLER_CB s_can_open(void *user, const char *uri)
{
    (void)user;
    return phone_link(uri) != NULL;
}

/* BlackBerry 10's maps asked for a place, a way or what is looked for (phonelinks.h, phone_map). */
static bool open_map(const char *json)
{
    navigator_invoke_invocation_t *inv = NULL;
    bool ok;
    if (navigator_invoke_invocation_create(&inv) != BPS_SUCCESS) return false;
    navigator_invoke_invocation_set_id(inv, "megler.map");
    navigator_invoke_invocation_set_action(inv, "bb.action.OPEN");
    navigator_invoke_invocation_set_type(inv, PHONE_MAP_TYPE);
    navigator_invoke_invocation_set_data(inv, json, (int)strlen(json) + 1);        /* (its end is sent too, by BlackBerry's own library) */
    ok = navigator_invoke_invocation_send(inv) == BPS_SUCCESS;
    navigator_invoke_invocation_destroy(inv);
    return ok;
}

/* Another app of Megler's, started as its home-screen icon would be: its invoke target, which every BAR Megler makes has. */
static bool MEGLER_CB s_launch(void *user, const char *package, const char *activity)
{
    (void)user;
    (void)activity;
    if (!package || !package[0]) return false;
    pthread_mutex_lock(&g_lock);
    snprintf(g_launch, sizeof(g_launch), "%s", package);
    pthread_mutex_unlock(&g_lock);
    player_wake();
    return true;
}

/*
 * android.os.Vibrator (megler_system_host.vibrate_at): the phone's motor, for up to five seconds at a time, which is all BB10 takes too; an app's
 * patterns are the core's (megler.Vibration). As strongly as the app asks, of BB10's hundred (Alex Nguyen's), and at its full strength, as Android's
 * is, where an app names none: a key's 20 ms are hardly felt with less. BPS is the main loop's, so it is asked there, a few milliseconds later.
 */
static int g_vibrate = -1;                /* milliseconds asked for and not yet begun, 0: to stop; -1: nothing. Under g_lock */
static int g_vibrate_how;                 /* and how strongly, 1 to 100 */
static volatile int g_vibrates = 1;       /* whether the phone has a motor, once asked */

static int MEGLER_CB s_vibrate_at(void *user, int ms, int strength)
{
    const int how = strength < 0 || strength > 255 ? VIBRATION_INTENSITY_HIGH : (strength * VIBRATION_INTENSITY_HIGH + 127) / 255;
    (void)user;
    if (ms >= 0 && g_vibrates) {
        pthread_mutex_lock(&g_lock);
        g_vibrate = ms > 5000 ? 5000 : ms;
        g_vibrate_how = how < 1 ? 1 : how;
        pthread_mutex_unlock(&g_lock);
        player_wake();
    }
    return g_vibrates;
}

static int MEGLER_CB s_vibrate(void *user, int ms) { return s_vibrate_at(user, ms, -1); }

static void vibrate_apply(int ms, int how)
{
    static bool asked, said;
    if (!asked) {
        asked = true;
        g_vibrates = vibration_is_supported() ? 1 : 0;
        if (!g_vibrates) player_log("vibration: this phone has none");
    }
    if (ms < 0 || !g_vibrates) return;
    if (vibration_request(ms ? how : 0, ms) != BPS_SUCCESS && !said) {
        said = true;
        player_log("vibration: refused (errno %d)", errno);
    }
}

static void MEGLER_CB s_to_back(void *user)
{
    (void)user;
    player_put_away();
}

megler_system_host player_system_host(void)
{
    megler_system_host h;
    memset(&h, 0, sizeof(h));
    h.open_url = s_open_url;
    h.can_open = s_can_open;
    h.look_at_battery = player_look_at_battery;
    h.to_back = s_to_back;
    h.web_tabs = true;                     /* (BlackBerry 10's browser is of 2015, and knows no scheme of an app's here) */
    h.launch_app = s_launch;
    player_installs_host(&h);
    h.vibrate = s_vibrate;
    h.vibrate_at = s_vibrate_at;
    return h;
}

/* The library opened on its page Free Up Space, for Android's Settings' Storage ("Free up space"); or, by the same target, asked to open the app of `restart` once it has ended (Library::onInvokedWith). */
static void invoke_library_storage(const char *restart, const char *permissions)
{
    navigator_invoke_invocation_t *inv = NULL;
    char data[300];
    if (navigator_invoke_invocation_create(&inv) != BPS_SUCCESS) return;
    navigator_invoke_invocation_set_target(inv, "megler.library.storage");
    navigator_invoke_invocation_set_action(inv, "bb.action.OPEN");
    navigator_invoke_invocation_set_type(inv, "application/x-megler-storage");
    if (restart || permissions) {
        snprintf(data, sizeof(data), "%s %s", restart ? "restart" : "permissions", restart ? restart : permissions);
        navigator_invoke_invocation_set_data(inv, data, (int)strlen(data));
    }
    player_log(restart ? "start again: Megler asked to open the app once it has ended (%s)" : permissions ? "open: Megler's page of what an app may have (%s)" : "open: Megler's Free Up Space (%s)", navigator_invoke_invocation_send(inv) == BPS_SUCCESS ? "invoked" : "not invoked");
    navigator_invoke_invocation_destroy(inv);
}

/*
 * The app that is ending is to be opened again (player.c, start_again): asked by the main loop, whose BPS is, and waited for, from the thread the app ends on. An app of BlackBerry 10 cannot do that itself: what it starts is
 * ended with it, and so is a program that takes its process' place.
 */
static char g_restart[256];                /* under g_lock */
static volatile int g_restarted;
void player_start_again(const char *package)
{
    int i;
    pthread_mutex_lock(&g_lock);
    snprintf(g_restart, sizeof(g_restart), "%s", package);
    pthread_mutex_unlock(&g_lock);
    if (pthread_equal(pthread_self(), player_main_loop())) {
        player_keyboard_apply();
        return;
    }
    player_wake();
    for (i = 0; i < 150 && !g_restarted; i++) usleep(20000);
}

static void invoke_megler_app(const char *package)
{
    navigator_invoke_invocation_t *inv = NULL;
    char target[600];
    snprintf(target, sizeof(target), "megler.%s.open", package);
    if (navigator_invoke_invocation_create(&inv) != BPS_SUCCESS) return;
    navigator_invoke_invocation_set_target(inv, target);
    navigator_invoke_invocation_set_action(inv, "bb.action.OPEN");
    navigator_invoke_invocation_set_type(inv, "application/x-megler");
    player_log("launch: %s (%s)", package, navigator_invoke_invocation_send(inv) == BPS_SUCCESS ? "invoked" : "not invoked");
    navigator_invoke_invocation_destroy(inv);
}

/* --------------------------------------------------------------------------------------------------- the main loop */

void player_keyboard_apply(void)
{
    int want, vibrate, how, kind, flags;
    bool no_help, afresh;
    char url[2048], launch[512], restart[256];
    pthread_mutex_lock(&g_lock);
    want = g_want;
    g_want = 0;
    kind = g_kind;
    flags = g_flags;
    no_help = g_no_help;
    afresh = g_afresh;
    if (want) g_afresh = false;
    vibrate = g_vibrate;
    how = g_vibrate_how;
    g_vibrate = -1;
    snprintf(url, sizeof(url), "%s", g_url);
    g_url[0] = 0;
    snprintf(launch, sizeof(launch), "%s", g_launch);
    g_launch[0] = 0;
    snprintf(restart, sizeof(restart), "%s", g_restart);
    g_restart[0] = 0;
    pthread_mutex_unlock(&g_lock);
    if (want == 1 && afresh) player_method_field(kind, flags);
    else if (want == 2) player_method_none();
    if (want == 1) {
        static int said_layout = -1, said_enter = -1, said_no_help = -1, said_kind = -1, said_flags = -1, said_alt = -1;
        const bool auto_alt = number_keys();
        if (said_layout != (int)g_layout || said_enter != (int)g_enter || said_no_help != (int)no_help || said_kind != kind || said_flags != flags || said_alt != (int)auto_alt) {
            player_log("keyboard: kind %d, flags 0x%x: layout %d, enter %d, hints %s%s", kind, (unsigned)flags, (int)g_layout, (int)g_enter, no_help ? "off" : "on",
                       auto_alt ? ", numbers by Alt" : "");
            said_layout = (int)g_layout;
            said_enter = (int)g_enter;
            said_no_help = (int)no_help;
            said_kind = kind;
            said_flags = flags;
            said_alt = (int)auto_alt;
        }
        /* (A number field shows the Alt sign from the moment it has the focus, as BlackBerry 10's own number fields do.) */
        {
            static bool there;
            if (auto_alt || there) player_capsule_state(auto_alt ? PLAYER_CAPSULE_ALT_LOCKED : PLAYER_CAPSULE_NONE);
            there = auto_alt;
        }
        {
            /* (v2 is 10.3's, which hides the keyboard's hints; a phone without it gets the options alone.) */
            static void (*v2)(virtualkeyboard_layout_t, virtualkeyboard_enter_t, bool);
            static bool looked;
            if (!looked) {
                looked = true;
                v2 = (void (*)(virtualkeyboard_layout_t, virtualkeyboard_enter_t, bool))dlsym(RTLD_DEFAULT, "virtualkeyboard_change_options_v2");
            }
            if (v2) v2(g_layout, g_enter, no_help);
            else virtualkeyboard_change_options(g_layout, g_enter);
        }
        virtualkeyboard_show();
    } else if (want == 2 && g_up) {
        g_we_hid = true;
        virtualkeyboard_hide();
    }
    if (!strcmp(url, "megler:storage")) {
        invoke_library_storage(NULL, NULL);
    } else if (!strncmp(url, "megler:permissions", 18) && (!url[18] || url[18] == '/')) {
        /* (Android's Settings, "App permissions": the library's list, or the app's settings there.) */
        invoke_library_storage(NULL, url[18] ? url + 19 : "");
    } else if (url[0]) {
        char map[2048], said[300];
        phone_link_said(url, said, sizeof(said));
        if (phone_map(url, map, sizeof(map))) {
            player_log("open: %s (%s)", said, open_map(map) ? "the phone's maps are asked" : "refused");
        } else {
            char *err = NULL;
            /* (A place on the map that names none: the maps as they are.) */
            player_log("open: %s (%s)", said, navigator_invoke(phone_is_map(url) ? "maps://" : url, &err) == BPS_SUCCESS ? "the phone opens it" : err ? err : "refused");
            bps_free(err);
        }
    }
    if (launch[0]) invoke_megler_app(launch);
    if (restart[0]) {
        invoke_library_storage(restart, NULL);
        g_restarted = 1;
    }
    vibrate_apply(vibrate, how);
}

/* BB10 has no Back key but a Classic's: the swipe down is Back. While the keyboard is up it is the keyboard's (megler_keyboard_host). */
bool player_keyboard_back(void)
{
    if (!g_up) return false;
    g_we_hid = false;
    virtualkeyboard_hide();
    return true;
}

static float surface_y(int px)
{
    /* (The screen's height as it is held.) */
    const int tall = g_player.angle == 90 || g_player.angle == 270 ? g_player.screen_w : g_player.screen_h;
    return tall ? (float)px * g_player.surface_h / tall : (float)px;
}

bool player_keyboard_event(bps_event_t *ev)
{
    if (bps_event_get_domain(ev) != virtualkeyboard_get_domain()) return false;
    switch (bps_event_get_code(ev)) {
    case VIRTUALKEYBOARD_EVENT_VISIBLE:
        g_up = true;
        {
            int h = 0;
            if (virtualkeyboard_get_height(&h) == BPS_SUCCESS && h > 0) megler_keyboard_height((int)surface_y(h));
        }
        break;
    case VIRTUALKEYBOARD_EVENT_INFO:
        if (g_up) megler_keyboard_height((int)surface_y(virtualkeyboard_event_get_height(ev)));
        break;
    case VIRTUALKEYBOARD_EVENT_HIDDEN:
        g_up = false;
        megler_keyboard_height(0);
        if (!g_we_hid) megler_keyboard_closed();
        g_we_hid = false;
        break;
    default:
        break;
    }
    return true;
}

static void commit_codepoints(const unsigned *c, int n)
{
    char s[4 * (2 * TX_MOST + 2) + 1];
    int i, at = 0;
    for (i = 0; i < n; i++) at += utf8_put(s + at, c[i]);
    s[at] = 0;
    if (at) megler_text_commit(s);
}

/*
 * Vietnamese by Telex (telex.h), where the setting megler.vietnamese says so and the field is one of plain text: the word before the cursor. The main loop's alone. Not said, it is on where the phone's language is
 * Vietnamese: an app is given the letters of BlackBerry's keyboards as they are typed, and who writes to Android's Messenger in that language cannot know that Megler has a setting for it.
 */
static telex g_telex;
bool player_telex_wanted(void)
{
    static int wanted = -1;
    if (wanted < 0) {
        char v[16];
        if (player_setting(NULL, "vietnamese", v, sizeof(v)) && v[0]) wanted = !strcmp(v, "telex");
        else {
            char *language = NULL, *country = NULL;
            wanted = locale_get(&language, &country) == BPS_SUCCESS && language && !strcmp(language, "vi");
            bps_free(language);
            bps_free(country);
        }
    }
    return wanted > 0;
}

static bool telex_on(void)
{
    static bool said;
    bool plain;
    if (!player_telex_wanted()) return false;
    if (!said) player_log("keyboard: Vietnamese is typed by Telex in fields of plain text");
    said = true;
    pthread_mutex_lock(&g_lock);
    plain = g_field && g_layout == VIRTUALKEYBOARD_LAYOUT_DEFAULT;
    pthread_mutex_unlock(&g_lock);
    return plain;
}

/* `back` characters before the cursor taken away, and what comes in their place. */
static void retype(int back, const unsigned *c, int n)
{
    while (back-- > 0) megler_text_key(MEGLER_TEXT_BACKSPACE);
    commit_codepoints(c, n);
}

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* What letters are typed as (keytext.h), brought up to the field that has the focus now. The main loop's alone. */
static keytext *letters(long now)
{
    static keytext k;
    static bool begun;
    bool field, text;
    if (!begun) {
        char *language = NULL, *country = NULL;
        begun = true;
        k.keys = player_has_keys();
        if (locale_get(&language, &country) == BPS_SUCCESS && language) k.dotted_i = !strcmp(language, "tr") || !strcmp(language, "az");
        bps_free(language);
        bps_free(country);
    }
    pthread_mutex_lock(&g_lock);
    field = g_new_field;
    text = g_new_text;
    g_new_field = g_new_text = false;
    pthread_mutex_unlock(&g_lock);
    if (field) keytext_field(&k, now);
    else if (text) k.last = 0;
    if (field || text) telex_forget(&g_telex);
    return &k;
}

/* How this phone tells of Shift, each way of it once: nobody here has one with keys. By the numbers alone -- which letter it was is never in the log, for it may be of a password. */
static void shift_said(const char *what, int flags, int mods)
{
    static struct { const char *what; int flags, mods; } had[16];
    static int n;
    int i;
    for (i = 0; i < n; i++) if (had[i].what == what && had[i].flags == flags && had[i].mods == mods) return;
    if (n == 16) return;
    had[n].what = what;
    had[n].flags = flags;
    had[n++].mods = mods;
    player_log("keys: %s (flags 0x%x, modifiers 0x%x)", what, (unsigned)flags, (unsigned)mods);
}

/* A Passport, whose Shift is in the row on the screen, which shows by itself what it is at. */
static bool row_phone(void) { return g_player.screen_w >= 1440 && g_player.screen_h >= 1440; }

/*
 * Whether the field takes numbers alone and the phone's keys have them printed as their other characters: they type those then. Not on a phone without keys, where there is no key for the sign to speak of, nor
 * on a Passport, whose numbers are in the row on the screen.
 */
static bool number_keys(void) { return g_num && player_has_keys() && !row_phone(); }

/*
 * What Shift and Alt have the next key be, shown while it is so: BlackBerry 10 shows it in the corner of an app whose fields its own input method types in, and no other. `shift`, `caps`, `alt`: what the key's
 * event says of them.
 */
static void capsule_say(const keytext *k, bool shift, bool caps, bool alt)
{
    int state = PLAYER_CAPSULE_NONE;
    if (!k->keys || row_phone()) return;
    if (k->alt == KX_ALL || number_keys()) state = PLAYER_CAPSULE_ALT_LOCKED;
    else if (alt || k->alt == KX_ONCE) state = PLAYER_CAPSULE_ALT;
    else if (caps || k->next == KX_ALL) state = PLAYER_CAPSULE_SHIFT_LOCKED;
    else if (shift || k->down || k->next == KX_ONCE) state = PLAYER_CAPSULE_SHIFT;
    player_capsule_state(state);
}

static bool a_character(unsigned c) { return c >= 0x20 && !(c >= 0xD800 && c <= 0xDFFF) && !(c >= 0xF000 && c < 0xF900) && c < 0x110000; }

/*
 * With Alt, the key's other character: what the phone tells of a key while Alt is held is that already ('1', with the W it stands on as its cap), and with Alt touched before it the letter, as without. `told`: the
 * symbol or, without one, the cap, before any letters change places. 0: none.
 */
static unsigned alt_character(unsigned told)
{
    const unsigned c = kx_alt(told);
    return c ? c : a_character(told) ? told : 0;
}

/*
 * A key with no field to type in is Android's. With Alt it is the key of its other character, and one that Shift was touched for goes with Shift: what an app reads of keys is what the user means by them. What it was
 * pressed as it is let go of as, whatever Alt and Shift are by then. `sym` is what it is, `told` what the phone says of it before any letters change places. False: Android has none for it.
 */
static bool as_key(screen_event_t sev, keytext *k, int sym, unsigned told, int cap, int flags, int mods)
{
    enum { MOST = 6 };
    static struct { int cap, key, extra; } went[MOST];      /* the keys that are down as something else than they are, by their caps */
    const bool down = (flags & KEY_DOWN) != 0, press = down && !(flags & KEY_REPEAT), alt = (mods & (KEYMOD_ALT | KEYMOD_ALTGR)) != 0;
    int key = 0, extra = 0, i, room = -1, had = -1;
    if (!k->keys) return player_input_key(sev, 0);
    if (!a_character((unsigned)sym)) {
        if (press && sym != KEYCODE_LEFT_ALT && sym != KEYCODE_RIGHT_ALT && sym != KEYCODE_LEFT_SHIFT && sym != KEYCODE_RIGHT_SHIFT) keytext_alt_done(k);
        return player_input_key(sev, 0);
    }
    if (cap <= 0) cap = (int)told;
    for (i = 0; i < MOST; i++) {
        if (went[i].cap == cap) had = i;
        else if (!went[i].cap) room = i;
    }
    if (press) {
        /* (One let go of while a field had the keys is still there.) */
        if (had >= 0) went[had].cap = 0, room = had;
        if (!(mods & KEYMOD_CTRL) && room >= 0) {
            if (alt || k->alt != KX_SMALL) key = player_android_key(alt_character(told), &extra);
            else if (k->next != KX_SMALL && !k->told && !(mods & (KEYMOD_SHIFT | KEYMOD_SHIFT_LOCK | KEYMOD_CAPS_LOCK))) extra = 0x41;
            if (key || extra) went[room].cap = cap, went[room].key = key, went[room].extra = extra;
        }
        keytext_alt_done(k);
        if (k->next == KX_ONCE) k->next = KX_SMALL;
        if (k->down) k->used = true;
    } else if (had >= 0) {
        key = went[had].key;
        extra = went[had].extra;
        if (!down) went[had].cap = 0;
    }
    /* (Alt is in the character.) */
    return key ? player_input_android_key(key, down, mods & ~(KEYMOD_ALT | KEYMOD_ALTGR | KEYMOD_ALT_LOCK | KEYMOD_NUM_LOCK), extra) : player_input_key(sev, extra);
}

/* A key typed on the virtual keyboard (or a Bluetooth one, or the phone's own): Screen's keyboard event. */
void player_keyboard_screen(screen_event_t sev)
{
    static const struct { int sym, key; } edits[] = {
        { KEYCODE_BACKSPACE, MEGLER_TEXT_BACKSPACE }, { KEYCODE_RETURN, MEGLER_TEXT_ENTER }, { KEYCODE_KP_ENTER, MEGLER_TEXT_ENTER }, { KEYCODE_DELETE, MEGLER_TEXT_DELETE },
        { KEYCODE_LEFT, MEGLER_TEXT_LEFT }, { KEYCODE_RIGHT, MEGLER_TEXT_RIGHT }, { KEYCODE_UP, MEGLER_TEXT_UP }, { KEYCODE_DOWN, MEGLER_TEXT_DOWN },
        { KEYCODE_HOME, MEGLER_TEXT_HOME }, { KEYCODE_END, MEGLER_TEXT_END },
    };
    static bool with_shift;                   /* the last letter came with Shift, and Shift was not heard of since */
    const long now = now_ms();
    keytext *const k = letters(now);
    int flags = 0, sym = 0, cap = 0, mods = 0;
    bool shift, caps, alt, other, instead = false;
    unsigned c = 0, told;
    size_t i;
    screen_get_event_property_iv(sev, SCREEN_PROPERTY_KEY_FLAGS, &flags);
    screen_get_event_property_iv(sev, SCREEN_PROPERTY_KEY_SYM, &sym);
    screen_get_event_property_iv(sev, SCREEN_PROPERTY_KEY_CAP, &cap);
    screen_get_event_property_iv(sev, SCREEN_PROPERTY_KEY_MODIFIERS, &mods);
    if (player_method_key(sev)) return;
    if (flags & KEY_DOWN) player_keys_pressed();
    told = (unsigned)((flags & (KEY_SYM_VALID | KEY_SYM_VALID_EX)) && sym != -1 ? sym : cap);
    sym = player_key_norm(sym, cap);
    shift = (mods & (KEYMOD_SHIFT | KEYMOD_SHIFT_LOCK)) != 0;
    caps = (mods & KEYMOD_CAPS_LOCK) != 0;
    /* (Not NumLock, which a Classic's keys have among theirs while Alt is held: a Bluetooth keyboard's may be on for good.) */
    alt = (mods & (KEYMOD_ALT | KEYMOD_ALTGR)) != 0;
    if (sym == KEYCODE_LEFT_ALT || sym == KEYCODE_RIGHT_ALT) {
        keytext_alt(k, (flags & KEY_DOWN) != 0, (flags & KEY_REPEAT) != 0, now);
        alt = (flags & KEY_DOWN) != 0;
    }
    if (sym == KEYCODE_LEFT_SHIFT || sym == KEYCODE_RIGHT_SHIFT) {
        /* (A Passport has no such key, nor has what is on the screen the scan code that a key has.) */
        const bool row = row_phone() || !(flags & KEY_SCAN_VALID);
        keytext_shift(k, (flags & KEY_DOWN) != 0, (flags & KEY_REPEAT) != 0, row, now);
        with_shift = false;
        shift = (flags & KEY_DOWN) != 0;
        if (k->keys) shift_said(!(flags & KEY_DOWN) ? "Shift is let go of" : flags & KEY_REPEAT ? "Shift is held" : "Shift is pressed", flags, mods);
    }
    /* (With no field to type in, or as a shortcut, it is a key: input.c.) */
    if (((!g_field && !g_up) || (mods & KEYMOD_CTRL)) && as_key(sev, k, sym, told, cap, flags, mods)) {
        capsule_say(k, shift, caps, alt);
        return;
    }
    if (!(flags & (KEY_SYM_VALID | KEY_SYM_VALID_EX)) || sym == -1) {
        /* (A key that has no symbol with Shift is the letter on its cap.) */
        if (!shift || (mods & (KEYMOD_CTRL | KEYMOD_ALT | KEYMOD_ALTGR)) || !(flags & KEY_CAP_VALID)) return;
        sym = player_key_norm(cap, cap);
    }
    for (i = 0; i < sizeof(edits) / sizeof(edits[0]); i++)
        if (edits[i].sym == sym) {
            if (!(flags & KEY_DOWN)) return;
            keytext_other(k);
            keytext_alt_done(k);
            capsule_say(k, shift, caps, alt);
            megler_text_key(edits[i].key);
            if (edits[i].key == MEGLER_TEXT_BACKSPACE && telex_on()) {
                unsigned made[2 * TX_MOST + 2];
                int back;
                const int n = telex_back(&g_telex, made, &back);
                retype(back, made, n);
            } else {
                telex_forget(&g_telex);
            }
            return;
        }
    /*
     * A key that is no text -- a Classic's menu, Escape, Tab, the volume's -- is the app's with a field in focus too, as Android's fields have it, pressed and let go. Not Shift, Alt and
     * Sym: they are in the letter that is typed, and a field told of Shift alone would hold it for the arrow that comes next, and select.
     */
    if (sym >= 0xF000 && sym < 0xF900) {
        if ((flags & KEY_DOWN) && sym != KEYCODE_LEFT_SHIFT && sym != KEYCODE_RIGHT_SHIFT && sym != KEYCODE_LEFT_ALT && sym != KEYCODE_RIGHT_ALT) {
            keytext_other(k);
            keytext_alt_done(k);
        }
        capsule_say(k, shift, caps, alt);
        if (sym != 0xF0D3 && sym != KEYCODE_CAPS_LOCK && (sym < KEYCODE_LEFT_SHIFT || sym > KEYCODE_RIGHT_HYPER)) player_input_key(sev, 0);
        return;
    }
    if (!(flags & KEY_DOWN)) return;
    if (!a_character((unsigned)sym)) return;
    if (k->keys && (alt || k->alt != KX_SMALL || number_keys())) c = alt_character(told);
    other = c != 0;
    if (other) keytext_other(k);
    else c = keytext_typed(k, (unsigned)sym, shift, caps, (flags & KEY_REPEAT) != 0, now, &instead);
    keytext_alt_done(k);
    if (!(flags & KEY_REPEAT)) {
        /* (Whether the row's Shift goes out by itself with the letter it was touched for.) */
        if (shift && with_shift && !k->down) shift_said("one more letter came with Shift, which nobody touched since the last", flags, mods);
        with_shift = shift;
    }
    capsule_say(k, shift, caps, alt);
    if (other) shift_said(alt ? "a key came with Alt, and types its other character" : number_keys() ? "a key in a number field types its Alt character" : "a key came after Alt, and types its other character", flags, mods);
    else if (instead) shift_said("a letter is held, and is its capital now", flags, mods);
    else if (c && c != (unsigned)sym) shift_said(shift || caps ? "a small letter came with Shift, and is typed as its capital" : "a small letter came after Shift, and is typed as its capital", flags, mods);
    else if (c && (shift || caps)) shift_said("a character came with Shift, and is typed as it came", flags, mods);
    if (!c) return;
    if (telex_on()) {
        unsigned made[2 * TX_MOST + 2];
        int back;
        const int n = telex_typed(&g_telex, c, instead, made, &back);
        retype(back, made, n);
    } else {
        retype(instead ? 1 : 0, &c, 1);
    }
}

bool player_keyboard_typing(void) { return g_field; }

/* A trackpad's arrow (Android's KEYCODE_DPAD_*, input.c): in a text field its cursor's. False: there is none, and it is a key. */
bool player_keyboard_arrow(int key)
{
    if (!g_field && !g_up) return false;
    megler_text_key(key == 19 ? MEGLER_TEXT_UP : key == 20 ? MEGLER_TEXT_DOWN : key == 21 ? MEGLER_TEXT_LEFT : MEGLER_TEXT_RIGHT);
    return true;
}

/* -------------------------------------------------------------------------------------------- the screen kept on */

/*
 * megler_display_host's window_awake: the screen stays on while a window of the app's asks for it (a video, a game: Android's
 * FLAG_KEEP_SCREEN_ON), as Screen's idle mode of the window says it to BB10; and while the flag keep-awake
 * is in Megler's shared folder (flags/), for an unattended run -- BB10 dims, locks and hides the app otherwise.
 *
 * Not its keep_awake, which counts the last touch as well, against Android's own time to sleep (half an hour, or what
 * Android's Settings say): BB10 counts the touches itself, against the phone's time. And that one takes a shell for one that
 * keeps the screen on until it is told otherwise, so a video begun within that time of a touch was not told of at all: the
 * phone went dark a minute into YouTube's, on a Passport with 0.1.0.78.
 */
static volatile int g_awake_window, g_awake_have = -1;

static void MEGLER_CB d_window_awake(void *user, bool on)
{
    (void)user;
    g_awake_window = on;
    player_wake();
}

megler_display_host player_display_host(void)
{
    megler_display_host h;
    memset(&h, 0, sizeof(h));
    h.window_awake = d_window_awake;
    player_turn_host(&h);
    return h;
}

void player_awake_apply(void)
{
    static int flag = -1;
    int want;
    if (flag < 0) {
        FILE *f = fopen("/accounts/1000/shared/misc/megler/flags/keep-awake", "r");
        flag = f ? 1 : 0;
        if (f) fclose(f);
    }
    want = flag > 0 || g_awake_window;
    if (want == g_awake_have || !g_player.win) return;
    {
        int mode = want ? SCREEN_IDLE_MODE_KEEP_AWAKE : SCREEN_IDLE_MODE_NORMAL;
        int r = screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_IDLE_MODE, &mode);
        player_log("screen: %s%s (%s)", want ? "kept on" : "may sleep", flag > 0 ? " by the flag keep-awake" : "", r == 0 ? "done" : "refused");
    }
    g_awake_have = want;
}
