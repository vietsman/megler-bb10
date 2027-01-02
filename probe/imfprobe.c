/*
 * What BlackBerry 10's input method does with a word typed into it (libinput_client.so.1, app/bb10/imf.h): a field that is a piece of memory, no window. imfprobe [text, "helo wrld. it"]
 */
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../app/bb10/imf.h"

static pthread_mutex_t M = PTHREAD_MUTEX_INITIALIZER;
static int32_t F[512];
static int n, cur, from = -1, to;
static int g_component;

static void show(const char *what, const imf_session *s)
{
    int i;
    printf("  %-22s (session %d%s, thread %d) \"", what, s ? s->component : -1, s && s->component == g_component ? "" : ": not ours", (int)pthread_self());
    for (i = 0; i <= n; i++) { if (i == from) putchar('['); if (from >= 0 && i == to) putchar(']'); if (i == cur) putchar('|'); if (i < n) putchar(F[i] < 128 ? F[i] : '?'); }
    printf("\"\n");
    fflush(stdout);
}
static void put(int a, int b, const imf_text *t)
{
    const int k = t && t->s ? (int)t->n : 0;
    memmove(F + a + k, F + b, (size_t)(n - b) * 4);
    if (k) memcpy(F + a, t->s, (size_t)k * 4);
    n += k - (b - a);
}
static int32_t text(imf_session *s, imf_text *t, int32_t c, int compose)
{
    int a = from >= 0 ? from : cur, b = from >= 0 ? to : cur, k = t ? (int)t->n : 0;
    char w[80];
    pthread_mutex_lock(&M);
    put(a, b, t);
    cur = c > 0 ? a + k + c - 1 : a + c;
    from = compose && k ? a : -1;
    to = a + k;
    snprintf(w, sizeof(w), "%s %d chars, cursor %d, %d spans%s", compose ? "compose" : "commit", k, (int)c, t ? (int)t->nspans : 0, t && t->nspans ? "" : "");
    show(w, s);
    if (t) { uint32_t i; for (i = 0; i < t->nspans && i < 4; i++) printf("      span 0x%llx %u..%u\n", (unsigned long long)t->spans[i].what, t->spans[i].start, t->spans[i].end); }
    pthread_mutex_unlock(&M);
    return 0;
}
static int32_t f_commit(imf_session *s, imf_text *t, int32_t c) { return text(s, t, c, 0); }
static int32_t f_compose(imf_session *s, imf_text *t, int32_t c) { return text(s, t, c, 1); }
static int32_t f_finish(imf_session *s) { from = -1; show("finish", s); return 0; }
static int32_t f_begin(imf_session *s) { show("begin batch", s); return 0; }
static int32_t f_end(imf_session *s) { show("end batch", s); return 0; }
static int32_t f_delete(imf_session *s, int32_t a, int32_t b) { char w[40]; snprintf(w, sizeof(w), "delete %d, %d", (int)a, (int)b); from = -1; if (a > cur) a = cur; put(cur - a, cur + b, NULL); cur -= a; show(w, s); return 0; }
static int32_t f_region(imf_session *s, int32_t a, int32_t b) { char w[40]; snprintf(w, sizeof(w), "region %d, %d", (int)a, (int)b); from = a; to = b; show(w, s); return 0; }
static int32_t f_select(imf_session *s, int32_t a, int32_t b) { char w[40]; snprintf(w, sizeof(w), "select %d, %d", (int)a, (int)b); cur = a; show(w, s); return 0; }
static int32_t f_caps(imf_session *s, int32_t m) { char w[40]; snprintf(w, sizeof(w), "caps? 0x%x", (unsigned)m); show(w, s); return n && cur ? 0 : 0x4000; }
static int32_t f_position(imf_session *s) { show("position?", s); return cur; }
static imf_text *piece(int a, int k)
{
    imf_text *t = calloc(1, sizeof(*t));
    t->s = calloc((size_t)k + 1, 4);
    memcpy(t->s, F + a, (size_t)k * 4);
    t->n = (uint32_t)k;
    return t;
}
static imf_text *f_before(imf_session *s, int32_t k, int32_t f) { char w[40]; snprintf(w, sizeof(w), "before? %d, %d", (int)k, (int)f); show(w, s); if (k > cur) k = cur; return piece(cur - k, k); }
static imf_text *f_after(imf_session *s, int32_t k, int32_t f) { char w[40]; snprintf(w, sizeof(w), "after? %d, %d", (int)k, (int)f); show(w, s); if (k > n - cur) k = n - cur; return piece(cur, k); }
static imf_text *f_selected(imf_session *s, int32_t f) { (void)f; show("selected?", s); return piece(0, 0); }
static int32_t f_is(imf_session *s, int32_t *y) { show("is selected?", s); *y = 0; return 0; }
static int32_t f_all(imf_session *s, int32_t *y) { show("is all selected?", s); *y = 0; return 0; }
static int32_t f_number(imf_session *s, int32_t v) { char w[40]; snprintf(w, sizeof(w), "(a number) %d", (int)v); show(w, s); return 0; }
static int32_t f_send(imf_session *s, imf_event *e)
{
    char w[80];
    const imf_key *k = (const imf_key *)(const void *)e;
    snprintf(w, sizeof(w), "event type %u id %d%s", (unsigned)e->type, (int)e->id, e->type == IMF_KEY ? ", a key back" : "");
    if (e->type == IMF_KEY && e->id != IMF_KEY_UP && k->character >= 32 && k->character < 0xF000) { imf_text t = { (int32_t *)(uintptr_t)&k->character, 1, NULL, 0 }; from = -1; put(cur, cur, &t); cur++; }
    show(w, s);
    if (e->type == IMF_KEY) printf("      character 0x%x key 0x%x meta 0x%x\n", k->character, k->key, (unsigned)k->meta);
    return 0;
}
static int32_t f_send_key(imf_session *s, imf_key *k) { return f_send(s, &k->e); }

