/*
 * What the phone's keys come to in an app, the whole way from Screen's events (app/bb10/keyboard.c, input.c, keys.c, keytext.h, keytouch.h), tried on a PC with stand-ins for BlackBerry 10: a Passport's and a
 * Classic's Shift in each way they may tell of it, letters held, what goes in the log, and whose a touch is that came by the keys' session. tools/test-keyboard.sh builds and runs it.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static long g_ms = 1000000;
static int fake_gettime(clockid_t id, struct timespec *t) { (void)id; t->tv_sec = g_ms / 1000; t->tv_nsec = g_ms % 1000 * 1000000; return 0; }
#define clock_gettime fake_gettime
#define now_ms keyboard_now_ms
#include "../app/bb10/keyboard.c"
#undef now_ms
#include "../app/bb10/input.c"
#undef FLAGS
#include "../app/bb10/keys.c"
#undef clock_gettime

static int g_checks, g_failed;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); } } while (0)

/* The app: its field, and the keys and fingers it got. */
struct player g_player;
static char g_text[256], g_got[512], g_log[8192];
static int g_backspaces, g_fingers, g_taken_back;

void megler_text_commit(const char *s) { strncat(g_text, s, sizeof(g_text) - strlen(g_text) - 1); }
void megler_text_key(int key)
{
    size_t n = strlen(g_text);
    if (key != MEGLER_TEXT_BACKSPACE) { snprintf(g_got + strlen(g_got), sizeof(g_got) - strlen(g_got), "<%d>", key); return; }
    g_backspaces++;
    if (n) { do n--; while (n && ((unsigned char)g_text[n] & 0xC0) == 0x80); g_text[n] = 0; }
}
void megler_key_meta(int key, bool down, int meta) { snprintf(g_got + strlen(g_got), sizeof(g_got) - strlen(g_got), "%c%d/%x ", down ? '+' : '-', key, (unsigned)meta); }
void megler_touch(int phase, int id, float x, float y) { (void)id; (void)x; (void)y; g_fingers += phase == 0; g_taken_back += phase == 3; }
void player_log(const char *fmt, ...)
{
    const size_t n = strlen(g_log);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_log + n, sizeof(g_log) - n - 2, fmt, ap);
    va_end(ap);
    strcat(g_log, "\n");
}

/* (The input method has a test of its own, tools/test-method.c: here there is none.) */
static int g_method_fields, g_method_none;
void player_method_field(int kind, int flags) { (void)kind; (void)flags; g_method_fields++; }
void player_method_none(void) { g_method_none++; }
bool player_method_key(screen_event_t sev) { (void)sev; return false; }
void player_wake(void) { }
static int g_capsule, g_redrawn;
void player_capsule_state(int state) { g_redrawn += g_capsule != state; g_capsule = state; }
bool player_nowplaying_has(void) { return false; }
void megler_input_device(int id, int kind, bool there, const char *name, int vendor, int product) { (void)id; (void)kind; (void)there; (void)name; (void)vendor; (void)product; }

