/*
 * Megler on BlackBerry 10: a Java app's text fields served by the phone's own input method, as those of BlackBerry's apps are -- words
 * suggested and corrected, capitals at the start of a sentence, Sym, a Passport's row, Chinese and Japanese, the languages its user has.
 * On phones without keys of their own (it was tried on a Leap), but for those whose user has Megler's own Vietnamese typing (telex.h), which it would take the place of. Of the
 * flags in Megler's shared folder input-method asks for it on any phone, no-input-method leaves it out. Where it is not used, or without the library, or once the service has
 * failed, keys are typed as keyboard.c types them.
 *
 * What is typed comes as before, by Screen's keyboard events; here it goes to the input method first, which calls back with what
 * the field is to do (imf.h): compose, commit, take away -- megler_text_edit -- and asks what is round the cursor. A key it has no use for it
 * sends back, and that is typed.
 *
 * Everything asked of the library is asked on one thread of its own (m_main), in the order of the queue: opening a field, a key, the
 * cursor's having moved. The library's calls back come on a thread of the library's, after the call that gave it the key, and wait for the app itself (FIELD_MS). The service has been
 * seen not to answer, for good: then either that thread stands or nothing comes back (g_out); the main loop sees it, types what waits and goes on without (given_up).
 *
 * How the service answers is known from a Leap (probe/imfprobe.c): "helo wrld. it" typed into it came out as "Hello world. It", and a Backspace after a word it corrected brought back what was typed.
 *
 * Not for passwords, numbers, telephones and dates, which have no words in them, nor for what takes no text (a terminal).
 * Nothing of what is typed or read goes in the log, nor any single key.
 */
#include "player.h"
#include "imf.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/keycodes.h>
#include <time.h>
#include <unistd.h>

#define FLAGS_DIR "/accounts/1000/shared/misc/megler/flags/"
enum { FIELD_MS = 400, OPEN_MS = 1500, STANDS_MS = 2500, QUEUE = 256 };
/* (What the library is given to keep has to be of the memory it frees: the C library's, not this program's own heap, core/src/host/mg_heap_qnx.c.) */
#if defined(__QNXNTO__)
extern void *__real_malloc(size_t n);
#define THEIR_MALLOC(n) __real_malloc(n)
#else
#define THEIR_MALLOC(n) malloc(n)
#endif

enum { Q_FIELD = 1, Q_NONE, Q_KEY, Q_MOVED };
typedef struct m_item {
    int what, sym, cap, flags, mods, sequence;
    uint64_t style;
} m_item;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_more = PTHREAD_COND_INITIALIZER;
static m_item g_queue[QUEUE];
static int g_first, g_n;
static long g_since;                             /* when the thread went into what it is in now; 0: it waits */
static bool g_wanted, g_off, g_field;            /* it is used; given up; the field that has the focus is one for it */
static bool g_took_off;
/*
 * The keys let go of that the method has not sent back yet, as it does with each once it is through with it: what it does comes after the call that gave it the key has
 * returned, so a service that does not answer is told by these too. Only once one has come back at all.
 */
static struct { int sym, cap, mods; long when; } g_out[32];
static int g_nout;
static bool g_comes_back;
static long g_heard;                             /* when it last called */

static imf_library g_lib;
/* The field that is open: the method's session (0: none, and what comes of an old one is refused) and megler_text_state's number. */
static volatile int32_t g_component;
static const imf_session *g_session;
static volatile int g_number;
static volatile int g_cursor;                    /* where the method knows the cursor to be */
static int g_transactions, g_late;
static screen_session_t g_keys_session;

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------------------------------- what the method does and asks */

static bool ours(const imf_session *s)
{
    const bool yes = s && g_component && s->component == g_component && g_number;
    if (yes) g_heard = now_ms();
    return yes;
}

