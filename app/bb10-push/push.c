/*
 * megler-push: the messages Google sends to apps that are closed (docs/PUSH-BB10.md).
 *
 * On an Android phone Google Play services hold one connection to mtalk.google.com for all apps, and give each message that
 * comes to the app it is for, starting it where it does not run. In Megler Google Play services live in each app's process:
 * the connection was held by one of the apps that ran, and lost with the last of them; what came for another app was lost too.
 * This program is that connection. It is an app of BlackBerry 10's of its own without a window (Invoke-Target-Type
 * application.headless), which the phone starts as it is switched on and lets be, in 3 MB of memory:
 *
 *   - it signs in with the number Google gave this phone (Google Play services' checkin_id_token, which Google Play services
 *     write for such use), as they would, in the protocol of theirs that Chromium has in the open (google_apis/gcm, MCS);
 *   - each message is written into the folder of the app it is for, <shared>/storage/services/data/push/<package>/;
 *   - (chats have a place of the app's own in the BlackBerry Hub: hub.c;)
 *   - an app that runs looks there twice a second (app/bb10/player.c) and hands it to its receivers (megler.Push);
 *   - one that does not is started by root under its own name, unseen (megler-player --push), as an app without a window is
 *     given 30 MB by BlackBerry 10 at the most and none of Android's needs so little; it ends when it has nothing left to do.
 *
 * What a message says is the user's, and in no line of the log: whom it is for, how large it is and when it came are.
 */
#include "../bb10/fetch.h"
#include "../bb10/root.h"
#include "hub.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef PUSH_SHARED
#define PUSH_SHARED "/accounts/1000/shared/misc/megler"
#define PUSH_APPS "/apps"
#define PUSH_APPDATA "/accounts/1000/appdata"
#endif
#define FOLDER PUSH_SHARED "/push"
#define QUEUE PUSH_SHARED "/storage/services/data/push"
#define IDENTITY PUSH_SHARED "/storage/services/data/com.google.android.gms/files/checkin_id_token"
#define SETTINGS PUSH_SHARED "/settings.ini"
#define HOST "mtalk.google.com"

/* ---------------------------------------------------------------------------------------------------------- time, the log */

#ifndef PUSH_PC
static long long clock_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* The phone's memory that nobody has, in MB: the size of /proc is that. */
static int free_mb(void)
{
    struct stat st;
    return stat("/proc", &st) == 0 ? (int)(st.st_size >> 20) : 0;
}
#endif

static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

void player_log(const char *fmt, ...)
{
    char line[600];
    struct stat st;
    struct tm tm;
    time_t now = time(NULL);
    va_list ap;
    size_t n;
    int fd;
    localtime_r(&now, &tm);
    n = strftime(line, sizeof(line), "%m-%d %H:%M:%S ", &tm);
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof(line) - n - 1, fmt, ap);
    va_end(ap);
    n = strlen(line);
    line[n++] = '\n';
    pthread_mutex_lock(&g_log_lock);
    if (stat(FOLDER "/push.log", &st) == 0 && st.st_size > 200 * 1024) rename(FOLDER "/push.log", FOLDER "/push.prev.log");
    fd = open(FOLDER "/push.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        if (write(fd, line, n) < 0) { /* (a full phone: nothing to be said where) */ }
        close(fd);
    }
    pthread_mutex_unlock(&g_log_lock);
}

/* What Megler's library shows of it: one word and what is to be said after it. */
static void state_is(const char *word, const char *more)
{
    static char said[300];
    char text[300], tmp[] = FOLDER "/state.new";
    FILE *f;
    snprintf(text, sizeof(text), "%s\n%s\n", word, more ? more : "");
    if (!strcmp(text, said)) return;
    snprintf(said, sizeof(said), "%s", text);
    f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "%s%lld\n", text, (long long)time(NULL));
    if (fclose(f) == 0) rename(tmp, FOLDER "/state.txt");
}

/* --------------------------------------------------------------------------------------------- the protocol: its messages */

/*
 * MCS: after a byte that says the version (41), each side sends messages, a byte that says which one, its length as a protobuf
 * varint, and a protobuf. The numbers of the fields are those of Chromium's google_apis/gcm/protocol/mcs.proto.
 */
enum { MCS_VERSION = 41 };
enum { MCS_PING = 0, MCS_PING_ANSWER = 1, MCS_LOGIN = 2, MCS_LOGIN_ANSWER = 3, MCS_CLOSE = 4, MCS_IQ = 7, MCS_DATA = 8 };
#define MESSAGE_MAX (256 * 1024)

typedef struct bytes {
    uint8_t *p;
    size_t n, room;
    bool bad;
} bytes;

static void put(bytes *b, const void *p, size_t n)
{
    if (b->bad || !n) return;
    if (b->n + n > b->room) {
        size_t room = (b->n + n) * 2 + 64;
        uint8_t *q = (uint8_t *)realloc(b->p, room);
        if (!q) { b->bad = true; return; }
        b->p = q;
        b->room = room;
    }
    memcpy(b->p + b->n, p, n);
    b->n += n;
}

static void put_varint(bytes *b, uint64_t v)
{
    uint8_t t[10];
    int n = 0;
    do {
        t[n] = (uint8_t)(v & 127) | (v > 127 ? 128 : 0);
        v >>= 7;
        n++;
    } while (v);
    put(b, t, (size_t)n);
}

static void put_number(bytes *b, int field, uint64_t v)
{
    put_varint(b, (uint64_t)field << 3);
    put_varint(b, v);
}

static void put_text(bytes *b, int field, const void *p, size_t n)
{
    put_varint(b, (uint64_t)field << 3 | 2);
    put_varint(b, n);
    put(b, p, n);
}

static void put_message(bytes *out, int tag, const bytes *body)
{
    uint8_t t = (uint8_t)tag;
    put(out, &t, 1);
    put_varint(out, body->n);
    if (body->n) put(out, body->p, body->n);
    if (body->bad) out->bad = true;
}

/* A varint at p, its length returned: 0 where it is not all there, -1 where it is none. */
static int varint_at(const uint8_t *p, size_t n, uint64_t *v)
{
    size_t i;
    *v = 0;
    for (i = 0; i < n && i < 10; i++) {
        *v |= (uint64_t)(p[i] & 127) << (7 * i);
        if (!(p[i] & 128)) return (int)i + 1;
    }
    return i == 10 ? -1 : 0;
}