/* The phone. */
int empty_clipboard(void) { return 0; }
int set_clipboard_data(const char *type, const unsigned int n, const char *data) { (void)type; (void)n; (void)data; return 0; }
unsigned int get_clipboard_data(const char *type, char **data) { (void)type; *data = NULL; return 0; }
int vibration_request(int how, int ms) { (void)how; (void)ms; return BPS_SUCCESS; }
static int g_keyboard = DEVICEINFO_KEYBOARD_PRESENT;
static const char *g_language = "en", *g_letters, *g_vietnamese;
const char *player_setting(const char *package, const char *name, char *out, size_t cap)
{
    const char *v = !strcmp(name, "letters") ? g_letters : !strcmp(name, "vietnamese") ? g_vietnamese : NULL;
    (void)package;
    if (!v) return NULL;
    snprintf(out, cap, "%s", v);
    return out;
}
static struct { int type, flags, sym, cap, mods, id, at[2], place[2]; bool no_source; void *window, *session, *device; } E;
static int g_device_number = 3;
int deviceinfo_get_details(deviceinfo_details_t **d) { *d = (deviceinfo_details_t *)&g_keyboard; return BPS_SUCCESS; }
int deviceinfo_details_get_keyboard(deviceinfo_details_t *d) { return *(int *)d; }
void deviceinfo_free_details(deviceinfo_details_t **d) { *d = NULL; }
int locale_get(char **language, char **country) { *language = strdup(g_language); *country = strdup("XX"); return BPS_SUCCESS; }
void bps_free(void *p) { free(p); }
int screen_get_event_property_iv(screen_event_t ev, int name, int *v)
{
    (void)ev;
    switch (name) {
    case SCREEN_PROPERTY_TYPE: *v = E.type; return 0;
    case SCREEN_PROPERTY_FLAGS: *v = E.flags; return 0;
    case SCREEN_PROPERTY_SYM: *v = E.sym; return 0;
    case SCREEN_PROPERTY_KEY_CAP: *v = E.cap; return 0;
    case SCREEN_PROPERTY_MODIFIERS: *v = E.mods; return 0;
    case SCREEN_PROPERTY_TOUCH_ID: *v = E.id; return 0;
    case SCREEN_PROPERTY_SOURCE_POSITION: if (E.no_source) return -1; v[0] = E.at[0]; v[1] = E.at[1]; return 0;
    case SCREEN_PROPERTY_POSITION: v[0] = E.place[0]; v[1] = E.place[1]; return 0;
    default: return -1;
    }
}
int screen_get_event_property_pv(screen_event_t ev, int name, void **v)
{
    (void)ev;
    switch (name) {
    case SCREEN_PROPERTY_WINDOW: *v = E.window; return 0;
    case SCREEN_PROPERTY_SESSION: *v = E.session; return 0;
    case SCREEN_PROPERTY_DEVICE: *v = E.device; return 0;
    default: return -1;
    }
}
int screen_get_device_property_iv(screen_device_t d, int name, int *v) { (void)d; *v = name == SCREEN_PROPERTY_ID ? g_device_number : 0; return 0; }
int screen_get_device_property_cv(screen_device_t d, int name, int n, char *v) { (void)d; (void)name; snprintf(v, (size_t)n, "touch_keypad"); return 0; }
int screen_create_session_type(screen_session_t *s, screen_context_t c, int type) { (void)c; (void)type; *s = (screen_session_t)&g_text; return 0; }
int screen_set_session_property_iv(screen_session_t s, int name, const int *v) { (void)s; (void)name; (void)v; return 0; }

#define EV ((screen_event_t)&E)
#define OWN 0x2e0                                 /* the flags of a Passport's own keys, as its log has them */

static void key(int sym, int flags, int mods) { E.type = SCREEN_EVENT_KEYBOARD; E.sym = sym; E.cap = sym >= 'A' && sym <= 'Z' ? sym + 32 : sym; E.flags = flags; E.mods = mods; player_keyboard_screen(EV); }
static void press(int sym, int mods) { g_ms += 60; key(sym, OWN | KEY_DOWN, mods); g_ms += 60; key(sym, OWN, mods); }
static void type(const char *s, int mods) { while (*s) press((unsigned char)*s++, mods); }
static void hold(int sym, int mods)
{
    int i;
    key(sym, OWN | KEY_DOWN, mods);
    g_ms += 500;
    for (i = 0; i < 8; i++) key(sym, OWN | KEY_DOWN | KEY_REPEAT, mods), g_ms += 50;
    key(sym, OWN, mods);
}
/* A key as a Classic's come while Alt is held: the symbol is its other character by itself, with NumLock among the modifiers, the cap its letter. */
static void alt_key(int c, int letter, int flags, int mods) { g_ms += 60; E.type = SCREEN_EVENT_KEYBOARD; E.sym = c; E.cap = letter; E.flags = flags; E.mods = mods; player_keyboard_screen(EV); }
static void with_alt(int c, int letter) { alt_key(c, letter, OWN | KEY_DOWN, KEYMOD_ALT | KEYMOD_NUM_LOCK); alt_key(c, letter, OWN, KEYMOD_ALT | KEYMOD_NUM_LOCK); }
/* Alt touched and let go of, the end of it without a modifier; `sym`: a Q10 tells of it by the low byte. */
static void alt_tap(int sym) { g_ms += 60; key(sym, OWN | KEY_DOWN, KEYMOD_ALT); g_ms += 60; key(sym, OWN, 0); }
/* The row's Shift on the screen, as it may be told: without a scan code. */
static void row_shift(int ms) { g_ms += 60; key(KEYCODE_LEFT_SHIFT, 0xC1, 0); g_ms += ms; key(KEYCODE_LEFT_SHIFT, 0xC0, 0); }