/* A key let go of has come back: it and those before it are dealt with. */
static void came_back(int sym, int cap)
{
    int i;
    pthread_mutex_lock(&g_lock);
    for (i = 0; i < g_nout; i++)
        if (g_out[i].sym == sym || g_out[i].cap == cap) {
            g_comes_back = true;
            g_nout -= i + 1;
            memmove(&g_out[0], &g_out[i + 1], (size_t)g_nout * sizeof(g_out[0]));
            break;
        }
    pthread_mutex_unlock(&g_lock);
}

static size_t utf8_one(char *d, uint32_t c)
{
    if (c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) c = 0xFFFD;
    if (c < 0x80) return d[0] = (char)c, 1;
    if (c < 0x800) return d[0] = (char)(0xC0 | c >> 6), d[1] = (char)(0x80 | (c & 63)), 2;
    if (c < 0x10000) return d[0] = (char)(0xE0 | c >> 12), d[1] = (char)(0x80 | (c >> 6 & 63)), d[2] = (char)(0x80 | (c & 63)), 3;
    return d[0] = (char)(0xF0 | c >> 18), d[1] = (char)(0x80 | (c >> 12 & 63)), d[2] = (char)(0x80 | (c >> 6 & 63)), d[3] = (char)(0x80 | (c & 63)), 4;
}

static int32_t text_edit(const imf_session *s, int what, const imf_text *t, int32_t cursor)
{
    const uint32_t n = t && t->s ? t->n : 0;
    char *u;
    size_t at = 0;
    uint32_t i;
    if (!ours(s) || n > 65536 || !(u = (char *)malloc((size_t)n * 4 + 1))) return -1;
    for (i = 0; i < n; i++) if (t->s[i]) at += utf8_one(u + at, (uint32_t)t->s[i]);
    u[at] = 0;
    megler_text_edit(g_number, what, u, cursor, 0);
    free(u);
    return 0;
}

/* The field as it is now. False: the app does not come round to it. */
static bool field_now(const imf_session *s, megler_text_state *st)
{
    bool there;
    if (!ours(s)) return false;
    there = megler_text_state_read(st, FIELD_MS);
    /* (An app that is slow to say is not a method that does not answer.) */
    pthread_mutex_lock(&g_lock);
    if (g_since) g_since = now_ms();
    g_heard = now_ms();
    pthread_mutex_unlock(&g_lock);
    if (there) {
        g_late = 0;
        if (st->field != g_number) return false;
        g_cursor = st->position;
        return true;
    }
    if (++g_late == 1) player_log("method: the app did not say within %d ms what is in its field", FIELD_MS);
    return false;
}

static imf_text *their_text(const uint32_t *c, int n)
{
    imf_text *t = (imf_text *)THEIR_MALLOC(sizeof(*t));
    if (!t) return NULL;
    memset(t, 0, sizeof(*t));
    if (n < 0) n = 0;
    t->s = (int32_t *)THEIR_MALLOC(((size_t)n + 1) * sizeof(int32_t));
    if (t->s) {
        if (n) memcpy(t->s, c, (size_t)n * sizeof(int32_t));
        t->s[n] = 0;
        t->n = (uint32_t)n;
    }
    return t;
}

/* A key typed as itself: one the method has no use for, or that waited for a method that did not come. */
static void plain_key(int sym, int cap, int flags, int mods)
{
    static const struct { int sym, key; } edits[] = {
        { KEYCODE_BACKSPACE, MEGLER_TEXT_BACKSPACE }, { '\b', MEGLER_TEXT_BACKSPACE }, { KEYCODE_RETURN, MEGLER_TEXT_ENTER }, { KEYCODE_KP_ENTER, MEGLER_TEXT_ENTER }, { '\r', MEGLER_TEXT_ENTER },
        { '\n', MEGLER_TEXT_ENTER }, { KEYCODE_DELETE, MEGLER_TEXT_DELETE }, { 0x7F, MEGLER_TEXT_DELETE }, { KEYCODE_LEFT, MEGLER_TEXT_LEFT }, { KEYCODE_RIGHT, MEGLER_TEXT_RIGHT },
        { KEYCODE_UP, MEGLER_TEXT_UP }, { KEYCODE_DOWN, MEGLER_TEXT_DOWN },
    };
    const int c = sym > 0 ? sym : cap;
    char s[8];
    size_t i;
    if (!(flags & KEY_DOWN)) return;
    for (i = 0; i < sizeof(edits) / sizeof(edits[0]); i++)
        if (edits[i].sym == c) {
            megler_text_key(edits[i].key);
            return;
        }
    if (c < 0x20 || (c >= 0xF000 && c < 0xF900) || c > 0x10FFFF || (mods & KEYMOD_CTRL)) return;
    s[utf8_one(s, (uint32_t)c)] = 0;
    megler_text_commit(s);
}

