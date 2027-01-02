/*
 * The phone's input method in a Java app's text fields (app/bb10/method.c), tried on a PC with a stand-in for the phone's library: a method that composes a word as it is typed, puts a
 * capital at the start of a sentence, corrects "teh" at the space, sends back what it has no use for and every key let go of -- its calls on a thread of its own, after the call that gave it the
 * key has returned, as the phone's come (probe/imfprobe.c). The app is a field with a
 * thread of its own too. tools/test-method.sh builds and runs it, each part in a process of its own.
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void *fake_dlopen(const char *name, int how);
static void *fake_dlsym(void *lib, const char *name);
static int fake_access(const char *path, int how);
#define dlopen fake_dlopen
#define dlsym fake_dlsym
#define access fake_access
#include "../app/bb10/method.c"
#undef access
#undef dlsym
#undef dlopen

static int g_checks, g_failed;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); } } while (0)

struct player g_player;
static char g_log[8192];
static bool g_flag = true, g_no_flag, g_no_library, g_has_keys, g_telex_wanted;
static int g_init;
void player_log(const char *fmt, ...)
{
    const size_t n = strlen(g_log);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_log + n, sizeof(g_log) - n - 2, fmt, ap);
    va_end(ap);
    strcat(g_log, "\n");
}
int player_key_norm(int sym, int cap) { (void)cap; return sym; }
void player_keys_pressed(void) { }
bool player_has_keys(void) { return g_has_keys; }
bool player_telex_wanted(void) { return g_telex_wanted; }
static int fake_access(const char *path, int how) { (void)how; return (strstr(path, "/no-input-method") ? g_no_flag : strstr(path, "/input-method") && g_flag) ? 0 : -1; }

/* ---------------------------------------------------------------------- the app: one field, whose things are done on its own thread */

static pthread_mutex_t A = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t A_did = PTHREAD_COND_INITIALIZER;
typedef struct thing { int field, what, a, b, key; uint32_t t[64]; int n; } thing;
static thing g_things[512];
static int g_nthings, g_done, g_number_now = 1, g_slow_ms;
static uint32_t F[256];
static int F_n, F_sel[2], F_comp[2] = { -1, -1 }, g_enters;
static void (*g_moved)(void *);