static megler_keyboard_host H;
static void field(int kind, int flags) { g_ms += 5000; H.hide(NULL); H.show(NULL, kind, flags, MEGLER_ENTER_DONE); g_text[0] = g_got[0] = 0; g_backspaces = 0; }
#define IS(want) do { g_checks++; if (strcmp(g_text, want)) { g_failed++; printf("FAIL %s:%d: \"%s\", not \"%s\"\n", __func__, __LINE__, g_text, want); } } while (0)

/* A Passport whose row's Shift is among the letters' modifiers, for one letter, and on until it is touched again; its touches told of too. */
static void in_letters(void)
{
    int i;
    for (i = 0; i < 2; i++) {
        field(MEGLER_KEYBOARD_TEXT, 0); if (i) row_shift(80); press('h', KEYMOD_SHIFT); type("ello", 0); IS("Hello");
        field(MEGLER_KEYBOARD_TEXT, 0); if (i) row_shift(80); type("he", KEYMOD_SHIFT); if (i) row_shift(80); type("llo", 0); IS("HEllo");
        field(MEGLER_KEYBOARD_TEXT, 0); if (i) row_shift(900); type("usa", KEYMOD_SHIFT_LOCK); type("usa", KEYMOD_CAPS_LOCK); if (i) row_shift(80), row_shift(80); type("x", 0); IS("USAUSAx");
        field(MEGLER_KEYBOARD_TEXT, 0); if (i) row_shift(80); press('H', KEYMOD_SHIFT); type("ello", 0); IS("Hello");
    }
    /* A key without a symbol where Shift is. */
    field(MEGLER_KEYBOARD_TEXT, 0);
    g_ms += 60; E.type = SCREEN_EVENT_KEYBOARD; E.sym = -1; E.cap = 'q'; E.flags = OWN | KEY_DOWN; E.mods = KEYMOD_SHIFT; player_keyboard_screen(EV); IS("Q");
    E.mods = 0; player_keyboard_screen(EV); E.flags = 0x2a1; E.mods = KEYMOD_ALT | KEYMOD_SHIFT; player_keyboard_screen(EV); IS("Q");
    /* Letters of other alphabets. */
    field(MEGLER_KEYBOARD_TEXT, 0); press(0x43F, KEYMOD_SHIFT); press(0x440, 0); hold(0x451, 0); IS("\xD0\x9F\xD1\x80\xD0\x81");
    /* Enter, the arrows and the shortcuts are what they were. */
    field(MEGLER_KEYBOARD_TEXT, 0); press(KEYCODE_RETURN, 0); press(KEYCODE_LEFT, 0); press('v', KEYMOD_CTRL); IS(""); CHECK(!strcmp(g_got, "<2><4>+50/3000 -50/3000 "));
}