/* The next field of a protobuf: false at its end, or where it is damaged (*at is then NULL). */
typedef struct field { int number; uint64_t value; const uint8_t *p; size_t n; } field;
static bool next_field(const uint8_t **at, const uint8_t *end, field *f)
{
    uint64_t key, v;
    int k;
    if (!*at || *at >= end) return false;
    k = varint_at(*at, (size_t)(end - *at), &key);
    if (k <= 0) goto damaged;
    *at += k;
    f->number = (int)(key >> 3);
    f->p = NULL;
    f->n = 0;
    f->value = 0;
    switch (key & 7) {
    case 0:
        k = varint_at(*at, (size_t)(end - *at), &f->value);
        if (k <= 0) goto damaged;
        *at += k;
        return true;
    case 1:
        if (end - *at < 8) goto damaged;
        *at += 8;
        return true;
    case 2:
        k = varint_at(*at, (size_t)(end - *at), &v);
        if (k <= 0 || v > (uint64_t)(end - *at - k)) goto damaged;
        f->p = *at + k;
        f->n = (size_t)v;
        *at += k + (size_t)v;
        return true;
    case 5:
        if (end - *at < 4) goto damaged;
        *at += 4;
        return true;
    default:
        break;
    }
damaged:
    *at = NULL;
    return false;
}

/* A message at the start of what came: how long it is with its head, 0 where it is not all there, -1 where it is none. */
static long message_at(const uint8_t *p, size_t n, int *tag, const uint8_t **body, size_t *size)
{
    uint64_t v;
    int k;
    if (n < 2) return 0;
    k = varint_at(p + 1, n - 1, &v);
    if (k < 0 || (k > 0 && v > MESSAGE_MAX)) return -1;
    if (k == 0 || n < 1 + (size_t)k + v) return 0;
    *tag = p[0];
    *body = p + 1 + k;
    *size = (size_t)v;
    return 1 + k + (long)v;
}

/* ------------------------------------------------------------------------------------------- the messages that came before */

/*
 * The names Google gave the last messages. Those it has not been told of yet are said as the connection is made again, or it
 * would send them once more; and one that comes twice all the same is not given to its app twice.
 */
#define NAMES 60
static struct { char name[120]; bool told; } g_names[NAMES];
static int g_names_at;

static void names_read(void)
{
    char line[200];
    FILE *f = fopen(FOLDER "/received.txt", "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strlen(line) < 3) continue;
        g_names[g_names_at].told = line[0] == '+';
        snprintf(g_names[g_names_at].name, sizeof(g_names[0].name), "%s", line + 2);
        g_names_at = (g_names_at + 1) % NAMES;
    }
    fclose(f);
}

static void names_write(void)
{
    FILE *f = fopen(FOLDER "/received.new", "w");
    int i;
    if (!f) return;
    for (i = 0; i < NAMES; i++) {
        const int k = (g_names_at + i) % NAMES;
        if (g_names[k].name[0]) fprintf(f, "%c %s\n", g_names[k].told ? '+' : '-', g_names[k].name);
    }
    if (fclose(f) == 0) rename(FOLDER "/received.new", FOLDER "/received.txt");
}

/* Whether it came before; it is known from now on. */
static bool name_known(const char *name)
{
    int i;
    for (i = 0; i < NAMES; i++)
        if (!strcmp(g_names[i].name, name)) return true;
    snprintf(g_names[g_names_at].name, sizeof(g_names[0].name), "%s", name);
    g_names[g_names_at].told = false;
    g_names_at = (g_names_at + 1) % NAMES;
    names_write();
    return false;
}

static void names_told(void)
{
    bool any = false;
    int i;
    for (i = 0; i < NAMES; i++)
        if (g_names[i].name[0] && !g_names[i].told) g_names[i].told = any = true;
    if (any) names_write();
}

/* ------------------------------------------------------------------------------------------------- a message for its app */

/* The app's package on BlackBerry 10, "megler.<package>.testDev_...", as its folder in /apps has it; false where Megler has no such app. */
static bool home_of(const char *package, char *out, size_t cap)
{
    char head[300];
    size_t n;
    DIR *d = opendir(PUSH_APPS);
    struct dirent *e;
    bool found = false;
    if (!d) return false;
    snprintf(head, sizeof(head), "megler.%s.testDev", package);
    n = strlen(head);
    while (!found && (e = readdir(d)))
        if (!strncmp(e->d_name, head, n) && !strchr(e->d_name + n, '.')) {
            snprintf(out, cap, "%s", e->d_name);
            found = true;
        }
    closedir(d);
    return found;
}

/*
 * The app's process, which holds the lock push/running/<package> as long as it has its data folder (player.c, data_lock); 0 where none does. Not the lock in that folder itself: every app's is its
 * own group's alone, and none seemed to run -- Telegram's second message had it started again beside itself, and so each one after.
 */
static pid_t runs(const char *home)
{
    char p[700];
    const char *end = strstr(home, ".testDev");
    struct flock l;
    int fd, r;
    if (strncmp(home, "megler.", 7) || !end) return 0;
    snprintf(p, sizeof(p), FOLDER "/running/%.*s", (int)(end - home) - 7, home + 7);
    fd = open(p, O_RDWR);
    if (fd < 0) return 0;
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    r = fcntl(fd, F_GETLK, &l);
    close(fd);
    return r == 0 && l.l_type != F_UNLCK ? l.l_pid : 0;
}

/* A setting of an app's, or else Megler's own, in settings.ini. */
static bool setting(const char *package, const char *name, char *out, size_t cap)
{
    char line[400], own[340], all[100];
    bool found = false;
    FILE *f = fopen(SETTINGS, "r");
    if (!f) return false;
    snprintf(own, sizeof(own), "app.%s.%s=", package, name);
    snprintf(all, sizeof(all), "megler.%s=", name);
    while (fgets(line, sizeof(line), f)) {
        const bool mine = !strncmp(line, own, strlen(own));
        if (!mine && (found || strncmp(line, all, strlen(all)))) continue;
        line[strcspn(line, "\r\n")] = 0;
        snprintf(out, cap, "%s", line + strlen(mine ? own : all));
        found = true;
        if (mine) break;
    }
    fclose(f);
    return found;
}