static int32_t f_simple(imf_session *s) { return ours(s) ? 0 : -1; }
static int32_t f_number(imf_session *s, int32_t v) { (void)v; return ours(s) ? 0 : -1; }
static int32_t f_commit(imf_session *s, imf_text *t, int32_t cursor) { return text_edit(s, MEGLER_EDIT_COMMIT, t, cursor); }
static int32_t f_compose(imf_session *s, imf_text *t, int32_t cursor) { return text_edit(s, MEGLER_EDIT_COMPOSE, t, cursor); }
static int32_t f_finish(imf_session *s) { return text_edit(s, MEGLER_EDIT_FINISH, NULL, 0); }
static int32_t numbers_edit(const imf_session *s, int what, int32_t a, int32_t b)
{
    if (!ours(s) || a < 0 || b < 0) return -1;
    megler_text_edit(g_number, what, NULL, a, b);
    return 0;
}
static int32_t f_delete(imf_session *s, int32_t before, int32_t after) { return numbers_edit(s, MEGLER_EDIT_DELETE, before, after); }
static int32_t f_region(imf_session *s, int32_t start, int32_t end) { return numbers_edit(s, MEGLER_EDIT_REGION, start, end); }
static int32_t f_select(imf_session *s, int32_t start, int32_t end) { return numbers_edit(s, MEGLER_EDIT_SELECT, start, end); }

static int32_t f_caps(imf_session *s, int32_t modes)
{
    megler_text_state st;
    if (!field_now(s, &st)) return 0;
    return modes ? st.caps & modes : st.caps;
}
static int32_t f_position(imf_session *s)
{
    megler_text_state st;
    return field_now(s, &st) ? st.position : -1;
}
static imf_text *f_selected(imf_session *s, int32_t flags)
{
    megler_text_state st;
    (void)flags;
    return field_now(s, &st) ? their_text(st.selected, st.selected_n) : NULL;
}
static imf_text *f_after(imf_session *s, int32_t n, int32_t flags)
{
    megler_text_state st;
    (void)flags;
    return field_now(s, &st) ? their_text(st.after, n < st.after_n ? n : st.after_n) : NULL;
}
static imf_text *f_before(imf_session *s, int32_t n, int32_t flags)
{
    megler_text_state st;
    (void)flags;
    if (!field_now(s, &st)) return NULL;
    if (n < 0) n = 0;
    if (n > st.before_n) n = st.before_n;
    return their_text(st.before + st.before_n - n, n);
}
static int32_t f_is_selected(imf_session *s, int32_t *yes)
{
    megler_text_state st;
    if (!yes || !field_now(s, &st)) return -1;
    *yes = st.selected_n > 0;
    return 0;
}
static int32_t f_is_all(imf_session *s, int32_t *yes)
{
    megler_text_state st;
    if (!yes || !field_now(s, &st)) return -1;
    *yes = st.selected_n > 0 && !st.before_n && !st.after_n;
    return 0;
}
/* A key or a step of the cursor that comes back. */
static int32_t f_send(imf_session *s, imf_event *e)
{
    if (!e || !ours(s)) return -1;
    if (e->type == IMF_KEY) {
        const imf_key *k = (const imf_key *)(const void *)e;
        if (e->id == IMF_KEY_UP) {
            came_back((int)k->character, (int)k->key);
            return 0;
        }
        /* (A character put in would take the place of a word that is still being composed.) */
        if (k->character >= 0x20) megler_text_edit(g_number, MEGLER_EDIT_FINISH, NULL, 0, 0);
        plain_key((int)k->character, (int)k->key, KEY_DOWN, k->meta);
        return 0;
    }
    if (e->type == IMF_NAVIGATION && e->id >= IMF_UP && e->id <= IMF_RIGHT) {
        static const int keys[] = { 0, MEGLER_TEXT_UP, MEGLER_TEXT_DOWN, MEGLER_TEXT_LEFT, MEGLER_TEXT_RIGHT };
        megler_text_key(keys[e->id]);
        return 0;
    }
    return -1;
}
static int32_t f_send_key(imf_session *s, imf_key *k) { return f_send(s, k ? &k->e : NULL); }