/* A Passport that tells of its row's Shift by events alone. */
static void by_events(void)
{
    field(MEGLER_KEYBOARD_TEXT, 0); row_shift(80); type("hello ", 0); row_shift(80); type("you", 0); IS("Hello You");
    field(MEGLER_KEYBOARD_TEXT, 0); row_shift(900); type("hello", 0); row_shift(80); type("you", 0); IS("HELLOyou");
    field(MEGLER_KEYBOARD_TEXT, 0); press(KEYCODE_LEFT_SHIFT, 0); type("hi", 0); IS("Hi");
    /* A letter held; a Backspace held. */
    field(MEGLER_KEYBOARD_TEXT, 0); hold('h', 0); type("ello", 0); IS("Hello"); CHECK(g_backspaces == 1);
    hold(KEYCODE_BACKSPACE, 0); IS("");
    field(MEGLER_KEYBOARD_TEXT, 0); hold('5', 0); IS("555555555");
    /* Shift touched as the app is still showing the field; and left on in another field. */
    field(MEGLER_KEYBOARD_TEXT, 0); g_ms += 5000; H.hide(NULL); row_shift(80); g_ms += 400; H.show(NULL, MEGLER_KEYBOARD_EMAIL, 0, MEGLER_ENTER_NEXT); g_text[0] = 0; type("hi", 0); IS("Hi");
    row_shift(900); type("a", 0); g_ms += 2000; H.show(NULL, MEGLER_KEYBOARD_PASSWORD, 0, MEGLER_ENTER_DONE); type("b", 0); IS("HiAb");
    /* The app sets the text again and asks for the keyboard afresh as each letter comes: all letters stay capitals, and nothing is taken away from what it made of it. */
    field(MEGLER_KEYBOARD_TEXT, 0); row_shift(900); press('a', 0); H.show(NULL, MEGLER_KEYBOARD_TEXT, 0, MEGLER_ENTER_DONE); press('b', 0); H.show(NULL, MEGLER_KEYBOARD_TEXT, 0, MEGLER_ENTER_DONE); press('c', 0); IS("ABC");
    row_shift(80); key('d', OWN | KEY_DOWN, 0); H.show(NULL, MEGLER_KEYBOARD_TEXT, 0, MEGLER_ENTER_DONE); g_ms += 500; key('d', OWN | KEY_DOWN | KEY_REPEAT, 0); IS("ABCd"); CHECK(!g_backspaces);
    key('e', OWN | KEY_DOWN, 0); H.show(NULL, MEGLER_KEYBOARD_TEXT, MEGLER_KEYBOARD_F_AGAIN, MEGLER_ENTER_DONE); g_ms += 500; key('e', OWN | KEY_DOWN | KEY_REPEAT, 0); IS("ABCdE");
}

static void classic(void)
{
    g_player.screen_w = g_player.screen_h = g_player.surface_w = g_player.surface_h = g_player.upright_w = 720;
    /* Shift held, by its low byte as a Q10 has it; the letters small, and capitals already. */
    field(MEGLER_KEYBOARD_TEXT, 0);
    key(0xE1, OWN | KEY_DOWN, 1); press('h', KEYMOD_SHIFT); press('I', KEYMOD_SHIFT); key(0xE1, OWN, 0); type("you", 0); IS("HIyou");
    /* Pressed first. A letter with Shift whose press another app had. */
    press(KEYCODE_RIGHT_SHIFT, 1); type("abc", 0); press('d', KEYMOD_SHIFT); press(KEYCODE_RIGHT_SHIFT, 1); type("ef", 0); IS("HIyouAbcDEf");
    /* Menu and Sym in a field. */
    g_got[0] = 0; press(KEYCODE_MENU, 0); press(0xF0D3, 0); press(KEYCODE_LEFT_SHIFT, 1); type("z", 0); IS("HIyouAbcDEfZ"); CHECK(!strcmp(g_got, "+82/0 -82/0 "));
    /* With no field to type in they are keys, Shift with them. */
    g_ms += 5000; H.hide(NULL); g_text[0] = g_got[0] = 0; key(KEYCODE_LEFT_SHIFT, OWN | KEY_DOWN, 1); press('w', KEYMOD_SHIFT); key(KEYCODE_LEFT_SHIFT, OWN, 0); press('w', KEYMOD_SHIFT_LOCK); IS("");
    CHECK(!strcmp(g_got, "+59/41 +51/41 -51/41 -59/0 +51/41 -51/41 "));
}