int main(int argc, char **argv)
{
    static imf_field calls = { f_begin, f_number, f_commit, f_delete, f_end, f_finish, f_caps, f_position, NULL, f_selected, f_after, f_before, f_number, f_number, f_send_key, f_send, f_send, f_region, f_compose, f_select, NULL, NULL, NULL, f_is, f_all, NULL };
    const char *p = argc > 1 ? argv[1] : "helo wrld. it";
    void *lib = dlopen("libinput_client.so.1", RTLD_NOW);
    int32_t (*init)(void); const imf_session *(*open_)(imf_field *); void (*close_)(imf_session *); int32_t (*dispatch)(imf_event *); void (*bye)(void);
    const imf_session *s;
    imf_focus f;
    int i, transaction = 0;
    if (!lib) { printf("no library: %s\n", dlerror()); return 1; }
    *(void **)&init = dlsym(lib, "imf_client_init"); *(void **)&open_ = dlsym(lib, "ictrl_open_session"); *(void **)&close_ = dlsym(lib, "ictrl_close_session");
    *(void **)&dispatch = dlsym(lib, "ictrl_dispatch_event"); *(void **)&bye = dlsym(lib, "imf_client_disconnect");
    alarm(40);
    printf("init: %d\n", (int)init());
    s = open_(&calls);
    printf("open: %p, component %d, pid %d (mine %d)\n", (const void *)s, s ? s->component : -1, s ? s->pid : -1, (int)getpid());
    fflush(stdout);
    if (!s) return 1;
    g_component = s->component;
    memset(&f, 0, sizeof(f));
    f.e.type = IMF_FOCUS; f.e.id = IMF_FOCUS_GAINED; f.e.pid = getpid(); f.e.component = g_component; f.e.transaction = ++transaction;
    printf("focus: %d\n", (int)dispatch(&f.e));
    usleep(300000);
    for (i = 0; p[i]; i++) {
        imf_key k;
        int up;
        for (up = 0; up < 2; up++) {
            memset(&k, 0, sizeof(k));
            k.e.type = IMF_KEY; k.e.id = up ? IMF_KEY_UP : IMF_KEY_DOWN; k.e.pid = getpid(); k.e.component = g_component; k.e.transaction = ++transaction;
            k.character = k.key = p[i] == '<' ? 0xF008 : p[i] == '^' ? 0xF00D : (uint32_t)(unsigned char)p[i];
            k.sequence = transaction;
            if (!up) printf("the key '%c': ", p[i]), fflush(stdout);
            { const int r = (int)dispatch(&k.e); if (!up) printf("%d\n", r), fflush(stdout); }
            usleep(60000);
        }
    }
    usleep(500000);
    if (argc > 2) {
        /* Another field at once after a key: whose session is what still comes of it? */
        const imf_session *old = s;
        imf_key k;
        memset(&k, 0, sizeof(k));
        k.e.type = IMF_KEY; k.e.id = IMF_KEY_DOWN; k.e.pid = getpid(); k.e.component = g_component; k.e.transaction = ++transaction; k.character = k.key = 'z';
        printf("== a key and another field at once: %d\n", (int)dispatch(&k.e));
        f.e.id = IMF_FOCUS_LOST; f.e.transaction = ++transaction; printf("lost: %d\n", (int)dispatch(&f.e));
        close_((imf_session *)(uintptr_t)s);
        s = open_(&calls);
        printf("open again: %p (was %p), component %d (was %d)\n", (const void *)s, (const void *)old, s ? s->component : 0, g_component); fflush(stdout);
        n = cur = 0; from = -1;
        g_component = s->component;
        f.e.id = IMF_FOCUS_GAINED; f.e.component = g_component; f.e.transaction = ++transaction; printf("focus: %d\n", (int)dispatch(&f.e));
        usleep(700000);
    }
    f.e.id = IMF_FOCUS_LOST; f.e.transaction = ++transaction;
    printf("focus lost: %d\n", (int)dispatch(&f.e));
    close_((imf_session *)(uintptr_t)s);
    show("at the end", s);
    if (bye) bye();
    return 0;
}