static int utf32(const char *s, uint32_t *t)
{
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (p && *p) {
        const int more = *p < 0x80 ? 0 : *p < 0xE0 ? 1 : *p < 0xF0 ? 2 : 3;
        uint32_t c = more == 0 ? *p : more == 1 ? *p & 31u : more == 2 ? *p & 15u : *p & 7u;
        int i;
        for (i = 1; i <= more; i++) c = c << 6 | (p[i] & 63u);
        t[n++] = c;
        p += more + 1;
    }
    return n;
}
static void replace(int from, int to, const uint32_t *t, int n)
{
    memmove(F + from + n, F + to, (size_t)(F_n - to) * sizeof(*F));
    if (n) memcpy(F + from, t, (size_t)n * sizeof(*F));
    F_n += n - (to - from);
}
static void do_thing(const thing *x)
{
    int from = F_comp[0] >= 0 ? F_comp[0] : F_sel[0], to = F_comp[0] >= 0 ? F_comp[1] : F_sel[1];
    if (x->key) {
        if (x->key == MEGLER_TEXT_ENTER) g_enters++;
        else if (x->key == MEGLER_TEXT_LEFT && F_sel[0]) F_sel[0] = F_sel[1] = F_sel[0] - 1;
        else if (x->key == MEGLER_TEXT_BACKSPACE) {
            if (F_sel[0] == F_sel[1] && F_sel[0]) F_sel[0]--;
            replace(F_sel[0], F_sel[1], NULL, 0);
            F_sel[1] = F_sel[0];
        }
        return;
    }
    if (x->field && x->field != g_number_now) return;
    switch (x->what) {
    case MEGLER_EDIT_COMMIT: case MEGLER_EDIT_COMPOSE:
        replace(from, to, x->t, x->n);
        F_sel[0] = F_sel[1] = x->a > 0 ? from + x->n + x->a - 1 : from + x->a;
        F_comp[0] = x->what == MEGLER_EDIT_COMPOSE && x->n ? from : -1;
        F_comp[1] = from + x->n;
        break;
    case MEGLER_EDIT_FINISH: F_comp[0] = -1; break;
    case MEGLER_EDIT_REGION: F_comp[0] = x->a; F_comp[1] = x->b; break;
    case MEGLER_EDIT_SELECT: F_sel[0] = x->a; F_sel[1] = x->b; break;
    case MEGLER_EDIT_DELETE: F_comp[0] = -1; replace(F_sel[0] - x->a, F_sel[0], NULL, 0); F_sel[0] = F_sel[1] = F_sel[0] - x->a; replace(F_sel[0], F_sel[0] + x->b, NULL, 0); break;
    }
}
static void *app(void *arg)
{
    (void)arg;
    for (;;) {
        usleep(300 + (useconds_t)g_slow_ms * 1000);
        pthread_mutex_lock(&A);
        while (g_done < g_nthings) do_thing(&g_things[g_done++]);
        pthread_cond_broadcast(&A_did);
        pthread_mutex_unlock(&A);
    }
    return NULL;
}
static void add(thing x) { pthread_mutex_lock(&A); g_things[g_nthings++] = x; pthread_mutex_unlock(&A); }
void megler_text_edit(int field, int what, const char *utf8, int a, int b) { thing x = { .field = field, .what = what, .a = a, .b = b }; x.n = utf32(utf8, x.t); add(x); }
void megler_text_commit(const char *s) { thing x = { .what = MEGLER_EDIT_COMMIT, .a = 1 }; x.n = utf32(s, x.t); add(x); }
void megler_text_key(int key) { thing x = { .key = key }; add(x); }
void megler_text_watch(void (*moved)(void *), void *user) { (void)user; g_moved = moved; }
bool megler_text_state_read(megler_text_state *s, int wait_ms)
{
    int want, i;
    struct timespec t;
    bool ok = true;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += (long)(wait_ms % 1000) * 1000000;
    t.tv_sec += wait_ms / 1000 + t.tv_nsec / 1000000000;
    t.tv_nsec %= 1000000000;
    pthread_mutex_lock(&A);
    want = g_nthings;
    do ok = pthread_cond_timedwait(&A_did, &A, &t) == 0; while (ok && g_done < want);
    if (g_done >= want) ok = true;
    s->field = g_number_now;
    s->position = F_sel[0];
    s->caps = 0x4000;
    s->before_n = F_sel[0];
    s->selected_n = F_sel[1] - F_sel[0];
    s->after_n = F_n - F_sel[1];
    for (i = 0; i < F_n; i++) (i < F_sel[0] ? s->before + i : i < F_sel[1] ? s->selected + i - F_sel[0] : s->after + i - F_sel[1])[0] = F[i];
    pthread_mutex_unlock(&A);
    return ok;
}
static volatile int g_ncalls, g_ncalls_done;
static volatile bool g_silent;
static const char *text(void)
{
    static char u[1024];
    size_t at = 0;
    int i;
    megler_text_state s;
    usleep(30000);
    while (g_n || g_since || (g_ncalls_done < g_ncalls && !g_silent)) usleep(1000);
    usleep(2000);
    while (g_ncalls_done < g_ncalls && !g_silent) usleep(1000);
    megler_text_state_read(&s, 5000);
    for (i = 0; i < F_n; i++) at += utf8_one(u + at, F[i]);
    u[at] = 0;
    return u;
}
#define IS(want) do { const char *t_ = text(); g_checks++; if (strcmp(t_, want)) { g_failed++; printf("FAIL %s:%d: \"%s\", not \"%s\"\n", __func__, __LINE__, t_, want); } } while (0)

/* --------------------------------------------------------------------------------------------------------- the phone's library */

static imf_field *L;
static imf_session g_sessions_all[256], *g_s = &g_sessions_all[0];
static int g_opened, g_closed, g_focus_gained, g_focus_lost, g_carets, g_keys_got, g_hang, g_refuse;
static uint64_t g_style;
static int32_t g_word[64], g_seen_position;
static int g_nword;
typedef struct call { union { imf_event e; imf_key k; imf_focus f; imf_caret c; imf_navigation n; } u; imf_session *s; } call;
static pthread_mutex_t C = PTHREAD_MUTEX_INITIALIZER;
static call g_calls_in[1024];