/* A Classic's Alt, and a Q10's: held, touched once for a key, twice for all, a third time for none; in a field and with none; and what is shown of it and of Shift. */
static void alt(void)
{
    static const int syms[2] = { KEYCODE_LEFT_ALT, 0xE9 };
    int i;
    g_player.screen_w = g_player.screen_h = g_player.surface_w = g_player.surface_h = g_player.upright_w = 720;
    for (i = 0; i < 2; i++) {
        const int a = syms[i];
        field(MEGLER_KEYBOARD_TEXT, 0);
        key(a, OWN | KEY_DOWN, KEYMOD_ALT); CHECK(g_capsule == PLAYER_CAPSULE_ALT); with_alt('1', 'w'); with_alt('?', 'v'); press('w', KEYMOD_ALT); key(a, OWN, 0); CHECK(g_capsule == PLAYER_CAPSULE_NONE); type("w", 0); IS("1?1w");
        alt_tap(a); CHECK(g_capsule == PLAYER_CAPSULE_ALT); type("e", 0); CHECK(g_capsule == PLAYER_CAPSULE_NONE); type("e", 0); IS("1?1w2e");
        alt_tap(a); alt_tap(a); CHECK(g_capsule == PLAYER_CAPSULE_ALT_LOCKED); type("q w", 0); CHECK(g_capsule == PLAYER_CAPSULE_ALT_LOCKED); alt_tap(a); CHECK(g_capsule == PLAYER_CAPSULE_NONE); type("z", 0); IS("1?1w2e# 1z");
        /* For the next key, whatever that is; a key held is typed once. */
        field(MEGLER_KEYBOARD_TEXT, 0); alt_tap(a); press(KEYCODE_BACKSPACE, 0); type("w", 0); alt_tap(a); press(KEYCODE_MENU, 0); type("w", 0); alt_tap(a); hold('w', 0); IS("ww1");
        /* With Shift: a sign has no capital, and the next letter is small. */
        field(MEGLER_KEYBOARD_TEXT, 0); press(KEYCODE_LEFT_SHIFT, 1); CHECK(g_capsule == PLAYER_CAPSULE_SHIFT); type("a", 0); CHECK(g_capsule == PLAYER_CAPSULE_NONE); type("b", 0);
        press(KEYCODE_LEFT_SHIFT, 1); g_ms += 700; press(KEYCODE_LEFT_SHIFT, 1); CHECK(g_capsule == PLAYER_CAPSULE_SHIFT_LOCKED); type("cd", 0); alt_tap(a); type("w", 0); CHECK(g_capsule == PLAYER_CAPSULE_SHIFT_LOCKED);
        press(KEYCODE_LEFT_SHIFT, 1); CHECK(g_capsule == PLAYER_CAPSULE_NONE); type("e", 0); IS("AbCD1e");
        /* The field goes: nothing is shown any more. */
        alt_tap(a); H.hide(NULL); CHECK(g_capsule == PLAYER_CAPSULE_NONE);
        /* With no field: the character's key, Alt not with it; let go of as what it was pressed as, though Alt went first. */
        g_ms += 5000; g_text[0] = g_got[0] = 0;
        key(a, OWN | KEY_DOWN, KEYMOD_ALT); with_alt('1', 'w'); alt_key('?', 'v', OWN | KEY_DOWN, KEYMOD_ALT); key(a, OWN, 0); alt_key('v', 'v', OWN, 0);
        CHECK(!strcmp(g_got, "+57/12 +8/200000 -8/200000 +76/41 -57/0 -76/41 ") || !strcmp(g_got, "+57/12 +8/0 -8/0 +76/41 -57/0 -76/41 "));
        g_got[0] = 0; alt_tap(a); type("wx", 0); CHECK(!strcmp(g_got, "+57/12 -57/0 +8/0 -8/0 +52/0 -52/0 "));
        g_got[0] = 0; alt_tap(a); alt_tap(a); type("wx", 0); alt_tap(a); type("z", 0); CHECK(!strcmp(g_got, "+57/12 -57/0 +57/12 -57/0 +8/0 -8/0 +15/0 -15/0 +57/12 -57/0 +54/0 -54/0 "));
        /* Shift touched for a letter goes with it. */
        g_got[0] = 0; press(KEYCODE_LEFT_SHIFT, 1); type("ww", 0); CHECK(!strcmp(g_got, "+59/41 -59/41 +51/41 -51/41 +51/0 -51/0 ") || !strcmp(g_got, "+59/0 -59/0 +51/41 -51/41 +51/0 -51/0 "));
        IS("");
    }
    CHECK(g_redrawn > 0);
}