/* (An app's name goes into the names of files and into a script: letters, digits, dots and lines alone.) */
static bool package_name(const uint8_t *p, size_t n, char *out, size_t cap)
{
    size_t i;
    if (n < 1 || n >= cap || p[0] == '.') return false;
    for (i = 0; i < n; i++) {
        const int c = p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.')) return false;
        if (c == '.' && i && p[i - 1] == '.') return false;
    }
    memcpy(out, p, n);
    out[n] = 0;
    return true;
}

static void write_escaped(FILE *f, const uint8_t *p, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        switch (p[i]) {
        case '\\': fputs("\\\\", f); break;
        case '\n': fputs("\\n", f); break;
        case '\r': fputs("\\r", f); break;
        case '\t': fputs("\\t", f); break;
        case 0: fputs("\\0", f); break;
        default: fputc(p[i], f); break;
        }
    }
}

static void line_of(FILE *f, char kind, const char *key, const void *value, size_t n)
{
    fprintf(f, "%c%s\t", kind, key);
    write_escaped(f, (const uint8_t *)value, n);
    fputc('\n', f);
}

static void line_of_number(FILE *f, char kind, const char *key, uint64_t v)
{
    fprintf(f, "%c%s\t%lld\n", kind, key, (long long)v);
}

/* No more than so many wait for one app: the oldest go, as Google keeps a hundred for a phone that is off. */
static void queue_bounded(const char *folder)
{
    char oldest[64], p[500];
    struct dirent *e;
    int n = 0;
    DIR *d = opendir(folder);
    if (!d) return;
    oldest[0] = 0;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || strchr(e->d_name, '.')) continue;
        n++;
        if (!oldest[0] || strcmp(e->d_name, oldest) < 0) snprintf(oldest, sizeof(oldest), "%s", e->d_name);
    }
    closedir(d);
    if (n <= 60) return;
    snprintf(p, sizeof(p), "%s/%s", folder, oldest);
    unlink(p);
}

/*
 * A DataMessageStanza written for its app: a line for each of the intent's extras, "s<key>\t<value>" a string, "i" an int, "l" a
 * long, "b" bytes in hex (megler.Push reads them). True where it is for an app that Megler has.
 */
