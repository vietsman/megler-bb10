/*
 * The apps' code compiled ahead of time (ART), in Megler's shared folder: an app's own data folder is its sandbox's alone, and it is the library that has the code compiled as it installs the
 * app and after an update (megler-player --compile, player.c; Compile.cpp of the library).
 *
 *   aot/<package>         what the app runs. Who uses it holds a lock on its file `lock`: an app one that others share, who changes it the whole.
 *   aot/<package>.next    where a compile makes it, with a lock of its own. `ready` in it: it is whole, and to be put in the other's place once nobody runs the app -- by the
 *                         compile at its end, or by the app as it next starts.
 *
 * So an app that is open is compiled too, and the code there is stays its own until there is other. (Both used to be one folder: an app that ran in the background was "later" for ever --
 * Google Play Store 50 times on one Passport --, and one that was opened in the middle of its compile had no code at all, its old one taken apart.)
 *
 * And a compile gives way to an app that comes in front of its user, for it would have the flash and some hundreds of MB of the memory. It ended for that, with all it had done: a minute of work
 * for an app such as Play Store or WhatsApp, on a phone whose user is never that long without one -- cut off 50 times in an afternoon, 810 s thrown away, and 36 of the 46 starts in the logs of two
 * Passports were of apps that had no code (2026-12-28). Now it stands still while the phone has the memory for both, and goes on from there.
 */
#include "player.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#if defined(__QNXNTO__)
#include <sys/neutrino.h>
#endif

#define IN_FRONT_LOCK AOT_FOLDER "/in-front.lock"
#define LIBRARY_LOCK AOT_FOLDER "/library-front.lock"
#ifndef AOT_WAIT_US
#define AOT_WAIT_US 20000
#endif

/* ------------------------------------------------------------------------------------------------ who is in front */

/*
 * The app in front of its user holds a lock on aot/in-front.lock, which has its name. Of the lowest priority as a compile is, it has the flash to itself for a minute and more an app: right
 * after an update of Megler, with 24 apps to be looked through, TikTok Lite's first video came after 77 s, and after 15 with nothing compiled beside it (the Leap, 2026-12-27).
 */
void player_in_front(const char *package, bool now)
{
    static int fd = -1;
    static bool held;
    struct flock l;
    if (held == now || (now && !package[0])) return;
    if (fd < 0) fd = open(IN_FRONT_LOCK, O_RDWR | O_CREAT, 0664);
    if (fd < 0) return;
    memset(&l, 0, sizeof(l));
    l.l_type = now ? F_RDLCK : F_UNLCK;
    l.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETLK, &l) != 0) return;
    held = now;
    if (now && pwrite(fd, package, strlen(package), 0) > 0) ftruncate(fd, (off_t)strlen(package));
}

/*
 * Whether an app is in front, other than `beside` (NULL: any), and which. (Nothing here but calls of the system: player_compile_rests asks it with all other threads held.) None is while Megler
 * itself is, which has a lock of its own then (Compile.cpp): an app that the phone stopped before it could say that it is not in front any more holds its lock still. Until 0.1.0.95 a compile
 * begun at such a moment was told to go on beside that app, and did for as long as it ran: Messenger, opened a minute after an update on a Leap, had two compiles beside it on both cores.
 */
bool player_other_in_front(const char *beside, char *name, size_t cap)
{
    static int fd = -1, library = -1;
    struct flock l;
    int n;
    if (fd < 0 && (fd = open(IN_FRONT_LOCK, O_RDWR)) < 0) return false;
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    if (fcntl(fd, F_GETLK, &l) != 0 || l.l_type == F_UNLCK) return false;
    if (library >= 0 || (library = open(LIBRARY_LOCK, O_RDWR)) >= 0) {
        struct flock m;
        memset(&m, 0, sizeof(m));
        m.l_type = F_WRLCK;
        m.l_whence = SEEK_SET;
        if (fcntl(library, F_GETLK, &m) == 0 && m.l_type != F_UNLCK) return false;
    }
    n = (int)pread(fd, name, cap - 1, 0);
    name[n > 0 ? n : 0] = 0;
    return !beside || strcmp(name, beside) != 0;
}

/* ------------------------------------------------------------------------------------------------------ the folders */

