/*
 * megler-push (app/bb10-push/push.c) tried on a PC, with a stand-in for Google's server, for the phone's folders and for root:
 * the sign-in, messages whole and in pieces, the words that keep a connection, and which app is started when.
 *
 *     gcc -std=gnu11 -Wall -o /tmp/test-push tools/test-push.c -lpthread && /tmp/test-push
 */
#define PUSH_PC
#define PUSH_SHARED "/tmp/test-push.d/shared"
#define PUSH_APPS "/tmp/test-push.d/apps"
#define PUSH_APPDATA "/tmp/test-push.d/appdata"
static long long g_clock = 1000000;
static long long clock_ms(void) { return g_clock; }
static int g_free_mb = 600;
static int free_mb(void) { return g_free_mb; }
#include "../app/bb10-push/push.c"
#include <signal.h>
#include <sys/wait.h>

static int g_checks, g_failed;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); } } while (0)

/* ---- the server: what it says and when, and what it hears */
static struct { long long at; bytes b; } g_says[64];
static int g_says_n, g_says_at, g_piece;
static bytes g_heard;
static long long g_ends_at;
static struct fetch_tls { int x; } g_tls;
fetch_tls *fetch_tls_open(const char *h, const char *p, const char *a, char *why, size_t n) { (void)h; (void)p; (void)a; (void)why; (void)n; return &g_tls; }
void fetch_tls_break(fetch_tls *c) { (void)c; }
void fetch_tls_close(fetch_tls *c) { (void)c; }
bool fetch_tls_write(fetch_tls *c, const void *p, size_t n) { (void)c; put(&g_heard, p, n); return true; }
int fetch_tls_read(fetch_tls *c, void *p, size_t n, int wait)
{
    static size_t in;
    (void)c;
    if (g_says_at < g_says_n && g_says[g_says_at].at <= g_clock) {
        bytes *b = &g_says[g_says_at].b;
        size_t k = b->n - in;
        if (g_piece && k > (size_t)g_piece) k = (size_t)g_piece;
        if (k > n) k = n;
        if (k) memcpy(p, b->p + in, k);
        in += k;
        if (in == b->n) { in = 0; g_says_at++; free(b->p); }
        return (int)k;
    }
    /* (What the server says next, or its end, is there as soon as it comes.) */
    if (g_says_at < g_says_n && g_says[g_says_at].at < g_clock + wait) { g_clock = g_says[g_says_at].at; return 0; }
    if (g_ends_at && g_ends_at < g_clock + wait) { g_clock = g_ends_at; return -1; }
    g_clock += wait;
    return g_ends_at && g_clock >= g_ends_at ? -1 : 0;
}
static void server_begins(void) { g_says_n = g_says_at = 0; g_heard.n = 0; g_ends_at = 0; g_piece = 0; memset(g_says, 0, sizeof(g_says)); }
static bytes *says(long long in_ms) { g_says[g_says_n].at = g_clock + in_ms; return &g_says[g_says_n++].b; }
static void say_message(long long in_ms, int tag, bytes *body) { put_message(says(in_ms), tag, body); free(body->p); memset(body, 0, sizeof(*body)); }
static void say_login(long long in_ms, int error)
{
    static const uint8_t v = 41;
    bytes b, e;
    memset(&b, 0, sizeof(b));
    memset(&e, 0, sizeof(e));
    put_text(&b, 1, "x", 1);
    if (error) { put_number(&e, 1, (uint64_t)error); put_text(&b, 3, e.p, e.n); free(e.p); }
    put(says(in_ms), &v, 1);
    say_message(in_ms, MCS_LOGIN_ANSWER, &b);
}
static bytes data_message(const char *package, const char *name, const char *from)
{
    static const uint8_t raw[3] = { 0, 0xff, 0x10 };
    bytes b, kv;
    memset(&b, 0, sizeof(b));
    put_text(&b, 2, "id", 2);
    put_text(&b, 3, from, strlen(from));
    put_text(&b, 5, package, strlen(package));
    put_text(&b, 6, "key", 3);
    memset(&kv, 0, sizeof(kv));
    put_text(&kv, 1, "body", 4);
    put_text(&kv, 2, "a\tb\\c\nd\xd0\x9f", 9);
    put_text(&b, 7, kv.p, kv.n);
    kv.n = 0;
    put_text(&kv, 1, "empty", 5);
    put_text(&b, 7, kv.p, kv.n);
    free(kv.p);
    if (name) put_text(&b, 9, name, strlen(name));
    put_number(&b, 17, 2419200);
    put_number(&b, 18, 1767225600123ull);
    put_text(&b, 21, raw, 3);
    return b;
}