/* Alt where letters change places: the key's place has the sign, whatever letter it types. */
static void alt_azerty(void)
{
    g_letters = "azerty";
    g_player.screen_w = g_player.screen_h = g_player.surface_w = g_player.surface_h = g_player.upright_w = 720;
    field(MEGLER_KEYBOARD_TEXT, 0); alt_tap(KEYCODE_LEFT_ALT); type("qq", 0); alt_tap(KEYCODE_LEFT_ALT); type("ww", 0); IS("#a1z");
}

/* A phone without keys: the keyboard on its screen, and a Bluetooth one. */
static void on_screen(void)
{
    g_keyboard = DEVICEINFO_KEYBOARD_NOT_PRESENT;
    g_player.screen_w = g_player.surface_w = g_player.upright_w = 720;
    g_player.screen_h = g_player.surface_h = 1280;
    field(MEGLER_KEYBOARD_TEXT, 0); key('H', 0xC1, 0); key('H', 0xC0, 0); type("ello", 0); row_shift(900); type("you", 0); IS("Helloyou");
    press('a', KEYMOD_SHIFT); press('b', KEYMOD_CAPS_LOCK); press('c', KEYMOD_SHIFT | KEYMOD_CAPS_LOCK); hold('d', 0); IS("HelloyouABcddddddddd");
    press(0xE9, 0); IS("HelloyouABcddddddddd\xC3\xA9");
}

static void turkish(void)
{
    g_language = "tr";
    field(MEGLER_KEYBOARD_TEXT, 0); press('i', KEYMOD_SHIFT); press(0x131, KEYMOD_SHIFT); hold('i', 0); IS("\xC4\xB0I\xC4\xB0");
}

/* Keys that are printed AZERTY, and QWERTY typed on them: letters, capitals, a letter held, a key without a symbol, a shortcut. */
static void azerty(void)
{
    g_letters = "azerty";
    field(MEGLER_KEYBOARD_TEXT, 0); type("aqzw", 0); press('a', KEYMOD_SHIFT); type("bm1 ", 0); IS("qawzQbm1 ");
    field(MEGLER_KEYBOARD_TEXT, 0); hold('q', 0); type("znd", 0); IS("Awnd");
    field(MEGLER_KEYBOARD_PASSWORD, 0); type("azerty", 0); IS("qwerty");
    field(MEGLER_KEYBOARD_TEXT, 0);
    g_ms += 60; E.type = SCREEN_EVENT_KEYBOARD; E.sym = -1; E.cap = 'q'; E.flags = OWN | KEY_DOWN; E.mods = KEYMOD_SHIFT; player_keyboard_screen(EV); IS("A");
    field(MEGLER_KEYBOARD_TEXT, 0); press('q', KEYMOD_CTRL); IS(""); CHECK(!strcmp(g_got, "+29/3000 -29/3000 "));
    field(MEGLER_KEYBOARD_TEXT, 0); press(KEYCODE_BACKSPACE, 0); press(KEYCODE_RETURN, 0); CHECK(g_backspaces == 1 && !strcmp(g_got, "<2>"));
}