static void folder_made(const char *path)
{
    char p[1100], *s;
    snprintf(p, sizeof(p), "%s", path);
    for (s = p + 1; *s; s++)
        if (*s == '/') {
            *s = 0;
            mkdir(p, 0775);
            *s = '/';
        }
    mkdir(p, 0775);
}

/* A lock on the folder's file `lock`, for as long as the descriptor is open: -1 where another process has one that is in its way, after so many turns of asking. */
static int lock_on(const char *folder, bool whole, int turns, int *waited)
{
    char p[1100];
    struct flock l;
    int fd, k;
    snprintf(p, sizeof(p), "%s/lock", folder);
    if ((fd = open(p, O_RDWR)) < 0) {
        folder_made(folder);
        fd = open(p, O_RDWR | O_CREAT, 0664);
    }
    if (fd < 0) return -1;
    memset(&l, 0, sizeof(l));
    l.l_type = whole ? F_WRLCK : F_RDLCK;
    l.l_whence = SEEK_SET;
    for (k = 0;; k++) {
        if (fcntl(fd, F_SETLK, &l) == 0) {
            if (waited) *waited = k;
            return fd;
        }
        if (k >= turns) break;
        usleep(AOT_WAIT_US);
    }
    close(fd);
    return -1;
}

/* The code a compile has left ready put in the app's folder. False: there is none, or the app runs. */
bool player_code_put(const char *package)
{
    char here[600], next[620], ready[700], a[700], b[700], from[700], old[700];
    struct timespec t;
    bool ok = false;
    int fd;
    if (!package[0]) return false;
    snprintf(here, sizeof(here), "%s/%s", AOT_FOLDER, package);
    snprintf(next, sizeof(next), "%s.next", here);
    snprintf(ready, sizeof(ready), "%s/ready", next);
    if (access(ready, F_OK) != 0) return false;
    if ((fd = lock_on(here, true, 0, NULL)) < 0) return false;
    /* (Another may have put it there meanwhile; or have ended in the middle of it, and there is only the word.) */
    snprintf(a, sizeof(a), "%s/dalvik-cache", next);
    snprintf(b, sizeof(b), "%s/dalvik-cache", here);
    clock_gettime(CLOCK_REALTIME, &t);
    /* (The library takes away what is named so.) */
    snprintf(old, sizeof(old), "%s/work-%lx%05lx", AOT_FOLDER, (unsigned long)t.tv_sec, (unsigned long)t.tv_nsec / 1000);
    if (access(ready, F_OK) == 0) {
        snprintf(from, sizeof(from), "%s/from", next);
        unlink(from);
        if (access(a, F_OK) != 0) unlink(ready);
        else if (rename(b, old) == 0 || errno == ENOENT) {
            ok = rename(a, b) == 0;
            if (ok) unlink(ready);
            else {
                player_log("code: what was compiled of %s could not be put in its place (%s)", package, strerror(errno));
                rename(old, b);
            }
        }
    }
    close(fd);
    return ok;
}

/*
 * The app starts: the folder its code is in, held for as long as its process is there. False: nobody's just now -- a compile that is made in the folder itself (`in_place` below) and does not
 * give way in two seconds --, and the app runs without.
 */
static int g_code_lock = -1;
bool player_code_folder(const char *package, bool background, char *out, size_t cap)
{
    int waited = 0;
    if (!package[0]) return false;
    if (player_code_put(package)) player_log("code: what was compiled of it while it ran is in its place now");
    snprintf(out, cap, "%s/%s", AOT_FOLDER, package);
    g_code_lock = lock_on(out, false, background ? 0 : 100, &waited);
    if (g_code_lock >= 0 && waited) player_log("code: the library was at it: its compile gave way after %d ms", waited * AOT_WAIT_US / 1000);
    return g_code_lock >= 0;
}

/* A file's bytes as they stay for a while: the app may be writing them just now. NULL: there is none, or it does not hold still. */
static char *read_still(const char *path, size_t *n)
{
    char *was = NULL;
    size_t nwas = 0;
    int k;
    for (k = 0; k < 6; k++) {
        struct stat st;
        char *b = NULL;
        size_t got = 0;
        const int fd = open(path, O_RDONLY);
        if (fd < 0) break;
        if (fstat(fd, &st) == 0 && st.st_size >= 0 && st.st_size < 32 << 20 && (b = (char *)malloc((size_t)st.st_size + 1)) != NULL) {
            ssize_t r;
            while (got < (size_t)st.st_size && (r = read(fd, b + got, (size_t)st.st_size - got)) > 0) got += (size_t)r;
        }
        close(fd);
        if (b && was && got == nwas && !memcmp(b, was, got)) {
            free(was);
            *n = got;
            return b;
        }
        free(was);
        was = b;
        nwas = got;
        usleep(30000);
    }
    free(was);
    return NULL;
}