static imf_field g_calls = {
    .begin_batch = f_simple, .clear_meta = f_number, .commit = f_commit, .delete_around = f_delete, .end_batch = f_simple, .finish = f_finish, .caps = f_caps, .position = f_position,
    .selected = f_selected, .after = f_after, .before = f_before, .editor_action = f_number, .fullscreen = f_number, .send_key = f_send_key, .send = f_send, .send_async = f_send,
    .region = f_region, .compose = f_compose, .select = f_select, .is_selected = f_is_selected, .is_all_selected = f_is_all,
};

/* ----------------------------------------------------------------------------------------------- the library's own thread */

static void event_make(imf_event *e, size_t size, int type, int id)
{
    memset(e, 0, size);
    e->type = (uint32_t)type;
    e->id = id;
    e->pid = (int32_t)getpid();
    e->component = g_component;
    e->transaction = ++g_transactions;
}

static bool library_there(void)
{
    static int there = -1;
    void *lib;
    int32_t r;
    if (there >= 0) return there > 0;
    there = 0;
    /* (With its own C++ library, apart from this program's.) */
#if defined(__QNXNTO__)
    lib = dlopen("libinput_client.so.1", RTLD_NOW | RTLD_LOCAL | RTLD_GROUP);
#else
    lib = dlopen("libinput_client.so.1", RTLD_NOW | RTLD_LOCAL);
#endif
    if (lib) {
        *(void **)&g_lib.init = dlsym(lib, "imf_client_init");
        *(void **)&g_lib.open = dlsym(lib, "ictrl_open_session");
        *(void **)&g_lib.close = dlsym(lib, "ictrl_close_session");
        *(void **)&g_lib.dispatch = dlsym(lib, "ictrl_dispatch_event");
    }
    if (!g_lib.init || !g_lib.open || !g_lib.close || !g_lib.dispatch) {
        const char *why = lib ? "a function is missing" : dlerror();
        player_log("method: the phone's input method is not there (%s): keys are typed as they come", why ? why : "?");
        return false;
    }
    r = g_lib.init();
    player_log("method: the phone's input method %s (%d)", r == 0 ? "is there" : "does not take this app", (int)r);
    there = r == 0;
    return there > 0;
}

static void session_end(void)
{
    const imf_session *s = g_session;
    imf_focus f;
    if (!s) return;
    event_make(&f.e, sizeof(f), IMF_FOCUS, IMF_FOCUS_LOST);
    /* (First: what it still has of the old field would come as it hears of this.) */
    pthread_mutex_lock(&g_lock);
    g_component = 0;
    g_number = 0;
    g_nout = 0;
    pthread_mutex_unlock(&g_lock);
    g_session = NULL;
    g_lib.dispatch(&f.e);
    g_lib.close((imf_session *)(uintptr_t)s);
}

static void session_begin(uint64_t style)
{
    static bool said;
    static megler_text_state st;
    imf_focus f;
    int32_t r;
    session_end();
    if (!library_there() || !megler_text_state_read(&st, OPEN_MS) || !st.field) return;
    if (!(g_session = g_lib.open(&g_calls))) {
        player_log("method: no session for a field: its keys are typed as they come");
        return;
    }
    g_cursor = st.position;
    g_number = st.field;
    g_component = g_session->component;
    event_make(&f.e, sizeof(f), IMF_FOCUS, IMF_FOCUS_GAINED);
    f.style = style;
    r = g_lib.dispatch(&f.e);
    if (!said || r) player_log("method: a field is the input method's (style 0x%llx, %d)", (unsigned long long)style, (int)r);
    said = true;
    if (r) session_end();
}