/* The next message that was heard since `at`: its tag, -1 at the end. */
static int heard(size_t *at, const uint8_t **body, size_t *n)
{
    int tag = -1;
    const long k = message_at(g_heard.p + *at, g_heard.n - *at, &tag, body, n);
    if (k <= 0) return -1;
    *at += (size_t)k;
    return tag;
}
static uint64_t number_of(const uint8_t *p, size_t n, int field_number)
{
    const uint8_t *at = p;
    field f;
    while (next_field(&at, p + n, &f)) if (f.number == field_number && !f.p) return f.value;
    return (uint64_t)-1;
}
static int texts_of(const uint8_t *p, size_t n, int field_number, char *out, size_t cap)
{
    const uint8_t *at = p;
    int k = 0;
    field f;
    out[0] = 0;
    while (next_field(&at, p + n, &f)) if (f.number == field_number && f.p) { snprintf(out + strlen(out), cap - strlen(out), "%s%.*s", k++ ? "," : "", (int)f.n, f.p); }
    return k;
}

/* ---- the phone */
static char g_script[4000];
static int g_roots;
static bool g_root_fails;
static pid_t g_child;
bool root_run(const char *script, char *out, size_t cap, const char **how)
{
    (void)how;
    snprintf(g_script, sizeof(g_script), "%s", script);
    g_roots++;
    snprintf(out, cap, "%s", g_root_fails ? "error: no\n" : "started\n");
    return true;
}
static void sh(const char *c) { if (system(c) != 0) printf("(%s)\n", c); }
static void app(const char *package)
{
    char c[900];
    snprintf(c, sizeof(c), "mkdir -p " PUSH_APPS "/megler.%s.testDev_x1 " PUSH_APPDATA "/megler.%s.testDev_x1/data " FOLDER "/running; : > " FOLDER "/running/%s", package, package, package);
    sh(c);
}
static void app_runs(const char *package, bool on)
{
    char p[600];
    int fds[2];
    char b;
    if (g_child) { kill(g_child, SIGKILL); waitpid(g_child, NULL, 0); g_child = 0; }
    if (!on) return;
    snprintf(p, sizeof(p), FOLDER "/running/%s", package);
    if (pipe(fds) != 0) return;
    g_child = fork();
    if (!g_child) {
        struct flock l;
        int fd = open(p, O_RDWR);
        memset(&l, 0, sizeof(l));
        l.l_type = F_WRLCK;
        fcntl(fd, F_SETLK, &l);
        if (write(fds[1], "x", 1) != 1) _exit(1);
        for (;;) pause();
    }
    if (read(fds[0], &b, 1) != 1) printf("(no child)\n");
    close(fds[0]);
    close(fds[1]);
}
static int waiting(const char *package, char *text, size_t cap)
{
    char p[500], f[900];
    struct dirent *e;
    int n = 0;
    DIR *d;
    snprintf(p, sizeof(p), QUEUE "/%s", package);
    d = opendir(p);
    if (text) text[0] = 0;
    if (!d) return 0;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        n++;
        if (text) {
            FILE *in;
            size_t k;
            snprintf(f, sizeof(f), "%s/%s", p, e->d_name);
            in = fopen(f, "r");
            k = fread(text, 1, cap - 1, in);
            text[k] = 0;
            fclose(in);
        }
    }
    closedir(d);
    return n;
}
static int logged(const char *what)
{
    char line[700];
    int n = 0;
    FILE *f = fopen(FOLDER "/push.log", "r");
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) n += strstr(line, what) != NULL;
    fclose(f);
    return n;
}
static bool state(const char *word)
{
    char line[100] = "";
    FILE *f = fopen(FOLDER "/state.txt", "r");
    if (!f) return false;
    if (!fgets(line, sizeof(line), f)) line[0] = 0;
    fclose(f);
    return !strncmp(line, word, strlen(word)) && line[strlen(word)] == '\n';
}