static bool written(const char *path, const char *bytes, size_t n)
{
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    bool ok;
    if (fd < 0) return false;
    ok = write(fd, bytes, n) == (ssize_t)n;
    if (!ok) ftruncate(fd, 0);
    close(fd);
    return ok;
}

/*
 * The code the app has, brought to where other is made of it: what of it holds still is taken, and what the verifier found (a compile after an update of Megler's takes a third of the time so,
 * docs/PORT-STATUS.md). The large files by a second name, not copied: a compile puts them aside, or away, and makes new ones in their place; what it writes into, its marks and its books,
 * is small, and copied. Not where a compile that was cut off had this very code before it and left what it had done: it is gone on with.
 */
#define LARGE (1 << 20)
static void code_brought(const char *here, const char *next)
{
    char from[700], to[700], mark[700], what[120], was[120];
    unsigned long long bytes = 0, times = 0;
    int pass, n = 0, fd;
    ssize_t r = 0;
    snprintf(from, sizeof(from), "%s/dalvik-cache/arm", here);
    snprintf(to, sizeof(to), "%s/dalvik-cache/arm", next);
    snprintf(mark, sizeof(mark), "%s/from", next);
    for (pass = 0; pass < 2; pass++) {
        struct dirent *e;
        DIR *d = opendir(from);
        while (d && (e = readdir(d)) != NULL) {
            char a[1000], b[1000], *all;
            struct stat st;
            size_t size;
            snprintf(a, sizeof(a), "%s/%s", from, e->d_name);
            if (e->d_name[0] == '.' || stat(a, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            if (!pass) {
                if (st.st_size >= LARGE) n++, bytes += (unsigned long long)st.st_size, times += (unsigned long long)st.st_mtime;
                continue;
            }
            snprintf(b, sizeof(b), "%s/%s", to, e->d_name);
            if (st.st_size >= LARGE) link(a, b);
            else if ((all = read_still(a, &size)) != NULL) {
                written(b, all, size);
                free(all);
            }
        }
        if (d) closedir(d);
        if (pass) break;
        snprintf(what, sizeof(what), "%d files, %llu bytes, %llx", n, bytes, times);
        if ((fd = open(mark, O_RDONLY)) >= 0) {
            r = read(fd, was, sizeof(was) - 1);
            close(fd);
        }
        was[r > 0 ? r : 0] = 0;
        if (!strcmp(was, what)) return;
        unlink(mark);
        if ((d = opendir(to)) != NULL) {
            while ((e = readdir(d)) != NULL) {
                char b[1000];
                snprintf(b, sizeof(b), "%s/%s", to, e->d_name);
                if (e->d_name[0] != '.') unlink(b);
            }
            closedir(d);
        }
        folder_made(to);
    }
    written(mark, what, strlen(what));
}

/* What the app noted of what it runs (mg_artvm.c, "....own" and its book), by which it is compiled: the newest, though the rest is a cut-off compile's. */
static void notes_brought(const char *here, const char *next)
{
    static const char *const ends[] = { ".own", ".used", ".ran", ".own.txt" };     /* (The book last: it says what the others are.) */
    char from[700], to[700];
    size_t k;
    snprintf(from, sizeof(from), "%s/dalvik-cache/arm", here);
    snprintf(to, sizeof(to), "%s/dalvik-cache/arm", next);
    for (k = 0; k < sizeof(ends) / sizeof(ends[0]); k++) {
        struct dirent *e;
        DIR *d = opendir(from);
        while (d && (e = readdir(d)) != NULL) {
            const size_t l = strlen(e->d_name), m = strlen(ends[k]);
            char a[1000], b[1000], *bytes;
            size_t n = 0;
            if (l <= m || strcmp(e->d_name + l - m, ends[k])) continue;
            snprintf(a, sizeof(a), "%s/%s", from, e->d_name);
            snprintf(b, sizeof(b), "%s/%s", to, e->d_name);
            if (!(bytes = read_still(a, &n))) continue;
            written(b, bytes, n);
            free(bytes);
        }
        if (d) closedir(d);
    }
}

/*
 * A compile begins: the folder it is to work in, its own from now on. `in_place`: the app's own, which it looks at more than it makes -- there is code, and this Megler's records are still to be
 * made -- or where the flash has no room for both. False: the app runs (in place), or it is being compiled already.
 */
bool player_code_next(const char *package, bool in_place, char *out, size_t cap)
{
    char here[600], ready[700];
    if (!package[0]) return false;
    snprintf(here, sizeof(here), "%s/%s", AOT_FOLDER, package);
    snprintf(out, cap, "%s%s", here, in_place ? "" : ".next");
    if ((g_code_lock = lock_on(out, true, 0, NULL)) < 0) return false;
    if (in_place) return true;
    snprintf(ready, sizeof(ready), "%s/ready", out);
    unlink(ready);
    code_brought(here, out);
    notes_brought(here, out);
    return true;
}

/* The compile's end, all well: its code put in its place, or to be put there as the app next starts. Which. */
bool player_code_made(const char *package)
{
    char ready[700];
    int fd;
    snprintf(ready, sizeof(ready), "%s/%s.next/ready", AOT_FOLDER, package);
    fd = open(ready, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (fd >= 0) close(fd);
    return player_code_put(package);
}

/* ------------------------------------------------------------------------------------------------ a compile's rest */

#ifndef MEMORY_LEFT_MB
static unsigned memory_left_mb(void)
{
    struct stat s;
    return stat("/proc", &s) == 0 ? (unsigned)(s.st_size >> 20) : 0;
}
#define MEMORY_LEFT_MB() memory_left_mb()
#endif

/* All threads of the process but the one that asks held where they are, by the kernel, or let go on. */
#ifndef THREADS_HELD
static bool threads_held(bool held) { return ThreadCtl(held ? _NTO_TCTL_THREADS_HOLD : _NTO_TCTL_THREADS_CONT, 0) != -1; }
#define THREADS_HELD(held) threads_held(held)
#endif

/*
 * Said to the next compile, which would count this one with those that ended their process: four of these, and an app was compiled no more. Google Play Store was not on the Leap after an
 * afternoon of apps closed all at once, its compile with them.
 */
void player_compile_suspended(const char *package, bool is)
{
    char mark[600];
    int fd;
    snprintf(mark, sizeof(mark), "%s/%s.suspended", AOT_FOLDER, package);
    if (!is) {
        unlink(mark);
        return;
    }
    fd = open(mark, O_WRONLY | O_CREAT, 0666);
    if (fd >= 0) close(fd);
}

static int g_rests, g_rested_ms;

/*
 * An app came in front of its user. The compile stands still until none is any more: true, it goes on. False: it is to end, for the phone is short of memory with both (BlackBerry 10 ends apps
 * under 150 MB), or `left` was set, or it is the app itself and its code is being changed where it is (`in_place`), or that took a quarter of an hour. While the threads are held whatever
 * they were at is held with them -- the lock of malloc, the log's --: nothing is called here but the system.
 */
bool player_compile_rests(const char *package, const char *beside, bool in_place, unsigned least_mb, volatile sig_atomic_t *left)
{
    char name[256];
    bool on = true;
    int ms = 0;
    if (!player_other_in_front(beside, name, sizeof(name))) return true;
    if (*left || MEMORY_LEFT_MB() < least_mb || (in_place && !strcmp(name, package))) return false;
    /* (It may be ended as it stands: with the library, by the phone, or by a signal that the kernel gives a thread which is held.) */
    player_compile_suspended(package, true);
    if (!THREADS_HELD(true)) return false;
    while (player_other_in_front(beside, name, sizeof(name))) {
        if (*left || MEMORY_LEFT_MB() < least_mb || (in_place && !strcmp(name, package)) || g_rested_ms + ms > 900000) {
            on = false;
            break;
        }
        usleep(200000);
        ms += 200;
    }
    THREADS_HELD(false);
    if (on) player_compile_suspended(package, false);
    g_rests++;
    g_rested_ms += ms;
    return on;
}

/* For the compile's last word: how often it stood still, and for how long. */
int player_compile_rested(int *seconds)
{
    *seconds = g_rested_ms / 1000;
    return g_rests;
}