/* Vietnamese by Telex: in a field of plain text, with capitals of each kind, Backspace, and what ends a word. */
static void vietnamese(void)
{
    g_vietnamese = "telex";
    field(MEGLER_KEYBOARD_TEXT, 0); type("tieesng vieejt", 0); IS("ti\xE1\xBA\xBFng vi\xE1\xBB\x87t");
    field(MEGLER_KEYBOARD_TEXT, 0); hold('d', 0); type("daf nawxng", 0); IS("\xC4\x90\xC3\xA0 n\xE1\xBA\xB5ng");
    field(MEGLER_KEYBOARD_TEXT, 0); press('d', KEYMOD_SHIFT); type("daf", 0); IS("\xC4\x90\xC3\xA0");
    field(MEGLER_KEYBOARD_TEXT, 0); type("vieejt", 0); press(KEYCODE_BACKSPACE, 0); type("t", 0); IS("vi\xE1\xBB\x87t");
    field(MEGLER_KEYBOARD_TEXT, 0); type("ash", 0); IS("ash"); press(KEYCODE_BACKSPACE, 0); IS("\xC3\xA1");
    /* The cursor elsewhere, or the text another: a word of its own. */
    field(MEGLER_KEYBOARD_TEXT, 0); type("a", 0); press(KEYCODE_LEFT, 0); type("a", 0); IS("aa");
    field(MEGLER_KEYBOARD_TEXT, 0); type("a", 0); H.show(NULL, MEGLER_KEYBOARD_TEXT, 0, MEGLER_ENTER_DONE); type("a", 0); IS("aa");
    field(MEGLER_KEYBOARD_TEXT, 0); type("a", 0); H.show(NULL, MEGLER_KEYBOARD_TEXT, MEGLER_KEYBOARD_F_AGAIN, MEGLER_ENTER_DONE); type("a", 0); IS("\xC3\xA2");
    /* Not where it is no text. */
    field(MEGLER_KEYBOARD_PASSWORD, 0); type("aas", 0); IS("aas");
    field(MEGLER_KEYBOARD_EMAIL, 0); type("aas", 0); hold('b', 0); IS("aasB");
    field(MEGLER_KEYBOARD_TEXT, 0); type("a.s", 0); IS("a.s");
}

static void touch(int type, int id, int x, int y) { E.type = type; E.id = id; E.at[0] = E.place[0] = x; E.at[1] = E.place[1] = y; g_ms += 10; CHECK(player_keys_touch(EV, type)); }
static int slide(int x, int y1, int y2)
{
    int i, had = g_fingers;
    g_ms += 2000;
    touch(SCREEN_EVENT_MTOUCH_TOUCH, 0, x, y1);
    for (i = 1; i <= 12; i++) touch(SCREEN_EVENT_MTOUCH_MOVE, 0, x, y1 + (y2 - y1) * i / 12);
    touch(SCREEN_EVENT_MTOUCH_RELEASE, 0, x, y2);
    return g_fingers - had;
}
static void fingers(void)
{
    static int device;
    memset(&E, 0, sizeof(E));
    H.hide(NULL);
    CHECK(!player_keys_touch(EV, SCREEN_EVENT_MTOUCH_TOUCH));              /* (before the session is) */
    player_keys_begin();
    E.session = g_session;
    /* A device of the keys: by its place in its own source, wherever that is. */
    E.device = &device; g_device_number = 3; E.flags = SCREEN_FLAG_SOURCE_POSITION_VALID; CHECK(slide(700, 1900, 1500) == 1); E.flags = 0; CHECK(slide(700, 400, 100) == 1);
    /* The screen's. */
    g_device_number = 0; CHECK(slide(700, 1900, 1500) == 0);
    /* No device: theirs below the screen, by either place; the screen's own on it. */
    E.device = NULL; E.flags = SCREEN_FLAG_POSITION_VALID; E.no_source = true; CHECK(slide(700, 1900, 1500) == 1); CHECK(slide(700, 1200, 700) == 0); CHECK(slide(700, 1500, 900) == 1);
    E.no_source = false; CHECK(slide(700, 1900, 1500) == 1); CHECK(slide(700, 1200, 1700) == 0);
    E.flags = 0; CHECK(slide(700, 1900, 1500) == 1); CHECK(slide(700, 1200, 700) == 0);
    /* (The one place good, the other said and wrong.) */
    { static int once; E.type = SCREEN_EVENT_MTOUCH_TOUCH; E.flags = SCREEN_FLAG_POSITION_VALID; E.at[0] = E.at[1] = 5; E.place[0] = 700; E.place[1] = 1900; once = g_fingers; g_ms += 2000; CHECK(player_keys_touch(EV, E.type));
      E.type = SCREEN_EVENT_MTOUCH_MOVE; E.place[1] = 1500; CHECK(player_keys_touch(EV, E.type)); CHECK(g_fingers == once + 1);
      CHECK(!g_taken_back); player_keys_gone(); CHECK(g_taken_back == 1); once = g_fingers; E.place[1] = 1300; CHECK(player_keys_touch(EV, E.type)); CHECK(g_fingers == once); }
    /* A window's touch is the app's, and another session's. */
    E.window = &device; CHECK(!player_keys_touch(EV, SCREEN_EVENT_MTOUCH_TOUCH)); E.window = NULL; E.session = &device; CHECK(!player_keys_touch(EV, SCREEN_EVENT_MTOUCH_TOUCH));
}