static bool message_written(const uint8_t *p, size_t n, char *package, size_t cap, char *home, size_t home_cap)
{
    const uint8_t *at = p, *end = p + n;
    static unsigned count;
    char folder[400], file[500], tmp[500], name[200];
    bool ours;
    FILE *f;
    field v;
    package[0] = name[0] = 0;
    while (next_field(&at, end, &v)) {
        if (v.number == 5 && v.p && !package_name(v.p, v.n, package, cap)) package[0] = 0;
        if ((v.number == 9 || (v.number == 2 && !name[0])) && v.p && v.n < sizeof(name)) {
            memcpy(name, v.p, v.n);
            name[v.n] = 0;
        }
    }
    if (!at || !package[0]) {
        player_log("a message of %u bytes that names no app", (unsigned)n);
        return false;
    }
    if (name[0] && !strpbrk(name, "\r\n") && name_known(name)) {
        player_log("%s: a message that came before", package);
        return false;
    }
    /* (Google Play services' own are not for an app: they run in each of Megler's.) */
    ours = strcmp(package, "com.google.android.gms") && strcmp(package, "com.google.android.gsf") && home_of(package, home, home_cap);
    if (!ours) {
        player_log("%s: a message of %u bytes, and no such app here", package, (unsigned)n);
        return false;
    }
    snprintf(folder, sizeof(folder), QUEUE "/%s", package);
    if (mkdir(folder, 0777) == 0) chmod(folder, 0777);
    queue_bounded(folder);
    snprintf(file, sizeof(file), "%s/%lld-%04u", folder, (long long)time(NULL), ++count % 10000);
    snprintf(tmp, sizeof(tmp), "%s.new", file);
    f = fopen(tmp, "w");
    if (!f) {
        player_log("%s: a message that could not be written (errno %d)", package, errno);
        return false;
    }
    fchmod(fileno(f), 0666);
    at = p;
    while (next_field(&at, end, &v)) {
        switch (v.number) {
        case 3: if (v.p) line_of(f, 's', "from", v.p, v.n); break;
        case 6: if (v.p && v.n) line_of(f, 's', "collapse_key", v.p, v.n); break;
        case 7: {
            const uint8_t *in = v.p, *in_end = v.p + v.n;
            const uint8_t *key = NULL, *value = NULL;
            size_t key_n = 0, value_n = 0;
            field kv;
            while (in && next_field(&in, in_end, &kv)) {
                if (kv.number == 1) key = kv.p, key_n = kv.n;
                if (kv.number == 2) value = kv.p, value_n = kv.n;
            }
            if (key && key_n && !memchr(key, '\t', key_n) && !memchr(key, '\n', key_n)) {
                fputc('s', f);
                fwrite(key, 1, key_n, f);
                fputc('\t', f);
                if (value) write_escaped(f, value, value_n);
                fputc('\n', f);
            }
            break;
        }
        case 17: line_of_number(f, 'i', "google.ttl", v.value); break;
        case 18: line_of_number(f, 'l', "google.sent_time", v.value); break;
        case 21: {
            size_t i;
            fputs("brawData\t", f);
            for (i = 0; v.p && i < v.n; i++) fprintf(f, "%02x", v.p[i]);
            fputc('\n', f);
            break;
        }
        default: break;
        }
    }
    if (name[0]) line_of(f, 's', "google.message_id", name, strlen(name));
    if (fclose(f) != 0 || rename(tmp, file) != 0) {
        player_log("%s: a message that could not be written (errno %d)", package, errno);
        unlink(tmp);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------------------------------------- a closed app's start */

/*
 * An app that does not run is started by root, under its own name (its group is its identity here: the Hub has its notices as
 * its own) and with what the phone's launcher gives it, but with no window asked for (--push).
 */
#define STARTS 40
#define START_AGAIN_MS 20000            /* one whose start came to nothing is tried again so long after it, */
#define START_TRIES 3                   /* so often */
static struct { char package[200], home[260]; long long at; int tries; } g_starts[STARTS];
static pthread_mutex_t g_starts_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_starts_any = PTHREAD_COND_INITIALIZER;

static void start_wanted(const char *package, const char *home)
{
    int i, k = -1;
    pthread_mutex_lock(&g_starts_lock);
    for (i = 0; i < STARTS; i++) {
        if (!strcmp(g_starts[i].package, package)) { k = i; break; }
        if (k < 0 && !g_starts[i].package[0]) k = i;
    }
    if (k >= 0) {
        snprintf(g_starts[k].package, sizeof(g_starts[k].package), "%s", package);
        snprintf(g_starts[k].home, sizeof(g_starts[k].home), "%s", home);
        if (g_starts[k].tries >= START_TRIES) g_starts[k].tries = 0;
    }
    pthread_cond_signal(&g_starts_any);
    pthread_mutex_unlock(&g_starts_lock);
}

static bool queue_empty(const char *package)
{
    char p[400];
    struct dirent *e;
    bool any = false;
    DIR *d;
    snprintf(p, sizeof(p), QUEUE "/%s", package);
    d = opendir(p);
    if (!d) return true;
    while (!any && (e = readdir(d))) any = e->d_name[0] != '.' && !strchr(e->d_name, '.');
    closedir(d);
    return !any;
}

/*
 * (The launcher gives an app's folder its links -- app, pps, shared ... -- as it starts the app, in the path space, not on the disk: since the phone was switched on, an app that nobody has opened
 * has none. The same ones are made here then, and the player is started by its real path: no app was started for a message after a restart of the phone, until its user had opened it.)
 */
static void start_script(const char *home, char *out, size_t cap)
{
    snprintf(out, cap,
             "H='%s'; A=" PUSH_APPS "/$H; D=" PUSH_APPDATA "/$H\n"
             "[ -f \"$A/META-INF/MANIFEST.MF\" ] && [ -f \"$A/native/megler-player\" ] && [ -d \"$D/data\" ] || { echo 'error: it is not there'; exit 1; }\n"
             "set -- $(ls -ldn \"$A\"); G=$4\n"
             "[ \"$G\" -gt 0 ] || { echo 'error: no group'; exit 1; }\n"
             "E=$(sed -n 's/^Entry-Point: app\\/native\\/megler-player//p' \"$A/META-INF/MANIFEST.MF\" | sed -n 1p)\n"
             "ulimit -d unlimited 2>/dev/null; ulimit -v unlimited 2>/dev/null\n"
             "cd \"$D\" || exit 1\n"
             "[ -e app ] || ln -sP \"../../../../apps/$H\" \"$D/app\"\n"
             "[ -e config ] || ln -sP \"../../config/$H\" \"$D/config\"\n"
             "[ -e db ] || ln -sP ../../db \"$D/db\"\n"
             "[ -e shared ] || ln -sP ../../shared \"$D/shared\"\n"
             "export HOME=$D/data TMPDIR=$D/tmp TEMP=$D/tmp TMP=$D/tmp SANDBOX=$D\n"
             "unset WINDOW_TYPE\n"
             "on -d -u 100:$G,1000,1001,1005,750 \"$A/native/megler-player\" $E --push < /dev/null > /dev/null 2>&1 && echo started || echo \"error: on said $?\"\n",
             home);
}

/*
 * One look at what is to be started, by the program's own thread twice a second. The next one's turn comes when the one before it has taken its messages, a minute at the most: until then it is
 * being started, all of a phone's processors at it. And no more than two that were started so are there at once, the second where the phone has the memory for it.
 */
#define AT_ONCE 2
#define SECOND_MB 250
static char g_now_home[AT_ONCE][260], g_now_package[200];

static void starts_apply(void)
{
    static long long now_at;
    char script[2600], out[600];
    int i, k = -1, there = 0, room = -1;
    const long long t = clock_ms();
    if (g_now_package[0]) {
        const bool lives = runs(g_now_home[0]) > 0;
        if (t - now_at < 60000 && (lives ? !queue_empty(g_now_package) : t - now_at < 4000)) return;
        g_now_package[0] = 0;
    }
    for (i = 0; i < AT_ONCE; i++) {
        if (g_now_home[i][0] && runs(g_now_home[i]) <= 0) g_now_home[i][0] = 0;
        if (g_now_home[i][0]) there++;
        else room = i;
    }
    if (room < 0 || (there && free_mb() < SECOND_MB)) return;
    pthread_mutex_lock(&g_starts_lock);
    for (i = 0; i < STARTS; i++) {
        if (!g_starts[i].package[0]) continue;
        if (runs(g_starts[i].home) > 0 || queue_empty(g_starts[i].package)) {
            g_starts[i].package[0] = 0;
            g_starts[i].tries = 0;
            g_starts[i].at = 0;
            continue;
        }
        if (g_starts[i].tries >= START_TRIES || (g_starts[i].at && t - g_starts[i].at < START_AGAIN_MS)) continue;
        if (k < 0 || g_starts[i].at < g_starts[k].at) k = i;
    }
    if (k >= 0) {
        g_starts[k].at = t;
        g_starts[k].tries++;
        /* (The one that is being started is the first of them.) */
        if (room) snprintf(g_now_home[room], sizeof(g_now_home[0]), "%s", g_now_home[0]);
        snprintf(g_now_home[0], sizeof(g_now_home[0]), "%s", g_starts[k].home);
        snprintf(g_now_package, sizeof(g_now_package), "%s", g_starts[k].package);
        now_at = t;
    }
    pthread_mutex_unlock(&g_starts_lock);
    if (k < 0) return;
    start_script(g_now_home[0], script, sizeof(script));
    if (!root_run(script, out, sizeof(out), NULL) || !strstr(out, "started")) {
        out[strcspn(out, "\r\n")] = 0;
        player_log("%s: not started: %.300s", g_now_package, out);
        g_now_home[0][0] = g_now_package[0] = 0;
        return;
    }
    player_log("%s: started for its message", g_now_package);
}

/* What a message's app is to have: its turn to run, unless it runs, or its user has it rest out of sight, or wants nothing of it. */
static void message_came(const uint8_t *p, size_t n)
{
    char package[200], home[260], v[40];
    if (!message_written(p, n, package, sizeof(package), home, sizeof(home))) return;
    if (runs(home) > 0) {
        player_log("%s: a message of %u bytes: it runs", package, (unsigned)n);
        return;
    }
    /* (Google Play has a dozen a day, for its own updates of apps: they wait until it is opened, where the user does not say otherwise.) */
    if (!setting(package, "push", v, sizeof(v))) snprintf(v, sizeof(v), "%s", strcmp(package, "com.android.vending") ? "on" : "off");
    if (!strcmp(v, "off")) {
        player_log("%s: a message of %u bytes, for when it is opened: its notifications are off while it is closed", package, (unsigned)n);
        return;
    }
    if (setting(package, "background", v, sizeof(v)) && !strcmp(v, "rest")) {
        player_log("%s: a message of %u bytes, for when it is opened: it rests out of sight", package, (unsigned)n);
        return;
    }
    player_log("%s: a message of %u bytes: it is started", package, (unsigned)n);
    start_wanted(package, home);
}

/* --------------------------------------------------------------------------------------------------------- the connection */

typedef struct identity { uint64_t number, token; } identity;

static bool identity_read(identity *id)
{
    char text[100];
    FILE *f = fopen(IDENTITY, "r");
    size_t n = f ? fread(text, 1, sizeof(text) - 1, f) : 0;
    if (f) fclose(f);
    text[n] = 0;
    id->number = id->token = 0;
    return sscanf(text, "%" SCNu64 ":%" SCNu64, &id->number, &id->token) == 2 && id->number && id->token;
}

static void login(bytes *out, const identity *id)
{
    static const uint8_t version = MCS_VERSION;
    bytes b, s;
    char number[24], text[40];
    int i;
    memset(&b, 0, sizeof(b));
    memset(&s, 0, sizeof(s));
    snprintf(number, sizeof(number), "%" PRIu64, id->number);
    put_text(&b, 1, "android-34", 10);
    put_text(&b, 2, "mcs.android.com", 15);
    put_text(&b, 3, number, strlen(number));
    put_text(&b, 4, number, strlen(number));
    snprintf(text, sizeof(text), "%" PRIu64, id->token);
    put_text(&b, 5, text, strlen(text));
    snprintf(text, sizeof(text), "android-%" PRIx64, id->number);
    put_text(&b, 6, text, strlen(text));
    put_text(&s, 1, "new_vc", 6);
    put_text(&s, 2, "1", 1);
    put_text(&b, 8, s.p, s.n);
    for (i = 0; i < NAMES; i++)
        if (g_names[i].name[0] && !g_names[i].told) put_text(&b, 10, g_names[i].name, strlen(g_names[i].name));
    put_number(&b, 12, 0);              /* adaptive_heartbeat */
    put_number(&b, 14, 1);              /* use_rmq2: messages have names, and are said to have come by them */
    put_number(&b, 16, 2);              /* auth_service: ANDROID_ID */
    put_number(&b, 17, 1);              /* network_type: Wi-Fi */
    put(out, &version, 1);
    put_message(out, MCS_LOGIN, &b);
    if (s.bad) out->bad = true;
    free(s.p);
    free(b.p);
}

/* How long the connection may be silent before we say something: longer each time that it held, shorter where it did not. */
#define QUIET_FIRST_S 300
#define QUIET_LEAST_S 120
#define QUIET_MOST_S 900
static int g_quiet_s = QUIET_FIRST_S;

/*
 * What is between the phone and Google may end a connection that says nothing for a while (a VPN on a Leap: 189 of 198 connections of a day were closed after 40 to 56 s of silence, each signed in to
 * again, 233 times, and Google refused the sign-in in the end). Two ends in a row after about the same silence are taken for such a limit, and on this network we speak before it.
 */
#define LIMIT_LEAST_S 30
static int g_limit_s, g_closed_after_s;          /* how often to speak by that, 0: no limit is known; after how much silence the last one was closed */

/*
 * Kept for the program's next start, with the network it is of: on a Leap the navigator ended the program 31 times in a night, and each start learnt it anew by two
 * connections lost. Six hours old it is asked about again.
 */
#define LIMIT_FILE FOLDER "/limit.txt"
#define LIMIT_KEPT_S (6 * 3600)
static char g_network[64];

static void limit_write(void)
{
    FILE *f = g_network[0] ? fopen(LIMIT_FILE, "w") : NULL;
    if (!f) return;
    fprintf(f, "%d %lld %s\n", g_limit_s, (long long)time(NULL), g_network);
    fclose(f);
}

/* Another network, or the first one there is: what is known of it, or as at first. */
static void quiet_anew(const char *network)
{
    char of[64] = "";
    long long at = 0;
    const long long now = (long long)time(NULL);
    int limit = 0;
    FILE *f = network && network[0] ? fopen(LIMIT_FILE, "r") : NULL;
    snprintf(g_network, sizeof(g_network), "%s", network ? network : "");
    g_quiet_s = QUIET_FIRST_S;
    g_limit_s = g_closed_after_s = 0;
    if (!f) return;
    if (fscanf(f, "%d %lld %63[^\n]", &limit, &at, of) == 3 && !strcmp(of, network) && at <= now && now - at < LIMIT_KEPT_S && limit >= LIMIT_LEAST_S && limit < QUIET_FIRST_S)
        g_quiet_s = g_limit_s = limit;
    fclose(f);
}

static void closed_after(int silent_s)
{
    const int before = g_closed_after_s;
    if (silent_s < 20 || silent_s >= g_quiet_s) return;
    g_closed_after_s = silent_s;
    if (!before || silent_s - before > 12 || before - silent_s > 12) return;
    g_limit_s = (silent_s < before ? silent_s : before) * 3 / 4;
    if (g_limit_s < LIMIT_LEAST_S) g_limit_s = LIMIT_LEAST_S;
    if (g_quiet_s <= g_limit_s) return;
    g_quiet_s = g_limit_s;
    limit_write();
    player_log("connections are closed here after %d s of silence: something is said every %d s", silent_s, g_quiet_s);
}

enum { OVER = 0, OVER_REFUSED = 1 };

/*
 * One connection from its sign-in to its end; *held_ms: how long it was signed in. The streams are counted as the protocol has
 * it: each message that came since the sign-in is one, its answer the first.
 */
static int converse(fetch_tls *c, const identity *id, long long *held_ms, char *why, size_t why_cap)
{
    bytes in, out;
    bool version = false, signed_in = false, waits = false;
    unsigned came = 0, told = 0;
    long long at = clock_ms(), last = at, asked = at, came_at = 0, began = 0;
    int result = OVER;
    memset(&in, 0, sizeof(in));
    memset(&out, 0, sizeof(out));
    *held_ms = 0;
    snprintf(why, why_cap, "it was closed");
    login(&out, id);
    if (out.bad || !fetch_tls_write(c, out.p, out.n)) {
        snprintf(why, why_cap, "the sign-in could not be sent");
        goto over;
    }
    for (;;) {
        uint8_t part[4096];
        /* (Until the next thing there is to say, or to have waited for: a phone that is woken each second does not sleep.) */
        long long until = !signed_in || waits ? asked + 30000 : last + 1000ll * g_quiet_s;
        int n;
        if (!waits && came_at && came_at + 5000 < until) until = came_at + 5000;
        until -= clock_ms();
        n = fetch_tls_read(c, part, sizeof(part), until < 100 ? 100 : (int)until + 50);
        size_t used = 0;
        at = clock_ms();
        if (n < 0) {
            if (signed_in) closed_after((int)((at - (asked > last ? asked : last)) / 1000));
            break;
        }
        if (n > 0) {
            last = at;
            put(&in, part, (size_t)n);
            if (in.bad) { snprintf(why, why_cap, "no memory"); break; }
        }
        if (!version && in.n) {
            version = true;
            used = 1;                    /* the server's own version: 38 to 41, all alike */
        }
        for (;;) {
            const uint8_t *body;
            size_t size;
            int tag;
            const long whole = message_at(in.p + used, in.n - used, &tag, &body, &size);
            if (whole < 0) { snprintf(why, why_cap, "what came is no message"); goto over; }
            if (whole == 0) break;
            came++;
            if (tag == MCS_LOGIN_ANSWER) {
                const uint8_t *p = body;
                field f;
                while (next_field(&p, body + size, &f))
                    if (f.number == 3) {
                        const uint8_t *q = f.p;
                        field e;
                        uint64_t code = 0;
                        while (q && next_field(&q, f.p + f.n, &e)) if (e.number == 1) code = e.value;
                        snprintf(why, why_cap, "Google refused the sign-in (error %d)", (int)code);
                        result = OVER_REFUSED;
                        goto over;
                    }
                signed_in = true;
                began = at;
                names_told();
                player_log("signed in to " HOST);
                state_is("connected", NULL);
            } else if (tag == MCS_DATA) {
                message_came(body, size);
                came_at = came_at ? came_at : at;
            } else if (tag == MCS_PING) {
                bytes b;
                memset(&b, 0, sizeof(b));
                put_number(&b, 2, came);
                out.n = 0;
                put_message(&out, MCS_PING_ANSWER, &b);
                free(b.p);
                if (out.bad || !fetch_tls_write(c, out.p, out.n)) goto over;
                told = came;
                names_told();
            } else if (tag == MCS_PING_ANSWER) {
                waits = false;
                names_told();
                if (at - began > 1000ll * g_quiet_s && g_quiet_s < QUIET_MOST_S && !g_limit_s) g_quiet_s += 60;
            } else if (tag == MCS_CLOSE) {
                snprintf(why, why_cap, "Google closed it");
                goto over;
            }
            used += (size_t)whole;
        }
        if (used) {
            memmove(in.p, in.p + used, in.n - used);
            in.n -= used;
        }
        if (!signed_in) {
            if (at - asked >= 30000) { snprintf(why, why_cap, "no answer to the sign-in"); break; }
            continue;
        }
        if (waits && at - asked >= 30000) {
            snprintf(why, why_cap, "no answer after %d s of silence", g_quiet_s);
            if (g_quiet_s > QUIET_LEAST_S) g_quiet_s = g_quiet_s - 120 < QUIET_LEAST_S ? QUIET_LEAST_S : g_quiet_s - 120;
            break;
        }
        /* (Said so long after the last word; and five seconds after messages came, that they did.) */
        if (!waits && (at - last >= 1000ll * g_quiet_s || (came_at && at - came_at >= 5000 && came != told))) {
            bytes b;
            memset(&b, 0, sizeof(b));
            put_number(&b, 2, came);
            out.n = 0;
            put_message(&out, MCS_PING, &b);
            free(b.p);
            if (out.bad || !fetch_tls_write(c, out.p, out.n)) goto over;
            told = came;
            came_at = 0;
            waits = true;
            asked = at;
        }
    }
over:
    if (signed_in) *held_ms = clock_ms() - began;
    free(in.p);
    free(out.p);
    return result;
}

static volatile bool g_online = true, g_network_changed, g_quit;
static fetch_tls *volatile g_connection;
static pthread_mutex_t g_connection_lock = PTHREAD_MUTEX_INITIALIZER;

/* Waits so long, or until the network changes. */
static void wait_s(int s)
{
    const long long until = clock_ms() + 1000ll * s;
    while (!g_quit && !g_network_changed && clock_ms() < until) usleep(500000);
    g_network_changed = false;
}

static void *connection_main(void *unused)
{
    static const char *const ports[] = { "5228", "443", "5229", "5230" };
    static const int waits[] = { 2, 5, 15, 30, 60, 120, 300, 600 };
    int fails = 0, port = 0;
    (void)unused;
    while (!g_quit) {
        identity id;
        char why[200];
        fetch_tls *c;
        long long held = 0;
        int r;
        if (!identity_read(&id)) {
            state_is("no-account", NULL);
            wait_s(60);
            continue;
        }
        if (!g_online) {
            state_is("offline", NULL);
            wait_s(60);
            continue;
        }
        g_network_changed = false;
        c = fetch_tls_open(HOST, ports[port], NULL, why, sizeof(why));
        if (!c) {
            if (fails < 3 || fails % 10 == 0) player_log("no connection: %s", why);
            state_is("waits", why);
            port = (port + 1) % 4;
            wait_s(waits[fails < 7 ? fails : 7]);
            fails++;
            continue;
        }
        pthread_mutex_lock(&g_connection_lock);
        g_connection = c;
        pthread_mutex_unlock(&g_connection_lock);
        r = converse(c, &id, &held, why, sizeof(why));
        pthread_mutex_lock(&g_connection_lock);
        g_connection = NULL;
        pthread_mutex_unlock(&g_connection_lock);
        fetch_tls_close(c);
        if (g_quit) break;
        if (held > 60000) fails = 0;
        if (held > 0 || fails < 3 || fails % 10 == 0 || r == OVER_REFUSED) player_log("the connection is over after %lld s: %s", held / 1000, why);
        state_is(r == OVER_REFUSED ? "refused" : "waits", why);
        if (r == OVER_REFUSED) wait_s(1800);
        else if (held <= 0) port = (port + 1) % 4;
        if (!g_network_changed) wait_s(waits[fails < 7 ? fails : 7]);
        fails++;
    }
    return NULL;
}

static void *starts_main(void *unused)
{
    (void)unused;
    while (!g_quit) {
        int i;
        bool any = false;
        /* (Nothing to be started: it sleeps, and the phone with it.) */
        pthread_mutex_lock(&g_starts_lock);
        while (!any) {
            for (i = 0; i < STARTS && !any; i++) any = g_starts[i].package[0] && g_starts[i].tries < START_TRIES;
            if (!any) pthread_cond_wait(&g_starts_any, &g_starts_lock);
        }
        pthread_mutex_unlock(&g_starts_lock);
        starts_apply();
        usleep(500000);
    }
    return NULL;
}

#ifndef PUSH_PC
/* ------------------------------------------------------------------------------------------------------------ the program */

#include <bps/bps.h>
#include <bps/navigator.h>
#include <bps/navigator_invoke.h>
#include <bps/netstatus.h>
#include <dlfcn.h>
#include <signal.h>

static void network_is(netstatus_info_t *info)
{
    static char was[64];
    const char *name = netstatus_info_get_default_interface(info);
    const bool online = netstatus_info_get_availability(info);
    if (online == g_online && !strcmp(was, name ? name : "")) return;
    snprintf(was, sizeof(was), "%s", name ? name : "");
    g_online = online;
    quiet_anew(name);
    g_network_changed = true;
    pthread_mutex_lock(&g_connection_lock);
    if (g_connection) fetch_tls_break(g_connection);
    pthread_mutex_unlock(&g_connection_lock);
}

/* The one of its kind, from now on; with `look`, only whether it would be. */
static bool alone(bool look)
{
    int fd;
    struct flock l;
    fd = open(FOLDER "/push.lock", O_RDWR | O_CREAT, 0666);
    if (fd < 0) return true;
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    if (!look) return fcntl(fd, F_SETLK, &l) == 0;           /* (open as long as the program runs) */
    look = fcntl(fd, F_GETLK, &l) != 0 || l.l_type == F_UNLCK;
    close(fd);
    return look;
}

/*
 * Asked for something: a chat was pressed in the Hub, whose app is opened on it; or by Megler's library, which has changed a setting. A program without a window may ask for others of its kind alone
 * ("Received invoke for target of different type", the navigator): the launcher opens the app, as root asks it to, and which chat it is waits for the app's player in a file (app/bb10/pushed.c).
 */
static void invoked(bps_event_t *ev)
{
    const navigator_invoke_invocation_t *of = navigator_invoke_event_get_invocation(ev);
    const char *action = of ? navigator_invoke_invocation_get_action(of) : NULL, *data = of ? (const char *)navigator_invoke_invocation_get_data(of) : NULL;
    const int n = of ? navigator_invoke_invocation_get_data_length(of) : 0;
    char package[200], key[24], home[260], script[500], out[300];
    if (action && !strcmp(action, "bb.action.system.TIMER_FIRED")) return;
    if (!action || strcmp(action, "bb.action.VIEW")) {
        hub_wake();
        return;
    }
    if (!data || !hub_pressed(data, n, package, sizeof(package), key, sizeof(key)) || !home_of(package, home, sizeof(home))) {
        player_log("an entry was pressed in the Hub that is of no app (%d bytes)", n);
        return;
    }
    snprintf(script, sizeof(script), "print \"msg::launchApp\\ndat::%s\\nid::megler\" > /pps/system/navigator/control && echo started\n", home);
    player_log("%s: a chat was pressed in the Hub: %s", package, root_run(script, out, sizeof(out), NULL) && strstr(out, "started") ? "it is opened" : "it is not opened");
}

/*
 * A timer of the phone's own that starts this program every ten minutes (five are refused), where it does not run: the navigator ends the programs nobody has opened for the longest as memory runs short, and
 * one without a window is never opened. (It knows a timer by its name: the same again is refused, and it goes with the package.)
 */
static void timer_set(void)
{
    /* (Since BlackBerry 10.3: looked up, for this runs on 10.2.1 too.) */
#define L(name) __typeof__(navigator_invoke_##name) *name = (__typeof__(navigator_invoke_##name) *)dlsym(RTLD_DEFAULT, "navigator_invoke_" #name)
    L(timer_registration_create); L(timer_registration_set_id); L(timer_registration_set_timer_id); L(timer_registration_set_action); L(timer_registration_set_target);
    L(timer_registration_set_recurrence_rule); L(timer_registration_send); L(timer_registration_destroy);
    L(recurrence_rule_create); L(recurrence_rule_set_interval); L(recurrence_rule_set_start_date); L(recurrence_rule_destroy);
    L(specific_time_create); L(specific_time_set_year); L(specific_time_set_month); L(specific_time_set_day); L(specific_time_set_hour); L(specific_time_set_minute); L(specific_time_set_time_zone);
    L(specific_time_destroy);
#undef L
    navigator_invoke_timer_registration_t *reg = NULL;
    navigator_invoke_recurrence_rule_t *rule = NULL;
    navigator_invoke_specific_time_t *from = NULL;
    const time_t now = time(NULL);
    struct tm t;
    if (!timer_registration_create || !timer_registration_set_id || !timer_registration_set_timer_id || !timer_registration_set_action || !timer_registration_set_target || !timer_registration_set_recurrence_rule
        || !timer_registration_send || !timer_registration_destroy || !recurrence_rule_create || !recurrence_rule_set_interval || !recurrence_rule_set_start_date || !recurrence_rule_destroy || !specific_time_create
        || !specific_time_set_year || !specific_time_set_month || !specific_time_set_day || !specific_time_set_hour || !specific_time_set_minute || !specific_time_set_time_zone || !specific_time_destroy) {
        player_log("this BlackBerry 10 has no timers for programs without a window");
        return;
    }
    gmtime_r(&now, &t);
    if (timer_registration_create(&reg, NAVIGATOR_INVOKE_TIMER_TRIGGER_RECURRENT) != BPS_SUCCESS) return;
    if (recurrence_rule_create(&rule, NAVIGATOR_INVOKE_RECURRENCE_RULE_FREQUENCY_MINUTELY) == BPS_SUCCESS && specific_time_create(&from) == BPS_SUCCESS) {
        specific_time_set_year(from, t.tm_year + 1900);
        specific_time_set_month(from, t.tm_mon + 1);
        specific_time_set_day(from, t.tm_mday);
        specific_time_set_hour(from, t.tm_hour);
        specific_time_set_minute(from, t.tm_min);
        specific_time_set_time_zone(from, "Etc/GMT");
        recurrence_rule_set_interval(rule, 10);
        recurrence_rule_set_start_date(rule, from);
        timer_registration_set_id(reg, "megler.push");
        timer_registration_set_timer_id(reg, "megler.push");
        timer_registration_set_action(reg, NAVIGATOR_INVOKE_TIMER_ACTION_REGISTER);
        timer_registration_set_target(reg, "megler.push.headless");
        timer_registration_set_recurrence_rule(reg, rule);
        if (timer_registration_send(reg) != BPS_SUCCESS) player_log("the phone's timer was not asked for (errno %d)", errno);
    }
    if (from) specific_time_destroy(from);
    if (rule) recurrence_rule_destroy(rule);
    timer_registration_destroy(reg);
}

/* Opened as an app with a window, which it has not: BlackBerry 10 has asked for its permissions by then, and the part without a window is asked for, where the phone has not started it. */
static int ask(void)
{
    navigator_invoke_invocation_t *inv = NULL;
    int i;
    player_log("opened: the phone has asked for the permissions");
    if (!alone(true)) return 0;
    if (bps_initialize() != BPS_SUCCESS || navigator_request_events(0) != BPS_SUCCESS || navigator_invoke_invocation_create(&inv) != BPS_SUCCESS) return 1;
    navigator_invoke_invocation_set_id(inv, "begin");
    navigator_invoke_invocation_set_target(inv, "megler.push.headless");
    navigator_invoke_invocation_set_action(inv, "bb.action.OPEN");
    navigator_invoke_invocation_set_type(inv, "application/x-megler-push");
    navigator_invoke_invocation_send(inv);
    navigator_invoke_invocation_destroy(inv);
    for (i = 0; i < 10; i++) {
        bps_event_t *ev = NULL;
        bps_get_event(&ev, 500);
        if (!ev || bps_event_get_domain(ev) != navigator_get_domain() || bps_event_get_code(ev) != NAVIGATOR_INVOKE_TARGET_RESULT) continue;
        if (navigator_event_get_err(ev)) player_log("its part without a window was not started: %s", navigator_event_get_err(ev));
        break;
    }
    bps_shutdown();
    return 0;
}

int main(int argc, char **argv)
{
    pthread_attr_t a;
    pthread_t t;
    char v[16];
    mode_t was = umask(0);
    mkdir(FOLDER, 0777);
    mkdir(QUEUE, 0777);
    mkdir(FOLDER "/pressed", 0777);
    umask(was & 02);
    if (argc > 1 && !strcmp(argv[1], "--ask")) return ask();
    if (!alone(false)) return 0;
    if (setting("", "push", v, sizeof(v)) && !strcmp(v, "off")) {
        player_log("switched off in Megler's settings");
        state_is("off", NULL);
        return 0;
    }
    signal(SIGPIPE, SIG_IGN);
    player_log("megler-push begins, process %d", (int)getpid());
    names_read();
    if (bps_initialize() != BPS_SUCCESS || navigator_request_events(0) != BPS_SUCCESS) player_log("no events of the phone's (errno %d)", errno);
    if (netstatus_request_events(0) == BPS_SUCCESS) {
        netstatus_info_t *info = NULL;
        if (netstatus_get_info(&info) == BPS_SUCCESS && info) {
            network_is(info);
            netstatus_free_info(&info);
        }
    }
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 128 * 1024);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, connection_main, NULL) != 0 || pthread_create(&t, &a, starts_main, NULL) != 0) {
        player_log("no threads (errno %d)", errno);
        return 1;
    }
    hub_begin();
    timer_set();
    while (!g_quit) {
        bps_event_t *ev = NULL;
        if (bps_get_event(&ev, -1) != BPS_SUCCESS || !ev) {
            sleep(1);
            continue;
        }
        if (bps_event_get_domain(ev) == netstatus_get_domain()) {
            if (bps_event_get_code(ev) == NETSTATUS_INFO) network_is(netstatus_event_get_info(ev));
        } else if (bps_event_get_domain(ev) == navigator_get_domain() && bps_event_get_code(ev) == NAVIGATOR_INVOKE_TARGET) {
            invoked(ev);
        } else if (bps_event_get_domain(ev) == navigator_get_domain() && bps_event_get_code(ev) == NAVIGATOR_INVOKE_TARGET_RESULT) {
            if (navigator_event_get_err(ev)) player_log("what was asked of the phone was refused: %s", navigator_event_get_err(ev));
        } else if (bps_event_get_domain(ev) == navigator_get_domain() && bps_event_get_code(ev) == NAVIGATOR_INVOKE_TIMER_REGISTRATION) {
            const char *err = navigator_event_get_err(ev);
            player_log("the phone's timer: %s%s", err ? "there already, or refused: " : "taken", err ? err : "");
        } else if (bps_event_get_domain(ev) == navigator_get_domain() && bps_event_get_code(ev) == NAVIGATOR_EXIT) {
            g_quit = true;
        }
    }
    player_log("megler-push ends");
    bps_shutdown();
    return 0;
}
#endif