static const identity k_id = { 4000000000000000001ull, 9000000000000000007ull };

static void test_sign_in(void)
{
    const uint8_t *b;
    char v[600], why[200];
    size_t at = 1, n;
    long long held;
    server_begins();
    say_login(200, 0);
    g_ends_at = g_clock + 5000;
    CHECK(converse(&g_tls, &k_id, &held, why, sizeof(why)) == OVER && held >= 4000);
    CHECK(g_heard.p[0] == 41 && heard(&at, &b, &n) == MCS_LOGIN);
    CHECK(texts_of(b, n, 2, v, sizeof(v)) == 1 && !strcmp(v, "mcs.android.com"));
    CHECK(texts_of(b, n, 3, v, sizeof(v)) == 1 && !strcmp(v, "4000000000000000001"));
    CHECK(texts_of(b, n, 4, v, sizeof(v)) == 1 && !strcmp(v, "4000000000000000001"));
    CHECK(texts_of(b, n, 5, v, sizeof(v)) == 1 && !strcmp(v, "9000000000000000007"));
    CHECK(texts_of(b, n, 6, v, sizeof(v)) == 1 && !strcmp(v, "android-3782dace9d900001"));
    CHECK(texts_of(b, n, 10, v, sizeof(v)) == 0 && number_of(b, n, 14) == 1 && number_of(b, n, 16) == 2 && number_of(b, n, 12) == 0);
    CHECK(state("connected") && logged("signed in") == 1);
    /* Refused, and no answer at all. */
    server_begins();
    say_login(100, 401);
    CHECK(converse(&g_tls, &k_id, &held, why, sizeof(why)) == OVER_REFUSED && held == 0 && strstr(why, "401"));
    server_begins();
    CHECK(converse(&g_tls, &k_id, &held, why, sizeof(why)) == OVER && strstr(why, "no answer to the sign-in"));
}

static void test_messages(void)
{
    char text[2000], why[200], v[400];
    const uint8_t *b;
    size_t at = 1, n;
    long long held;
    bytes m;
    app("com.example.chat");
    app("com.example.chat.lite");
    app_runs("com.example.chat", true);
    server_begins();
    g_piece = 7;                                                    /* (as they come: in pieces) */
    say_login(100, 0);
    m = data_message("com.example.chat", "0:1%a", "12345");
    say_message(300, MCS_DATA, &m);
    m = data_message("com.example.chat", "0:1%a", "12345");
    say_message(400, MCS_DATA, &m);                                 /* the same once more */
    m = data_message("com.not.here", "0:2%b", "12345");
    say_message(400, MCS_DATA, &m);
    m = data_message("../../etc", "0:3%c", "12345");
    say_message(400, MCS_DATA, &m);
    m = data_message("com.example.chat';rm x", "0:4%c", "12345");
    say_message(400, MCS_DATA, &m);
    m = data_message("com.google.android.gms", "0:5%c", "12345");
    say_message(400, MCS_DATA, &m);
    g_ends_at = g_clock + 20000;
    CHECK(converse(&g_tls, &k_id, &held, why, sizeof(why)) == OVER && g_says_at == g_says_n);
    CHECK(waiting("com.example.chat", text, sizeof(text)) == 1);
    CHECK(strstr(text, "sfrom\t12345\n") && strstr(text, "scollapse_key\tkey\n") && strstr(text, "sbody\ta\\tb\\\\c\\nd\xd0\x9f\n") && strstr(text, "sempty\t\n"));
    CHECK(strstr(text, "igoogle.ttl\t2419200\n") && strstr(text, "lgoogle.sent_time\t1767225600123\n") && strstr(text, "brawData\t00ff10\n") && strstr(text, "sgoogle.message_id\t0:1%a\n"));
    CHECK(waiting("com.not.here", NULL, 0) == 0 && access(PUSH_SHARED "/etc", F_OK) != 0);
    CHECK(logged("a message that came before") == 1 && logged("no such app here") == 2 && logged("names no app") == 2 && logged("it runs") == 1 && logged("a\\tb") == 0);
    CHECK(g_roots == 0);
    starts_apply();
    CHECK(g_roots == 0);
    /* Five seconds after them the server hears how many came: the answer to the sign-in and seven... */
    CHECK(heard(&at, &b, &n) == MCS_LOGIN && heard(&at, &b, &n) == MCS_PING && number_of(b, n, 2) == 7 && heard(&at, &b, &n) == -1);
    /* ...and as it did not say that it heard so, the next sign-in names them. */
    server_begins();
    say_login(100, 0);
    g_ends_at = g_clock + 3000;
    converse(&g_tls, &k_id, &held, why, sizeof(why));
    at = 1;
    CHECK(heard(&at, &b, &n) == MCS_LOGIN && texts_of(b, n, 10, v, sizeof(v)) == 3 && strstr(v, "0:1%a") && strstr(v, "0:5%c"));
    server_begins();
    say_login(100, 0);
    g_ends_at = g_clock + 3000;
    converse(&g_tls, &k_id, &held, why, sizeof(why));
    at = 1;
    CHECK(heard(&at, &b, &n) == MCS_LOGIN && texts_of(b, n, 10, v, sizeof(v)) == 0);
    /* Known after the program began again too. */
    memset(g_names, 0, sizeof(g_names));
    g_names_at = 0;
    names_read();
    CHECK(name_known("0:1%a") && !name_known("0:77"));
}