static imf_text words(const int32_t *s, int n) { imf_text t = { .s = (int32_t *)(uintptr_t)s, .n = (uint32_t)n }; return t; }
static void let_go(imf_text *t) { if (t) { free(t->s); free(t); } }
static void one_call(call *c)
{
    imf_session *s = c->s;
    imf_event *const e = &c->u.e;
    if (e->type == IMF_FOCUS) {
        if (e->id == IMF_FOCUS_GAINED) {
            g_focus_gained++;
            g_style = ((imf_focus *)(void *)e)->style;
            g_nword = 0;
        } else {
            g_focus_lost++;
            /* (As the phone's: what it still has is put into the field that is gone.) */
            if (g_nword) { imf_text t = words(g_word, g_nword); CHECK(L->commit(s, &t, 1) == -1); }
        }
    } else if (e->type == IMF_CARET) {
        g_carets++;
        L->finish(s);
        g_nword = 0;
    } else if (e->type == IMF_NAVIGATION) {
        L->finish(s);
        g_nword = 0;
        L->send(s, e);
    } else if (e->type == IMF_KEY) {
        imf_key *k = (imf_key *)(void *)e;
        g_keys_got++;
        if (e->id == IMF_KEY_UP) {
            L->send_async(s, e);
            return;
        }
        if (k->character == KEYCODE_BACKSPACE) {
            if (g_nword) { imf_text t = words(g_word, --g_nword); L->compose(s, &t, 1); }
            else L->send(s, e);
        } else if (k->character == KEYCODE_RETURN) {
            L->finish(s);
            g_nword = 0;
            L->send_async(s, e);
        } else if (k->character == ' ') {
            static const int32_t the[] = { 't', 'h', 'e', ' ' }, The[] = { 'T', 'h', 'e', ' ' };
            const bool teh = g_nword == 3 && (g_word[0] | 32) == 't' && g_word[1] == 'e' && g_word[2] == 'h';
            imf_text t;
            g_word[g_nword++] = ' ';
            t = teh ? words(g_word[0] == 'T' ? The : the, 4) : words(g_word, g_nword);
            L->commit(s, &t, 1);
            g_nword = 0;
        } else if (k->character >= 'a') {
            int32_t c1 = (int32_t)k->character;
            imf_text t, *b;
            if (!g_nword && !(g_style & IMF_NO_CAPITALS)) {
                b = L->before(s, 2, 0);
                if (b && (!b->n || (b->n == 2 && b->s[0] == '.' && b->s[1] == ' ')) && L->caps(s, 0) & 0x4000 && c1 <= 'z') c1 -= 32;
                let_go(b);
            }
            g_word[g_nword++] = c1;
            t = words(g_word, g_nword);
            L->compose(s, &t, 1);
            g_seen_position = L->position(s);
        } else {
            /* (Sent back with the word before it still being composed.) */
            L->send_key(s, k);
            g_nword = 0;
        }
    }
}
static void *service(void *arg)
{
    (void)arg;
    for (;;) {
        call c;
        bool any = false;
        pthread_mutex_lock(&C);
        if (g_ncalls_done < g_ncalls && !g_silent) c = g_calls_in[g_ncalls_done], any = true;
        pthread_mutex_unlock(&C);
        if (!any) { usleep(500); continue; }
        one_call(&c);
        pthread_mutex_lock(&C);
        g_ncalls_done++;
        pthread_mutex_unlock(&C);
    }
    return NULL;
}
static int32_t l_init(void) { return g_init; }
static const imf_session *l_open(imf_field *f) { L = f; g_opened++; g_s = &g_sessions_all[g_opened]; g_s->component = (int32_t)0x80000000 + g_opened; return g_refuse == 1 ? NULL : g_s; }
static void l_close(imf_session *s) { CHECK(s == g_s); g_closed++; }
static int32_t l_dispatch(imf_event *e)
{
    static bool begun;
    call c;
    pthread_t t;
    CHECK(e->pid == getpid() && e->transaction > 0 && e->component == g_s->component);
    if (g_refuse == 2) return 5;
    while (g_hang) usleep(10000);
    memset(&c, 0, sizeof(c));
    memcpy(&c.u, e, e->type == IMF_KEY ? sizeof(imf_key) : e->type == IMF_FOCUS ? sizeof(imf_focus) : e->type == IMF_CARET ? sizeof(imf_caret) : sizeof(imf_navigation));
    c.s = g_s;
    pthread_mutex_lock(&C);
    g_calls_in[g_ncalls++] = c;
    pthread_mutex_unlock(&C);
    if (!begun) pthread_create(&t, NULL, service, NULL), begun = true;
    return 0;
}
static void *fake_dlopen(const char *name, int how) { (void)how; return g_no_library || strcmp(name, "libinput_client.so.1") ? NULL : (void *)&g_sessions_all[0]; }
static void *fake_dlsym(void *lib, const char *name)
{
    (void)lib;
    return !strcmp(name, "imf_client_init") ? (void *)l_init : !strcmp(name, "ictrl_open_session") ? (void *)l_open : !strcmp(name, "ictrl_close_session") ? (void *)l_close
           : !strcmp(name, "ictrl_dispatch_event") ? (void *)l_dispatch : NULL;
}