static void key_give(const m_item *q)
{
    const int c = q->flags & (KEY_SYM_VALID | KEY_SYM_VALID_EX) ? q->sym : q->cap;
    int way = 0;
    if (!g_session) {
        plain_key(q->sym, q->cap, q->flags, q->mods);
        return;
    }
    if (c == KEYCODE_BACKSPACE || c == KEYCODE_DELETE) {
        static megler_text_state st;
        /* (What is selected goes; the method would take from the word it is composing.) */
        if (megler_text_state_read(&st, FIELD_MS) && st.field == g_number && st.selected_n) {
            plain_key(q->sym, q->cap, q->flags, q->mods);
            return;
        }
    }
    way = c == KEYCODE_UP ? IMF_UP : c == KEYCODE_DOWN ? IMF_DOWN : c == KEYCODE_LEFT ? IMF_LEFT : c == KEYCODE_RIGHT ? IMF_RIGHT : 0;
    if (way) {
        imf_navigation n;
        if (!(q->flags & KEY_DOWN)) return;
        event_make(&n.e, sizeof(n), IMF_NAVIGATION, way);
        n.times = 1;
        if (g_lib.dispatch(&n.e)) plain_key(q->sym, q->cap, q->flags, q->mods);
    } else {
        imf_key k;
        event_make(&k.e, sizeof(k), IMF_KEY, !(q->flags & KEY_DOWN) ? IMF_KEY_UP : IMF_KEY_DOWN);
        k.character = q->flags & (KEY_SYM_VALID | KEY_SYM_VALID_EX) ? (uint32_t)q->sym : 0;
        k.key = (uint32_t)q->cap;
        k.meta = q->mods;
        k.sequence = q->sequence;
        if (!(q->flags & KEY_DOWN) && c >= 0x20 && c < 0xF000 && !q->mods) {
            pthread_mutex_lock(&g_lock);
            if (g_nout == (int)(sizeof(g_out) / sizeof(g_out[0]))) memmove(&g_out[0], &g_out[1], (size_t)--g_nout * sizeof(g_out[0]));
            g_out[g_nout].sym = q->sym;
            g_out[g_nout].cap = q->cap;
            g_out[g_nout].mods = q->mods;
            g_out[g_nout++].when = now_ms();
            pthread_mutex_unlock(&g_lock);
        }
        if (g_lib.dispatch(&k.e)) plain_key(q->sym, q->cap, q->flags, q->mods);
    }
}

/* The app or the user moved the cursor: the method lets go of the word it is composing. */
static void caret_say(void)
{
    static megler_text_state st;
    imf_caret c;
    if (!g_session || !megler_text_state_read(&st, FIELD_MS) || st.field != g_number || st.position == g_cursor) return;
    event_make(&c.e, sizeof(c), IMF_CARET, IMF_CARET_MOVED);
    c.was = g_cursor;
    c.is = st.position;
    g_cursor = st.position;
    g_lib.dispatch(&c.e);
}