static void test_quiet(void)
{
    char why[200];
    const uint8_t *b;
    size_t at = 1, n;
    long long held, began;
    bytes m;
    server_begins();
    g_quiet_s = QUIET_FIRST_S;
    say_login(100, 0);
    memset(&m, 0, sizeof(m));
    put_number(&m, 2, 1);
    say_message(10000, MCS_PING, &m);
    began = g_clock;
    CHECK(converse(&g_tls, &k_id, &held, why, sizeof(why)) == OVER && strstr(why, "no answer after 300 s"));
    CHECK(g_clock - began > 330000 && g_clock - began < 350000 && g_quiet_s == 180);
    CHECK(heard(&at, &b, &n) == MCS_LOGIN && heard(&at, &b, &n) == MCS_PING_ANSWER && number_of(b, n, 2) == 2 && heard(&at, &b, &n) == MCS_PING && number_of(b, n, 2) == 2);
    /* An answer each time: longer from one to the next, up to a quarter of an hour. */
    server_begins();
    g_quiet_s = QUIET_FIRST_S;
    say_login(100, 0);
    memset(&m, 0, sizeof(m));
    say_message(305000, MCS_PING_ANSWER, &m);
    say_message(305000 + 370000, MCS_PING_ANSWER, &m);
    g_ends_at = g_clock + 1000000;
    converse(&g_tls, &k_id, &held, why, sizeof(why));
    CHECK(g_quiet_s == QUIET_FIRST_S + 120);
}

/* A connection signed in to at once and closed after so long a silence. */
static void closed_at(int silent_ms)
{
    char why[200];
    long long held;
    server_begins();
    say_login(100, 0);
    g_ends_at = g_clock + 100 + silent_ms;
    converse(&g_tls, &k_id, &held, why, sizeof(why));
}