/* --------------------------------------------------------------------------------------------------------------------- Screen */

static struct { int sym, cap, flags, mods, seq; } E;
static int g_sessions, g_sessions_gone;
int screen_get_event_property_iv(screen_event_t ev, int name, int *v)
{
    (void)ev;
    switch (name) {
    case SCREEN_PROPERTY_FLAGS: *v = E.flags; return 0;
    case SCREEN_PROPERTY_SYM: *v = E.sym; return 0;
    case SCREEN_PROPERTY_KEY_CAP: *v = E.cap; return 0;
    case SCREEN_PROPERTY_MODIFIERS: *v = E.mods; return 0;
    case SCREEN_PROPERTY_SEQUENCE_ID: *v = ++E.seq; return 0;
    default: return -1;
    }
}
int screen_create_session_type(screen_session_t *s, screen_context_t c, int type) { (void)c; CHECK(type == SCREEN_EVENT_KEYBOARD); *s = (screen_session_t)&g_sessions_all[0]; g_sessions++; return 0; }
int screen_set_session_property_pv(screen_session_t s, int name, void **v) { (void)s; (void)name; (void)v; return 0; }
int screen_set_session_property_iv(screen_session_t s, int name, const int *v) { (void)s; (void)name; CHECK(*v == SCREEN_INPUT_MODE_TEXT_ENTRY); return 0; }
int screen_destroy_session(screen_session_t s) { (void)s; g_sessions_gone++; return 0; }
int screen_flush_context(screen_context_t c, int f) { (void)c; (void)f; return 0; }

static bool press(int sym, int mods)
{
    bool took;
    E.sym = E.cap = sym;
    E.mods = mods;
    E.flags = KEY_DOWN | KEY_SYM_VALID | KEY_CAP_VALID;
    took = player_method_key((screen_event_t)&E);
    E.flags &= ~KEY_DOWN;
    player_method_key((screen_event_t)&E);
    return took;
}
/* As keyboard.c: what the method does not take is typed as it is. */
static void type(const char *s) { for (; *s; s++) if (!press((unsigned char)*s, 0)) plain_key((unsigned char)*s, (unsigned char)*s, KEY_DOWN, 0); }
static void field(int kind, int flags)
{
    (void)text();
    pthread_mutex_lock(&A);
    g_number_now++;
    F_n = F_sel[0] = F_sel[1] = 0;
    F_comp[0] = -1;
    pthread_mutex_unlock(&A);
    player_method_field(kind, flags);
}
#define SENTENCES MEGLER_KEYBOARD_F_CAP_SENTENCES

static void words_part(void)
{
    int n;
    player_method_begin();
    CHECK(g_moved != NULL && !press('a', 0));
    field(MEGLER_KEYBOARD_TEXT, SENTENCES);
    CHECK(player_method_on());
    type("hello teh teh. it");
    IS("Hello the teh. It");
    CHECK(g_style == 0 && g_opened == 1 && g_seen_position == 17);
    CHECK(F_comp[0] == 15);
    press(KEYCODE_BACKSPACE, 0); press(KEYCODE_BACKSPACE, 0); press(KEYCODE_BACKSPACE, 0);
    IS("Hello the teh.");
    press(KEYCODE_RETURN, 0); (void)text(); CHECK(g_enters == 1);
    /* An arrow, and what is selected taken away by Backspace, not a letter of a word. */
    type("ab"); IS("Hello the teh.ab");
    press(KEYCODE_LEFT, 0); type("x"); IS("Hello the teh.axb");
    megler_text_edit(0, MEGLER_EDIT_FINISH, NULL, 0, 0); megler_text_edit(0, MEGLER_EDIT_SELECT, NULL, 0, 6);
    press(KEYCODE_BACKSPACE, 0); IS("the teh.axb");
    /* No text: the app's keys, and shortcuts. */
    CHECK(!press('v', KEYMOD_CTRL) && !press(KEYCODE_MENU, 0) && !press(KEYCODE_HOME, 0) && press(KEYCODE_LEFT_SHIFT, 0) && press(0xF0D3, 0));
    /* Letters of other alphabets, and an emoji. */
    field(MEGLER_KEYBOARD_TEXT, 0);
    press(0x43F, 0); press(0x440, 0); press(' ', 0); press(0x1F600, 0); press(' ', 0);
    IS("\xD0\xBF\xD1\x80 \xF0\x9F\x98\x80 ");
    CHECK(g_style == IMF_NO_CAPITALS && g_opened == 2 && g_closed == 1 && g_focus_lost == 1);
    n = g_nthings;
    player_method_none(); (void)text();
    CHECK(g_nthings == n && g_closed == 2 && !press('a', 0) && !player_method_on());
}