static void *m_main(void *arg)
{
    (void)arg;
#if defined(__QNXNTO__)
    pthread_setname_np(0, "input method");
#endif
    pthread_mutex_lock(&g_lock);
    for (;;) {
        m_item q;
        while (!g_n && !g_off) pthread_cond_wait(&g_more, &g_lock);
        if (g_off) break;
        q = g_queue[g_first];
        g_first = (g_first + 1) % QUEUE;
        g_n--;
        g_since = now_ms();
        pthread_mutex_unlock(&g_lock);
        switch (q.what) {
        case Q_FIELD: session_begin(q.style); break;
        case Q_NONE: session_end(); break;
        case Q_KEY: key_give(&q); break;
        case Q_MOVED: caret_say(); break;
        }
        pthread_mutex_lock(&g_lock);
        g_since = 0;
    }
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

/* ----------------------------------------------------------------------------------------------------------- the main loop */

/* (Under the lock.) What waited is typed, and it is over with the method while this app runs. */
static void given_up(const char *why)
{
    int i;
    if (g_off) return;
    g_off = true;
    g_component = 0;
    g_number = 0;
    /* (Those it had taken and did nothing with first.) */
    for (i = 0; g_comes_back && i < g_nout; i++) plain_key(g_out[i].sym, g_out[i].cap, KEY_DOWN, g_out[i].mods);
    g_nout = 0;
    for (i = 0; i < g_n; i++) {
        const m_item *q = &g_queue[(g_first + i) % QUEUE];
        if (q->what == Q_KEY) plain_key(q->sym, q->cap, q->flags, q->mods);
    }
    g_n = 0;
    pthread_cond_broadcast(&g_more);
    player_log("method: %s: from here on keys are typed as they come", why);
}

static bool put(const m_item *q)
{
    bool ok;
    pthread_mutex_lock(&g_lock);
    if (!g_off && ((g_since && now_ms() - g_since > STANDS_MS) || (g_comes_back && g_nout && g_heard <= g_out[0].when && now_ms() - g_out[0].when > STANDS_MS))) given_up("the phone's input method does not answer");
    else if (!g_off && g_n == QUEUE) given_up("the phone's input method does not keep up");
    ok = !g_off;
    if (ok) {
        g_queue[(g_first + g_n++) % QUEUE] = *q;
        pthread_cond_broadcast(&g_more);
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

static void MEGLER_CB m_moved(void *user)
{
    static const m_item q = { .what = Q_MOVED };
    (void)user;
    put(&q);
}

/* Before the app is run: whether it is wanted at all. */
void player_method_begin(void)
{
    pthread_t t;
    pthread_attr_t a;
    const char *why = "the flag input-method";
    if (access(FLAGS_DIR "no-input-method", F_OK) == 0) return;
    if (access(FLAGS_DIR "input-method", F_OK) != 0) {
        if (player_has_keys() || player_telex_wanted()) return;
        why = "a phone without keys";
    }
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 256 * 1024);
    g_wanted = pthread_create(&t, &a, m_main, NULL) == 0;
    pthread_attr_destroy(&a);
    if (g_wanted) megler_text_watch(m_moved, NULL);
    player_log("method: text fields go through the phone's input method (%s)", why);
}

/* What the input method is told of a field. False: it is not for it. */
static bool style_of(int kind, int flags, uint64_t *style)
{
    uint64_t s = 0;
    if (kind != MEGLER_KEYBOARD_TEXT && kind != MEGLER_KEYBOARD_EMAIL && kind != MEGLER_KEYBOARD_URL) return false;
    if (kind == MEGLER_KEYBOARD_EMAIL) s = IMF_STYLE_EMAIL | IMF_NO_AUTO_TEXT | IMF_NO_CORRECTION | IMF_NO_CAPITALS | IMF_NO_PERIOD;
    else if (kind == MEGLER_KEYBOARD_URL) s = IMF_NO_AUTO_TEXT | IMF_NO_PREDICTION | IMF_NO_CORRECTION | IMF_NO_CAPITALS | IMF_NO_PERIOD;
    else if (!(flags & (MEGLER_KEYBOARD_F_CAP_SENTENCES | MEGLER_KEYBOARD_F_CAP_WORDS | MEGLER_KEYBOARD_F_CAP_ALL))) s = IMF_NO_CAPITALS;
    if (flags & MEGLER_KEYBOARD_F_NO_SUGGESTIONS) s |= IMF_NO_AUTO_TEXT | IMF_NO_PREDICTION | IMF_NO_CORRECTION | IMF_NO_PERIOD | IMF_NO_MACROS;
    *style = s;
    return true;
}

/*
 * A phone with keys of its own gives an app's window its keys as they are; as a session of Screen's for text it gives them for an input method to
 * read, a Passport's its row on the screen among them (Passport Tools' terminal has it so).
 */
static void keys_session(bool on)
{
    static const int mode = SCREEN_INPUT_MODE_TEXT_ENTRY;
    void *win = (void *)g_player.win;
    if (!on) {
        if (g_keys_session) screen_destroy_session(g_keys_session);
        g_keys_session = NULL;
        return;
    }
    if (g_keys_session || !player_has_keys()) return;
    if (screen_create_session_type(&g_keys_session, g_player.ctx, SCREEN_EVENT_KEYBOARD) != 0) {
        g_keys_session = NULL;
        return;
    }
    if (screen_set_session_property_pv(g_keys_session, SCREEN_PROPERTY_WINDOW, &win) != 0 || screen_set_session_property_iv(g_keys_session, SCREEN_PROPERTY_MODE, &mode) != 0) {
        player_log("method: the keys keep to the window");
        screen_destroy_session(g_keys_session);
        g_keys_session = NULL;
    } else {
        screen_flush_context(g_player.ctx, 0);
    }
}

/* A field has the focus afresh (megler_keyboard_host's show), or none has. */
void player_method_field(int kind, int flags)
{
    m_item q = { .what = Q_FIELD };
    if (!g_wanted || g_off) return;
    if (!style_of(kind, flags, &q.style)) {
        player_method_none();
        return;
    }
    keys_session(true);
    g_field = put(&q);
}

void player_method_none(void)
{
    static const m_item q = { .what = Q_NONE };
    if (!g_field) return;
    g_field = false;
    keys_session(false);
    put(&q);
}

/* Whether the field's keys are the method's: it shows what Shift and Alt are at, and types Vietnamese, by itself. */
bool player_method_on(void) { return g_field && !g_off; }

/* A key of Screen's for the field: the method's. False: keyboard.c's. */
bool player_method_key(screen_event_t sev)
{
    m_item q = { .what = Q_KEY };
    int c;
    if (!g_field) return false;
    if (g_off) {
        g_field = false;
        keys_session(false);
        if (!g_took_off) g_took_off = true, megler_text_watch(NULL, NULL);
        return false;
    }
    screen_get_event_property_iv(sev, SCREEN_PROPERTY_KEY_FLAGS, &q.flags);
    screen_get_event_property_iv(sev, SCREEN_PROPERTY_KEY_SYM, &q.sym);
    screen_get_event_property_iv(sev, SCREEN_PROPERTY_KEY_CAP, &q.cap);
    screen_get_event_property_iv(sev, SCREEN_PROPERTY_KEY_MODIFIERS, &q.mods);
    if (screen_get_event_property_iv(sev, SCREEN_PROPERTY_SEQUENCE_ID, &q.sequence) != 0) q.sequence = 0;
    if (q.mods & KEYMOD_CTRL) return false;
    q.sym = player_key_norm(q.sym, q.cap);
    c = q.flags & (KEY_SYM_VALID | KEY_SYM_VALID_EX) && q.sym != -1 ? q.sym : q.cap;
    if (c == KEYCODE_KP_ENTER) q.sym = c = KEYCODE_RETURN;
    /* (The keys that are no text are the app's, but for those a method reads letters by: Shift, Alt and Sym.) */
    if (c >= 0xF000 && c < 0xF900 && c != KEYCODE_BACKSPACE && c != KEYCODE_DELETE && c != KEYCODE_RETURN && c != KEYCODE_LEFT && c != KEYCODE_RIGHT && c != KEYCODE_UP && c != KEYCODE_DOWN
        && c != KEYCODE_LEFT_SHIFT && c != KEYCODE_RIGHT_SHIFT && c != KEYCODE_LEFT_ALT && c != KEYCODE_RIGHT_ALT && c != KEYCODE_CAPS_LOCK && c != 0xF0D3)
        return false;
    if (q.sym == -1) q.flags &= ~(KEY_SYM_VALID | KEY_SYM_VALID_EX), q.sym = 0;
    if (q.flags & KEY_DOWN) player_keys_pressed();
    return put(&q);
}