static void test_limit(void)
{
    char why[200];
    const uint8_t *b;
    size_t at = 1, n;
    long long held;
    bytes m;
    int i, pings = 0, tag;
    /* What lies between ends each connection after some 50 s of silence: known after two, and spoken before. */
    quiet_anew("tun0");
    closed_at(50000);
    CHECK(g_quiet_s == QUIET_FIRST_S);
    closed_at(47000);
    CHECK(g_quiet_s == 35 && g_limit_s == 35);
    server_begins();
    say_login(100, 0);
    for (i = 1; i <= 10; i++) { memset(&m, 0, sizeof(m)); say_message(100 + i * 35300, MCS_PING_ANSWER, &m); }
    g_ends_at = g_clock + 100 + 10 * 35300 + 20000;
    converse(&g_tls, &k_id, &held, why, sizeof(why));
    CHECK(held > 350000 && g_quiet_s == 35);
    while ((tag = heard(&at, &b, &n)) >= 0) pings += tag == MCS_PING;
    CHECK(pings == 10);
    /* Another network: as at first. The same one after the program's next start: as it was. */
    quiet_anew("bcm0");
    CHECK(g_quiet_s == QUIET_FIRST_S && !g_limit_s);
    quiet_anew("tun0");
    CHECK(g_quiet_s == 35 && g_limit_s == 35);
    {
        FILE *f = fopen(LIMIT_FILE, "w");
        fprintf(f, "35 %lld tun0\n", (long long)time(NULL) - LIMIT_KEPT_S - 1);
        fclose(f);
        quiet_anew("tun0");
        CHECK(g_quiet_s == QUIET_FIRST_S && !g_limit_s);
        f = fopen(LIMIT_FILE, "w");
        fprintf(f, "1 x");
        fclose(f);
        quiet_anew("tun0");
        CHECK(g_quiet_s == QUIET_FIRST_S && !g_limit_s);
    }
    /* Ends that have nothing in common, or come at once, are no limit. */
    closed_at(30000); closed_at(90000); closed_at(1000); closed_at(1000); closed_at(200000);
    CHECK(g_quiet_s == QUIET_FIRST_S && !g_limit_s);
    /* Never more often than each half a minute. */
    closed_at(25000); closed_at(24000);
    CHECK(g_quiet_s == LIMIT_LEAST_S);
    quiet_anew("tun0");
}

static void test_starts(void)
{
    char why[200];
    long long held;
    bytes m;
    int i;
    g_quiet_s = QUIET_FIRST_S;
    app_runs(NULL, false);
    sh("rm -rf " QUEUE "/*");
    app("com.whatsapp");
    g_roots = 0;
    server_begins();
    say_login(100, 0);
    m = data_message("com.whatsapp", "0:10", "1");
    say_message(300, MCS_DATA, &m);
    m = data_message("com.example.chat", "0:11", "1");
    say_message(300, MCS_DATA, &m);
    g_ends_at = g_clock + 2000;
    converse(&g_tls, &k_id, &held, why, sizeof(why));
    CHECK(waiting("com.whatsapp", NULL, 0) == 1 && waiting("com.example.chat", NULL, 0) == 1);
    starts_apply();
    CHECK(g_roots == 1 && strstr(g_script, "H='megler.com.whatsapp.testDev_x1'") && strstr(g_script, "--push"));
    for (i = 0; i < 6; i++) { g_clock += 500; starts_apply(); }
    CHECK(g_roots == 1);                                            /* it has four seconds to be there */
    app_runs("com.whatsapp", true);
    for (i = 0; i < 40; i++) { g_clock += 500; starts_apply(); }
    CHECK(g_roots == 1);                                            /* the other waits until this one has taken its messages */
    sh("rm -f " QUEUE "/com.whatsapp/*");
    g_free_mb = 100;
    for (i = 0; i < 40; i++) { g_clock += 500; starts_apply(); }
    CHECK(g_roots == 1);                                            /* nor where the phone has no memory for a second */
    g_free_mb = 600;
    g_clock += 500;
    starts_apply();
    app_runs(NULL, false);
    CHECK(g_roots == 2 && strstr(g_script, "H='megler.com.example.chat.testDev_x1'"));
    /* One that never comes to anything: three times, and then no more until another message. */
    for (i = 0; i < 400; i++) { g_clock += 500; starts_apply(); }
    CHECK(g_roots == 4);
    start_wanted("com.example.chat", "megler.com.example.chat.testDev_x1");
    g_clock += 30000;
    starts_apply();
    CHECK(g_roots == 5);
    sh("rm -f " QUEUE "/com.example.chat/*");
    for (i = 0; i < 400; i++) { g_clock += 500; starts_apply(); }
    CHECK(g_roots == 5);
    /* What the user says of an app in the library. */
    sh("printf 'megler.background=run\\napp.com.whatsapp.background=rest\\napp.com.example.chat.push=off\\n' > " SETTINGS);
    app("com.android.vending");
    server_begins();
    say_login(100, 0);
    m = data_message("com.whatsapp", "0:20", "1");
    say_message(300, MCS_DATA, &m);
    m = data_message("com.example.chat", "0:21", "1");
    say_message(300, MCS_DATA, &m);
    m = data_message("com.android.vending", "0:22", "1");
    say_message(300, MCS_DATA, &m);
    m = data_message("com.example.chat.lite", "0:23", "1");
    say_message(300, MCS_DATA, &m);
    g_ends_at = g_clock + 2000;
    converse(&g_tls, &k_id, &held, why, sizeof(why));
    for (i = 0; i < 10; i++) { g_clock += 500; starts_apply(); }
    CHECK(g_roots == 6 && strstr(g_script, "chat.lite.testDev_x1") && waiting("com.whatsapp", NULL, 0) == 1 && waiting("com.example.chat", NULL, 0) == 1 && waiting("com.android.vending", NULL, 0) == 1);
    /* No more than sixty wait. */
    for (i = 0; i < 80; i++) {
        char package[200], home[260], name[20];
        snprintf(name, sizeof(name), "1:%d", i);
        m = data_message("com.whatsapp", name, "1");
        CHECK(message_written(m.p, m.n, package, sizeof(package), home, sizeof(home)));
        free(m.p);
    }
    CHECK(waiting("com.whatsapp", NULL, 0) <= 61);
    /* A phone whose root says no. */
    g_root_fails = true;
    start_wanted("com.example.chat.lite", "megler.com.example.chat.lite.testDev_x1");
    g_clock += 100000;
    starts_apply();
    CHECK(logged("not started: error: no") >= 1);
    g_root_fails = false;
}