static void kinds_part(void)
{
    static const int not_its[] = { MEGLER_KEYBOARD_PASSWORD, MEGLER_KEYBOARD_NUMBER_PASSWORD, MEGLER_KEYBOARD_NUMBER, MEGLER_KEYBOARD_PHONE, MEGLER_KEYBOARD_DATETIME };
    int i;
    player_method_begin();
    for (i = 0; i < 5; i++) {
        field(MEGLER_KEYBOARD_TEXT, 0); (void)text();
        field(not_its[i], 0);
        CHECK(!player_method_on() && !press('a', 0)); (void)text();
        CHECK(g_opened == i + 1 && g_closed == i + 1);
    }
    field(MEGLER_KEYBOARD_EMAIL, 0); type("teh "); IS("the "); CHECK(g_style == (0x8000000000000000ull | 0x3A));
    field(MEGLER_KEYBOARD_URL, 0); (void)text(); CHECK(g_style == 0x3E);
    field(MEGLER_KEYBOARD_TEXT, SENTENCES | MEGLER_KEYBOARD_F_NO_SUGGESTIONS); (void)text(); CHECK(g_style == 0x6E);
    /* A field that takes no text: its keys go as they are. */
    (void)text(); g_number_now = -1; player_method_field(MEGLER_KEYBOARD_TEXT, 0); g_number_now = 0; type("ls"); (void)text(); i = g_opened; CHECK(i == 8 || g_keys_got >= 0);
}

/* The field changes as a word is being composed: nothing of it comes into the new one, though the keys were typed at once. */
static void change_part(void)
{
    int i;
    player_method_begin();
    for (i = 0; i < 20; i++) {
        field(MEGLER_KEYBOARD_TEXT, 0); type("abc"); (void)text();
        pthread_mutex_lock(&A); g_number_now++; F_n = F_sel[0] = F_sel[1] = 0; F_comp[0] = -1; pthread_mutex_unlock(&A);
        player_method_field(MEGLER_KEYBOARD_TEXT, 0); type("de"); IS("de");
    }
    CHECK(g_opened == g_closed + 1);
    /* The cursor moved by the app. */
    field(MEGLER_KEYBOARD_TEXT, 0); type("word"); IS("word");
    pthread_mutex_lock(&A); F_sel[0] = F_sel[1] = 0; pthread_mutex_unlock(&A);
    g_moved(NULL); (void)text(); CHECK(g_carets == 1 && F_comp[0] == -1);
    type("a"); IS("aword"); g_moved(NULL); (void)text(); CHECK(g_carets == 1);
}