/* The screen kept on: as long as a window of the app's asks for it, from the moment it does, however short ago the last touch was. */
static int g_idle = -1, g_idle_told;
int screen_set_window_property_iv(screen_window_t win, int what, const int *v)
{
    (void)win;
    if (what == SCREEN_PROPERTY_IDLE_MODE) { g_idle = *v; g_idle_told++; }
    return 0;
}
void player_turn_host(megler_display_host *h) { (void)h; }
static void awake(void)
{
    const megler_display_host h = player_display_host();
    g_player.win = (screen_window_t)&g_player;
    player_awake_apply();
    CHECK(g_idle_told == 1 && g_idle == SCREEN_IDLE_MODE_NORMAL);
    CHECK(h.window_awake != NULL);
    /* (The core's keep_awake begins as if the screen were on already, for as long as Android's time to sleep after a touch: a video that begins then is not told of.) */
    CHECK(!h.keep_awake);
    h.window_awake(h.user, true);
    player_awake_apply();
    CHECK(g_idle_told == 2 && g_idle == SCREEN_IDLE_MODE_KEEP_AWAKE);
    player_awake_apply();
    h.window_awake(h.user, true);
    player_awake_apply();
    CHECK(g_idle_told == 2);
    h.window_awake(h.user, false);
    player_awake_apply();
    CHECK(g_idle_told == 3 && g_idle == SCREEN_IDLE_MODE_NORMAL);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*run)(void); } parts[] = { { "letters", in_letters }, { "events", by_events }, { "classic", classic }, { "screen", on_screen }, { "turkish", turkish }, { "fingers", fingers },
                                                                            { "awake", awake }, { "azerty", azerty }, { "vietnamese", vietnamese }, { "alt", alt }, { "alt-azerty", alt_azerty } };
    size_t i;
    char *line;
    g_player.screen_w = g_player.screen_h = 1440;
    g_player.surface_w = g_player.surface_h = g_player.upright_w = 1280;
    g_player.density = 427;
    H = player_keyboard_host();
    for (i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) if (argc > 1 && !strcmp(argv[1], parts[i].name)) parts[i].run();
    /* (Nothing typed is in the log.) */
    for (line = strtok(g_log, "\n"); line; line = strtok(NULL, "\n")) printf("    %s\n", line);
    printf("%s: %d checks, %d failed\n", argc > 1 ? argv[1] : "?", g_checks, g_failed);
    return g_failed != 0 || !g_checks;
}