/* Damaged and made up answers: nothing is read past their end (-fsanitize=address), and the connection ends or goes on. */
static void test_damaged(void)
{
    char why[200];
    long long held;
    unsigned seed = 7;
    int i, k;
    for (i = 0; i < 3000; i++) {
        bytes m = data_message("com.example.chat.lite", i & 1 ? "0:5" : NULL, "1");
        uint8_t *junk;
        size_t n = m.n;
        for (k = 0; k < 6; k++) { seed = seed * 1103515245u + 12345u; m.p[(seed >> 8) % m.n] = (uint8_t)(seed >> 20); }
        seed = seed * 1103515245u + 12345u;
        if (i % 3 == 0) n = (seed >> 8) % (m.n + 1);
        junk = (uint8_t *)malloc(n ? n : 1);
        if (n) memcpy(junk, m.p, n);
        if (i % 20 == 0) {
            server_begins();
            say_login(1, 0);
            put(says(2), junk, n);
            g_ends_at = g_clock + 4000;
            converse(&g_tls, &k_id, &held, why, sizeof(why));
            if (g_says_at < g_says_n) { char rest[4096]; while (g_says_at < g_says_n) { g_clock += 10; if (fetch_tls_read(&g_tls, rest, sizeof(rest), 1) < 0) break; } }
        } else {
            char package[200], home[260];
            message_written(junk, n, package, sizeof(package), home, sizeof(home));
        }
        free(junk);
        free(m.p);
    }
    g_checks++;
}

int main(void)
{
    identity id;
    sh("rm -rf /tmp/test-push.d; mkdir -p " FOLDER " " QUEUE " " PUSH_APPS " " PUSH_APPDATA " " PUSH_SHARED "/storage/services/data/com.google.android.gms/files");
    CHECK(!identity_read(&id));
    sh("printf '4000000000000000001:9000000000000000007' > " IDENTITY);
    CHECK(identity_read(&id) && id.number == k_id.number && id.token == k_id.token);
    test_sign_in();
    test_messages();
    test_quiet();
    test_limit();
    test_starts();
    test_damaged();
    app_runs(NULL, false);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