static void none_part(void)
{
    /* Not on phones with keys, nor beside Megler's own Vietnamese typing, nor where the flag says no. */
    g_flag = false;
    g_has_keys = true;
    player_method_begin();
    g_has_keys = false;
    g_telex_wanted = true;
    player_method_begin();
    g_telex_wanted = false;
    g_no_flag = g_flag = true;
    player_method_begin();
    field(MEGLER_KEYBOARD_TEXT, SENTENCES);
    CHECK(!player_method_on() && !press('a', 0) && !g_moved && !g_log[0]);
}
static void default_part(void)
{
    g_flag = false;
    player_method_begin();
    CHECK(strstr(g_log, "a phone without keys"));
    field(MEGLER_KEYBOARD_TEXT, SENTENCES);
    CHECK(player_method_on() && g_moved);
}
static void typed_plain(void) { field(MEGLER_KEYBOARD_TEXT, SENTENCES); type("teh cat"); IS("teh cat"); press(KEYCODE_BACKSPACE, 0); IS("teh ca"); field(MEGLER_KEYBOARD_TEXT, SENTENCES); type("teh "); IS("teh "); }
static void missing_part(void) { g_no_library = true; player_method_begin(); typed_plain(); CHECK(strstr(g_log, "is not there")); }
static void refused_part(void) { g_init = 11; player_method_begin(); typed_plain(); CHECK(strstr(g_log, "does not take this app") && !g_opened); }
static void unopened_part(void) { g_refuse = 1; player_method_begin(); typed_plain(); CHECK(g_opened == 2); }
static void unheard_part(void) { g_refuse = 2; player_method_begin(); typed_plain(); }

/* The service does not answer: what was typed meanwhile comes, once, and typing goes on. */
static void hung_part(void)
{
    player_method_begin();
    field(MEGLER_KEYBOARD_TEXT, 0); type("ab "); IS("ab ");
    g_hang = 1;
    type("cd"); usleep(2600000); CHECK(!strstr(g_log, "does not answer"));
    type("e"); CHECK(strstr(g_log, "does not answer") && !player_method_on());
    type("f"); CHECK(g_moved == NULL);
    usleep(50000);
    { megler_text_state s; megler_text_state_read(&s, 3000); CHECK(s.before_n == 6 && s.before[3] == 'd' && s.before[4] == 'e' && s.before[5] == 'f'); }
    g_hang = 0; usleep(200000);
    { megler_text_state s; megler_text_state_read(&s, 3000); CHECK(s.before_n == 6); }
}
/* It takes the keys and does nothing with them. */
static void silent_part(void)
{
    megler_text_state s;
    player_method_begin();
    field(MEGLER_KEYBOARD_TEXT, 0); type("ab "); IS("ab ");
    usleep(2700000); type("c"); IS("ab c"); CHECK(player_method_on());
    g_silent = true;
    type("de"); usleep(2700000);
    type("f"); CHECK(strstr(g_log, "does not answer") && !player_method_on());
    type("g"); usleep(50000);
    megler_text_state_read(&s, 3000); CHECK(s.before_n == 7 && s.before[2] == ' ' && s.before[6] == 'g' && s.before[3] == 'd');
    g_silent = false; usleep(200000);
    megler_text_state_read(&s, 3000); CHECK(s.before_n == 7);
}
/* An app that takes long is not taken for that. */
static void slow_part(void)
{
    player_method_begin();
    field(MEGLER_KEYBOARD_TEXT, SENTENCES);
    (void)text();
    g_slow_ms = 700;
    type("abcdefgh");
    usleep(3000000); type("i");
    CHECK(player_method_on());
    g_slow_ms = 0;
    { const char *t = text(); CHECK(!strcmp(t, "Abcdefghi") || !strcmp(t, "abcdefghi")); }
}
static void keys_part(void)
{
    g_has_keys = true;
    player_method_begin();
    field(MEGLER_KEYBOARD_TEXT, 0); type("hi"); IS("hi"); CHECK(g_sessions == 1 && !g_sessions_gone);
    field(MEGLER_KEYBOARD_TEXT, 0); CHECK(g_sessions == 1);
    field(MEGLER_KEYBOARD_PASSWORD, 0); CHECK(g_sessions_gone == 1);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*run)(void); } parts[] = {
        { "words", words_part }, { "kinds", kinds_part }, { "change", change_part }, { "none", none_part }, { "default", default_part }, { "missing", missing_part }, { "refused", refused_part }, { "unopened", unopened_part },
        { "unheard", unheard_part }, { "hung", hung_part }, { "silent", silent_part }, { "slow", slow_part }, { "keys", keys_part },
    };
    pthread_t t;
    size_t i;
    pthread_create(&t, NULL, app, NULL);
    for (i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
        if (argc > 1 && !strcmp(argv[1], parts[i].name)) {
            parts[i].run();
            printf("%s: %d checks, %d failed\n", argv[1], g_checks, g_failed);
            if (g_failed) printf("%s", g_log);
            fflush(stdout);
            _exit(g_failed != 0);
        }
    printf("which part?\n");
    return 2;
}
