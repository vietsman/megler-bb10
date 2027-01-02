/*
 * Megler on BlackBerry 10: the player -- one Android app in a Screen window, run as its own process.
 *
 *   megler-player <apk> [--splits <dir>] [--data <dir> | --data-home] [--storage <dir>] [--root <android root>] [--apps <dir>]
 *                 [--density <dpi>]
 *
 * Installed as an app of its own (tools/bb10-install-apk.sh), the app's private files are its sandbox's (--data-home:
 * $HOME, the sandbox's data folder) and the shared storage the one every Megler app shares (--storage, under
 * /accounts/1000/shared, the access_shared permission's).
 *
 * What the core asks of a shell (core/include/megler.h), done with what BB10 has:
 *
 *   - The screen. The core was made for ANGLE on Windows: it asks EGL for a Direct3D device and the shell for a texture on
 *     it, and makes the app's window surface of that texture with eglCreatePbufferFromClientBuffer (EGL_D3D_TEXTURE_ANGLE).
 *     BB10's EGL and OpenGL ES 2 are the phone's own (Adreno 225), and of Android's float ABI (softfp): the core is given
 *     them as they are (egl.c), but for those three calls -- a device that is a token, and the "texture" this player's
 *     Screen window, of which egl.c makes a real window surface. A frame is shown by eglSwapBuffers when the core says it
 *     is done (present). As on iOS, where the same is done over EAGL.
 *   - A Java app's picture comes as pixels (present_pixels): the window is then one of Screen's own buffers, written and
 *     posted (window.c). One window, one way: whichever the app asks for first.
 *   - Touch: Screen's multi-touch events, in the window's pixels, which are the surface's.
 *   - Sound: QSA (audio.c).
 *   - Java views' drawing: gfx.c (megler_gfx_host).
 *
 * `megler-player --tool <name> ...` runs one of the tools of tool.c instead (the library app's and the test kit's).
 *
 * For unattended runs over SSH (tools/bb10-play.sh): <data>/flags/shot makes the next frame a BMP in <data>/shots, and
 * <data>/flags/tap holds "x y" lines, each a tap made and the file removed ("swipe ...", "back" and "stacks" lines too).
 */
#include "player.h"
#include "pushbridge.h"
#include "ended.h"
#include "mg_core.h"
#include "run/mg_run.h"
#include "host/mg_heap_qnx.h"
#include "host/mg_host.h"
#include "ndk/mg_egl.h"

#include <sys/mman.h>
#include <dlfcn.h>
#include <ucontext.h>
#include <bps/bps.h>
#include <bps/navigator.h>
#include <bps/navigator_invoke.h>
#include <bps/screen.h>
#include <bps/virtualkeyboard.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <process.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <spawn.h>
#include <sys/procmgr.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SHARED_FLAGS "/accounts/1000/shared/misc/megler/flags"

player g_player;

static FILE *g_log_file;
static struct timespec g_t0;

/* Milliseconds since the player started, for the log file's lines. */
static long since_start(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)((t.tv_sec - g_t0.tv_sec) * 1000 + (t.tv_nsec - g_t0.tv_nsec) / 1000000);
}

/*
 * The log file is written by a thread of its own, every 200 ms, what was said meanwhile in one write: each line written
 * and flushed at once into the shared folder cost Play Store's main thread a quarter of its first minute on the Leap, in
 * the writes and waiting for the core's log lock behind other threads' (megler/Native.log 18 to 27%, the log's lock 10 to
 * 38%). An error's line (a fault's report) and the app's end write what is waiting at once.
 */
/*
 * And the file is written with the lines' lock let go: the writer takes what waits by trading its buffer for the empty one,
 * and writes it with only the file's lock held. Written under the lines' lock, a write into the shared folder that took
 * the flash most of a second (it does) held every thread that logs as long: an AudioTrack's feeding thread, stopped in
 * Log.i for 0.9 s, let its quarter second of sound run out, and the tone broke off.
 */
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;      /* the lines waiting: g_log_buf, g_log_n */
static pthread_mutex_t g_log_file_lock = PTHREAD_MUTEX_INITIALIZER; /* the file and g_log_spare; taken before the other */
static char *g_log_buf, *g_log_spare;
static size_t g_log_n, g_log_cap;
static bool g_log_thread;

/* What waits, into the file: written holding the file's lock alone. */
static void log_write(void)
{
    char *full;
    size_t n;
    pthread_mutex_lock(&g_log_file_lock);
    pthread_mutex_lock(&g_log_lock);
    if (!g_log_spare && g_log_cap) g_log_spare = (char *)malloc(g_log_cap);
    if (g_log_spare) {
        full = g_log_buf;
        n = g_log_n;
        g_log_buf = g_log_spare;
        g_log_spare = full;
        g_log_n = 0;
        pthread_mutex_unlock(&g_log_lock);
        if (g_log_file && n) {
            fwrite(full, 1, n, g_log_file);
            fflush(g_log_file);
        }
    } else {
        /* (No second buffer: written as before, under both.) */
        if (g_log_file && g_log_n) {
            fwrite(g_log_buf, 1, g_log_n, g_log_file);
            fflush(g_log_file);
        }
        g_log_n = 0;
        pthread_mutex_unlock(&g_log_lock);
    }
    pthread_mutex_unlock(&g_log_file_lock);
}

void player_log_flush(void)
{
    log_write();
}

void player_once(player_once_t *o, void (*fn)(void))
{
    if (o->done) return;
    pthread_mutex_lock(&o->lock);
    if (!o->done) {
        fn();
        __sync_synchronize();
        o->done = 1;
    }
    pthread_mutex_unlock(&o->lock);
}

static void *log_main(void *arg)
{
    (void)arg;
    for (;;) {
        usleep(200000);
        player_log_flush();
    }
    return NULL;
}

/* A line into the log: kept for the writer (written at once without one, or when it is an error's, or there is no room). */
static void log_put(const char *head, const char *line, bool now)
{
    size_t h = strlen(head), n = strlen(line), need = h + n + 1;
    pthread_mutex_lock(&g_log_lock);
    if (!g_log_buf) {
        g_log_cap = 256 << 10;
        g_log_buf = (char *)malloc(g_log_cap);
        if (!g_log_buf) g_log_cap = 0;
    }
    if (need > g_log_cap) {
        /* (A line longer than the buffer: what waits, then the line, both written at once.) */
        pthread_mutex_unlock(&g_log_lock);
        log_write();
        pthread_mutex_lock(&g_log_file_lock);
        if (g_log_file) {
            fputs(head, g_log_file);
            fputs(line, g_log_file);
            fputc('\n', g_log_file);
            fflush(g_log_file);
        }
        pthread_mutex_unlock(&g_log_file_lock);
        return;
    }
    while (g_log_n + need > g_log_cap) {
        /* (Full: written now by this thread, the lines' lock let go meanwhile.) */
        pthread_mutex_unlock(&g_log_lock);
        log_write();
        pthread_mutex_lock(&g_log_lock);
    }
    memcpy(g_log_buf + g_log_n, head, h);
    memcpy(g_log_buf + g_log_n + h, line, n);
    g_log_n += h + n;
    if (!n || line[n - 1] != '\n') g_log_buf[g_log_n++] = '\n';
    pthread_mutex_unlock(&g_log_lock);
    if (now || !g_log_thread) log_write();
}

void player_log(const char *fmt, ...)
{
    char line[1024], head[40];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (!g_log_thread) {
        fprintf(stdout, "player: %s\n", line);
        fflush(stdout);
    }
    snprintf(head, sizeof(head), "%6ld player: ", since_start());
    log_put(head, line, false);
}

/*
 * (The core writes its lines to standard error itself: here to the log file, with the time since the start.) An error's line
 * is a fault's report, after which there may be no more -- but not an error that the app says itself, by Log.e ("E/<tag>: "):
 * Facebook, YouTube and Threads say hundreds, on their main threads, and each stood there until the flash had taken the file: 5
 * and 3 seconds in Facebook, 8.5 in Threads (a BlackBerry Passport's log, 2026-12-28). If one of them ends the app, a line of
 * the core's follows.
 */
static void MEGLER_CB core_log(int level, const char *line, void *user)
{
    char head[24];
    (void)user;
    snprintf(head, sizeof(head), "%6ld ", since_start());
    log_put(head, line, level >= MEGLER_LOG_ERROR && strncmp(line, "E/", 2) != 0);
}

/*
 * From here on the log is the file's alone, written by its thread: the core's own copy of each line to standard error (an
 * unbuffered write or two a line, under its log lock) goes nowhere, kept in a buffer -- an app the navigator starts has
 * no one reading it, and the file has every line.
 */
static void log_quietly(void)
{
    pthread_t t;
    int null = open("/dev/null", O_WRONLY);
    if (null >= 0) {
        dup2(null, 2);
        close(null);
        setvbuf(stderr, NULL, _IOFBF, 64 << 10);
    }
    if (pthread_create(&t, NULL, log_main, NULL) == 0) {
        pthread_detach(t);
        g_log_thread = true;
    }
}

/*
 * The process ends itself -- abort(), of the C library's when its heap or a lock of its is broken, of a library's assertion --: the log's last lines are still its
 * writer's to write, and nothing says why it went. Here they are written at once, and what is known of it: the thread and where on its stack calls were made from.
 */
static void on_abort(int sig, siginfo_t *info, void *context)
{
    const ucontext_t *uc = (const ucontext_t *)context;
    mg_heap_state heap;
    mg_addr from[24];
    char line[700], name[32] = "";
    int n, i;
    (void)info;
    signal(sig, SIG_DFL);
    pthread_getname_np(pthread_self(), name, sizeof(name));
    n = snprintf(line, sizeof(line), "the process ends itself (abort) on thread %d %s, at %08x from %08x; the player's own calls above it:", (int)pthread_self(), name,
                 (unsigned)uc->uc_mcontext.cpu.gpr[ARM_REG_PC], (unsigned)uc->uc_mcontext.cpu.gpr[ARM_REG_LR]);
    mg_host_called_from((mg_addr)uc->uc_mcontext.cpu.gpr[ARM_REG_SP], from, 24);
    for (i = 0; i < 24 && from[i] && n < (int)sizeof(line) - 12; i++) n += snprintf(line + n, sizeof(line) - (size_t)n, " %x", (unsigned)from[i]);
    player_log("%s", line);
    /* (And the libraries': what of the stack is an address behind a call in one, by its name.) */
    {
        const uintptr_t *sp = (const uintptr_t *)(uintptr_t)uc->uc_mcontext.cpu.gpr[ARM_REG_SP];
        n = 0;
        line[0] = 0;
        for (i = 0; i < 1000 && n < (int)sizeof(line) - 90; i++) {
            Dl_info of;
            uintptr_t w;
            if (((uintptr_t)(sp + i) & 4095) == 0 && msync((void *)(sp + i), 4096, MS_ASYNC) != 0) break;
            w = sp[i];
            if (w < 0x10000 || !dladdr((void *)w, &of) || !of.dli_fbase || !of.dli_sname || (uintptr_t)of.dli_saddr == w) continue;
            n += snprintf(line + n, sizeof(line) - (size_t)n, " %s(%.32s+%x)", strrchr(of.dli_fname, '/') ? strrchr(of.dli_fname, '/') + 1 : of.dli_fname, of.dli_sname,
                          (unsigned)(w - (uintptr_t)of.dli_saddr));
        }
        player_log("(on its stack:%s)", line);
    }
    mg_heap_counts(&heap);
    player_log("(the heap: %u blocks given on to the C library's free, the last %p from %p; %u freed twice, %u none)", (unsigned)heap.foreign, heap.foreign_p, heap.foreign_from,
               (unsigned)heap.twice, (unsigned)heap.wild);
    log_write();
    raise(sig);
}

/*
 * The app's process ended with activities still to come (megler_restart_asked: ProcessPhoenix's way of restarting an app, a language or a theme changed): Android starts it anew for them, and the core has its intents
 * for the next start. BlackBerry 10 starts an app for its user alone, and ends what it leaves behind: so Megler's library is asked to open it (keyboard.c, player_start_again). Until 0.1.0.53 this process became a new
 * one of itself, execv, which was ended a second after.
 */
static bool g_background;
static pthread_t g_main_loop;                     /* main's */
static char g_front_name[256];                    /* the app's package */
static volatile int g_push_foreground;            /* the app's window is in front, for the pnsagent bridge */
static char g_bridge_package[256];
pthread_t player_main_loop(void) { return g_main_loop; }

static void start_again(void)
{
    if (!megler_restart_asked() || !g_front_name[0]) return;
    player_log("the app is to be started again, for the activities its process ended with");
    player_start_again(g_front_name);
    player_log_flush();
}

/* What the app's next run is to know of this one's end (ended.h): not of a run out of sight for another app's request, which has no page, nor of one that compiles. */
static bool g_ended_noted;

static long up_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)t.tv_sec;
}

static void ended_is(int what)
{
    if (g_ended_noted) ended_note(g_player.data_dir, what, up_s(), (long long)time(NULL));
}

static void MEGLER_CB on_exit_app(void *user, int status, const char *reason)
{
    (void)user;
    player_log("the app ended (status %d%s%s)", status, reason ? ": " : "", reason ? reason : "");
    player_log_flush();
    if (!pthread_equal(pthread_self(), g_main_loop)) player_installs_settle();
    player_omx_end();
    player_log_flush();
    ended_is(ENDED_NO_NOTE);
    if (!g_background) start_again();
    mg_files_settle();
    player_omx_leave();
    _exit(status < 0 ? 1 : status & 0xff);
}

/*
 * SIGTERM (slay's): the process ends of it as it would, but the phone's video decoders are given back first, which nobody does for a process that is gone (omx.c).
 *
 * A thread waits for the signal by its name, above every thread of the app's, and all the others hold it back: the kernel gives it to the first thread that lets
 * it in and is ready to run, before one that waits for it, and there the handler runs as that thread does. Where two threads of a higher priority had both
 * processors -- a player's that posted messages without end, TikTok Lite's, the Leap, 2026-12-27 -- it never did, and the app could not be ended
 * (probe/termwho.c: not in 4 s, and 6 ms so). A copy of the process (fork) has not the thread that waits: it lets the signal in again, and just ends.
 */
#define TERM_PRIORITY 30
static void term_let(bool in)
{
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    pthread_sigmask(in ? SIG_UNBLOCK : SIG_BLOCK, &set, NULL);
}

static void term_in_copy(void) { term_let(true); }

/*
 * This thread, which takes what the phone says -- a finger, the window's state, the keyboard --, and those the phone's libraries make for it stand above every
 * thread of the app's (13 at most, core/src/host/mg_host_posix.c): they have next to nothing to do, and that at once. At the process's own priority they stood
 * below whatever of the app has a budget: with the processors full, TikTok Lite's first minute, three swipes waited twenty seconds and came all together (the
 * Leap, 2026-12-27). Not for what the start does here between the two, and not for a thread that is made in the loop to work (player_thread_works).
 */
#define PHONE_PRIORITY 16
static int g_prio_was = 10;
static void phone_first(bool on)
{
    struct sched_param prio;
    int policy;
    if (on && pthread_getschedparam(pthread_self(), &policy, &prio) == 0 && prio.sched_priority < PHONE_PRIORITY) g_prio_was = prio.sched_priority;
    memset(&prio, 0, sizeof(prio));
    prio.sched_priority = on ? PHONE_PRIORITY : g_prio_was;
    pthread_setschedparam(pthread_self(), SCHED_RR, &prio);
}

void player_thread_works(void) { phone_first(false); }

/*
 * And again after each event. On QNX a thread that has taken a message or a pulse goes on at the priority it was sent at: an event pushed by a thread of the app's (player_wake) left the loop at
 * 10, below all of them, for its whole turn and those after it, until a finger's event came, sent at 16. With TikTok Lite's video running a turn took seconds, each finger waited for its end, and a
 * tap was a long press, which opened a panel over the video that took every touch from then on (the Leap, 2026-12-29).
 */
static void phone_still_first(void)
{
    struct sched_param prio;
    int policy;
    if (pthread_getschedparam(pthread_self(), &policy, &prio) == 0 && prio.sched_priority < PHONE_PRIORITY) phone_first(true);
}

static void *term_main(void *arg)
{
    struct sched_param prio;
    sigset_t set;
    int sig;
    (void)arg;
    memset(&prio, 0, sizeof(prio));
    prio.sched_priority = TERM_PRIORITY;
    pthread_setschedparam(pthread_self(), SCHED_RR, &prio);
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    while (sigwait(&set, &sig) != 0) { }
    player_log("asked to end (SIGTERM)");
    player_omx_end();
    player_log_flush();
    mg_files_settle();
    player_omx_leave();
    _exit(128 + SIGTERM);
}

/* (main holds the signal back at its start: every thread made since does.) */
static void term_begin(void)
{
    pthread_t t;
    if (pthread_create(&t, NULL, term_main, NULL) != 0) {
        term_let(true);
        return;
    }
    pthread_detach(t);
    pthread_atfork(NULL, NULL, term_in_copy);
}

static void mkdirs(const char *path)
{
    char p[1024];
    size_t i;
    snprintf(p, sizeof(p), "%s", path);
    for (i = 1; p[i]; i++)
        if (p[i] == '/') {
            p[i] = 0;
            mkdir(p, 0755);
            p[i] = '/';
        }
    mkdir(p, 0755);
}

/*
 * The APK's report (megler_apk_report), kept in the data folder for as long as the APK is the same file (its size and its
 * time): the report reads every DEX file of the APK -- AIDA64's 18 MB took 0.55 to 1.1 s on the Leap at every start --
 * and the player wants only what kind of app it is. A malloc'd string, or NULL.
 *
 * At an app's first start it is the library's, which made it as it took the app in (megler-lib.sh, library/<package>.json beside the APK's folder): Reddit's code was read for 0.7 s, YouTube's for 1.5,
 * Play Store's for 1.5 to 4, before anything of them ran.
 */
static char *report_of_library(const char *apk, const struct stat *st)
{
    static const char folder[] = "/apks/";
    const char *slash = strrchr(apk, '/');
    const size_t n = strlen(apk);
    char path[1100], *text = NULL;
    struct stat own;
    FILE *f;
    if (!slash || n < 5 || strcmp(apk + n - 4, ".apk") || slash + 1 - apk < (int)sizeof(folder) - 1 || strncmp(slash + 1 - (sizeof(folder) - 1), folder, sizeof(folder) - 1)) return NULL;
    snprintf(path, sizeof(path), "%.*s/library/%.*s.json", (int)(slash + 1 - (sizeof(folder) - 1) - apk), apk, (int)(n - 4 - (size_t)(slash + 1 - apk)), slash + 1);
    /* (No older than the APK: another version's.) */
    if (stat(path, &own) != 0 || own.st_size < 20 || own.st_size > 256 * 1024 || own.st_mtime < st->st_mtime) return NULL;
    f = fopen(path, "rb");
    if (!f) return NULL;
    text = (char *)malloc((size_t)own.st_size + 1);
    if (text) {
        size_t got = fread(text, 1, (size_t)own.st_size, f);
        while (got && (text[got - 1] == '\n' || text[got - 1] == '\r')) got--;
        text[got] = 0;
        if (strncmp(text, "{\"ok\":true,", 11) || text[got - 1] != '}') {
            free(text);
            text = NULL;
        }
    }
    fclose(f);
    if (text) player_log("%s: the library's report (%u bytes)", apk, (unsigned)strlen(text));
    return text;
}

/*
 * And that of the app with its splits: an app's first activity may be declared in one of them alone, as Chrome's, Brave's and Edge's are in the split "chrome". By the base alone those were no Java apps,
 * were given no Android root, and closed a tenth of a second after their start (a Passport's logs of 0.1.0.84; "Chrome closes at once" of issues 9 and 10). A report kept from before, of the base alone, is
 * right where it says Java.
 */
static char *apk_report_kept(const char *apk, const char *splits)
{
    char path[1100], head[1400], alone[1300], *report = NULL;
    struct stat st, more;
    FILE *f;
    if (stat(apk, &st) != 0) return NULL;
    if (!splits || !splits[0] || stat(splits, &more) != 0 || !S_ISDIR(more.st_mode)) splits = NULL;
    snprintf(alone, sizeof(alone), "%lld %lld %s\n", (long long)st.st_size, (long long)st.st_mtime, apk);
    snprintf(head, sizeof(head), "%s", alone);
    if (splits) snprintf(head, sizeof(head), "%lld %lld %lld %s\n", (long long)st.st_size, (long long)st.st_mtime, (long long)more.st_mtime, apk);
    snprintf(path, sizeof(path), "%s/apk-report.json", g_player.data_dir);
    f = fopen(path, "rb");
    if (f) {
        static char kept[64 * 1024];
        size_t n = fread(kept, 1, sizeof(kept) - 1, f);
        fclose(f);
        kept[n] = 0;
        if (!strncmp(kept, head, strlen(head))) report = strdup(kept + strlen(head));
        else if (splits && !strncmp(kept, alone, strlen(alone)) && strstr(kept, "\"engine\":\"java\"")) report = strdup(kept + strlen(alone));
        if (report) {
            player_log("%s: the report kept from before (%u bytes)", apk, (unsigned)strlen(report));
            return report;
        }
    }
    report = report_of_library(apk, &st);
    if (!report) {
        char *made;
        player_log("start: reading the APK");
        made = splits ? megler_apk_report_splits(apk, splits) : megler_apk_report(apk);
        if (!made) return NULL;
        player_log("%s: %s", apk, made);
        report = strdup(made);
        megler_free(made);
    }
    f = fopen(path, "wb");
    if (f) {
        fputs(head, f);
        fputs(report, f);
        fclose(f);
    }
    return report;
}

/* ------------------------------------------------------------------------------------------------------------ touch */

/*
 * A touch where the window's buffer is the surface's size: SCREEN_PROPERTY_SOURCE_POSITION is already in the buffer's
 * pixels -- the surface's -- when Render Size makes it smaller than the screen and the compositor scales it (on the Leap at
 * 960: a tap at the screen's 360,272 came as 270,204, and scaled again it missed its button). So the source position is
 * the surface's own, as it is.
 */
static int g_touches_said;

/*
 * Whether a touch at the app's window is of the phone's keys, not of its screen: such a one would be a tap on the app as its user types. (Written by the NDK's word, by which a keyboard's touches might come
 * so; those of a Passport's keys are asked for apart and have no window: keys.c.)
 */
static bool of_keys(screen_event_t ev)
{
    static screen_device_t known[4];
    static bool keys[4];
    static int n;
    screen_device_t device = NULL;
    int i, type = 0;
    if (screen_get_event_property_pv(ev, SCREEN_PROPERTY_DEVICE, (void **)&device) != 0 || !device) return false;
    for (i = 0; i < n; i++) if (known[i] == device) return keys[i];
    if (screen_get_device_property_iv(device, SCREEN_PROPERTY_TYPE, &type) != 0) type = 0;
    i = n < 4 ? n++ : 3;
    known[i] = device;
    keys[i] = type == SCREEN_EVENT_KEYBOARD;
    if (keys[i]) player_log("touch: the keyboard feels fingers too: they are not the app's");
    return keys[i];
}

static void touch_event(screen_event_t ev, int type)
{
    int id = 0, pos[2] = { 0, 0 }, at[2] = { 0, 0 }, phase;
    if (player_keys_touch(ev, type) || of_keys(ev)) return;
    screen_get_event_property_iv(ev, SCREEN_PROPERTY_TOUCH_ID, &id);
    screen_get_event_property_iv(ev, SCREEN_PROPERTY_SOURCE_POSITION, pos);
    screen_get_event_property_iv(ev, SCREEN_PROPERTY_POSITION, at);
    phase = type == SCREEN_EVENT_MTOUCH_TOUCH ? 0 : type == SCREEN_EVENT_MTOUCH_MOVE ? 1 : 2;
    if (phase == 0 && g_touches_said < 3 && (g_player.surface_w != g_player.screen_w || g_touches_said == 0)) {
        g_touches_said++;
        player_log("touch: at %d,%d of the window, %d,%d of its source (the surface %dx%d, the screen %dx%d)", at[0], at[1], pos[0], pos[1],
                   g_player.surface_w, g_player.surface_h, g_player.screen_w, g_player.screen_h);
    }
    player_keys_screen(phase, id);
    megler_touch(phase, id, (float)pos[0], (float)pos[1]);
}

/*
 * What the C heap asked of the system, every 10 s while the flag heap-stats is in Megler's shared folder: its blocks, the
 * arenas and big blocks it took and gave back -- a call of the kernel each, and the pages zeroed (mg_host_posix.c,
 * heap_settings) -- and what it has.
 */
static void heap_said(void)
{
    static int on = -1;
    static long at;
    static struct malloc_stats was;
    struct malloc_stats is;
    const long now = since_start();
    if (on < 0) on = access(SHARED_FLAGS "/heap-stats", F_OK) == 0;
    if (!on || now - at < 10000) return;
    mallopt(MALLOC_STATS, (int)(intptr_t)&is);
    if (at)
        player_log("heap: %.1f s: %u blocks taken, %u given back; of the system %u taken, %u given back; %u MB of it, %u MB free", (double)(now - at) / 1000,
                   is.m_allocs - was.m_allocs, is.m_frees - was.m_frees, is.m_coreallocs - was.m_coreallocs, is.m_corefrees - was.m_corefrees,
                   is.m_heapsize >> 20, (is.m_freemem + is.m_small_freemem) >> 20);
    was = is;
    at = now;
}

/*
 * Taps asked for in <data>/flags/tap ("x y" a line, in the surface's pixels), each down and up 80 ms apart; "type <text>" puts a text in the field that has the focus, as the phone's
 * keyboard does, "key <code>" presses one of Android's keys, and "keys <x1> <y1> <x2> <y2> <ms>" draws a finger over the phone's keys (keys.c), in the screen's pixels.
 */
static void flag_taps(void)
{
    char path[1100], line[512];
    FILE *f;
    snprintf(path, sizeof(path), "%s/flags/tap", g_player.data_dir);
    f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        float x, y;
        if (sscanf(line, "%f %f", &x, &y) != 2) {
            float x1, y1, x2, y2;
            int ms, steps, k;
            if (sscanf(line, "swipe %f %f %f %f %d", &x1, &y1, &x2, &y2, &ms) == 5) {
                /* A finger drawn from one point to another in `ms`, a move every 16 ms. */
                steps = ms / 16 < 2 ? 2 : ms / 16;
                player_log("flag: swipe %.0f,%.0f to %.0f,%.0f in %d ms", x1, y1, x2, y2, ms);
                megler_touch(0, 9, x1, y1);
                for (k = 1; k <= steps; k++) {
                    usleep(16000);
                    megler_touch(k == steps ? 2 : 1, 9, x1 + (x2 - x1) * k / steps, y1 + (y2 - y1) * k / steps);
                }
                usleep(300000);
                continue;
            }
            if (sscanf(line, "keys %f %f %f %f %d", &x1, &y1, &x2, &y2, &ms) == 5) {
                player_log("flag: a finger over the keys, %.0f,%.0f further in %d ms", x2 - x1, y2 - y1, ms);
                player_keys_try(x1, y1, x2, y2, ms);
                usleep(300000);
                continue;
            }
            if (!strncmp(line, "back", 4)) {
                player_log("flag: back");
                if (megler_back(500, 3000) == MEGLER_BACK_LEAVE) player_put_away();
            }
            if (!strncmp(line, "type ", 5)) {
                line[strcspn(line, "\r\n")] = 0;
                player_log("flag: type %d bytes", (int)strlen(line + 5));
                megler_text_commit(line + 5);
                usleep(200000);
            }
            if (!strncmp(line, "key ", 4)) {
                player_log("flag: the key %d", atoi(line + 4));
                megler_key(atoi(line + 4), true);
                usleep(60000);
                megler_key(atoi(line + 4), false);
                usleep(200000);
            }
            /* (A line "stacks": every Java thread's stack said in the log now.) */
            if (!strncmp(line, "stacks", 6)) {
                player_log("flag: stacks");
                megler_say_stacks();
            }
            continue;
        }
        player_log("flag: tap at %.0f,%.0f", x, y);
        megler_touch(0, 9, x, y);
        usleep(80000);
        megler_touch(2, 9, x, y);
        usleep(200000);
    }
    fclose(f);
    unlink(path);
}

/*
 * Those flags, the flag turn's and the flag shot's are looked for by a thread of their own, with one question in half a second: the loop that takes the fingers' events asks no file system,
 * whose answers wait behind whatever the app writes, up to 0.3 s as TikTok Lite begins. (A folder's time is in whole seconds: for three after a change it is taken for changed.)
 */
static volatile int g_flags_there;

static bool bridge_message_staged(void *user, const player_push_message *message)
{
    (void)user;
    if (!player_push_stage_message(message)) {
        player_log("messages: a message for %s from pnsagent could not be staged", message->package);
        return false;
    }
    return true;
}

static void *flags_main(void *unused)
{
    char path[1100];
    struct stat st;
    time_t was = 0;
    (void)unused;
    player_thread_works();
    snprintf(path, sizeof(path), "%s/flags", g_player.data_dir);
    for (;;) {
        int staged;
        if (stat(path, &st) == 0 && (st.st_mtime != was || time(NULL) - st.st_mtime < 3)) {
            was = st.st_mtime;
            g_flags_there = 1;
            player_wake();
        }
        player_push_look();
        if (g_push_foreground && !g_background && g_bridge_package[0] && megler_running()) {
            staged = player_push_drain(g_bridge_package, "foreground", bridge_message_staged, NULL);
            if (staged > 0) {
                player_log("messages: %d from pnsagent staged for the app", staged);
                megler_start_activity(MEGLER_PUSH_REQUEST);
            }
        }
        usleep(500000);
    }
    return NULL;
}

static void flags_begin(void)
{
    pthread_attr_t a;
    pthread_t t;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 32 * 1024);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, flags_main, NULL) != 0) player_log("no thread for the flags: they are not looked for");
    pthread_attr_destroy(&a);
}

/* The value of a string key in the APK's report ("package"), in out; empty when it has none. */
static void report_string(const char *report, const char *key, char *out, size_t cap)
{
    char pat[64];
    const char *p, *e;
    out[0] = 0;
    if (!report) return;
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    p = strstr(report, pat);
    if (!p) return;
    p += strlen(pat);
    e = strchr(p, '"');
    if (!e || (size_t)(e - p) >= cap) return;
    memcpy(out, p, (size_t)(e - p));
    out[e - p] = 0;
}

static int report_int(const char *report, const char *key, int fallback)
{
    char pat[64];
    const char *p;
    if (!report) return fallback;
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    p = strstr(report, pat);
    if (!p) return fallback;
    p += strlen(pat);
    return atoi(p);
}

/*
 * The log moved to Megler's shared folder, logs/<package>.log, once the package is known: an app's own data folder is its
 * sandbox's, which neither the library app nor a root shell over SSH sees, and its log is what a report needs. What was
 * written before goes along; the previous run's is kept as <package>.prev.log.
 */
static void log_to_shared(const char *package)
{
    static bool there;
    char path[1100], prev[1100], own[1100];
    FILE *f, *old;
    if (!package[0] || there) return;
    mkdirs("/accounts/1000/shared/misc/megler/logs");
    snprintf(path, sizeof(path), "/accounts/1000/shared/misc/megler/logs/%s.log", package);
    snprintf(prev, sizeof(prev), "/accounts/1000/shared/misc/megler/logs/%s.prev.log", package);
    rename(path, prev);
    f = fopen(path, "w");
    if (!f) return;
    snprintf(own, sizeof(own), "%s/player.log", g_player.data_dir);
    log_write();
    pthread_mutex_lock(&g_log_file_lock);
    old = fopen(own, "r");
    if (old) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), old)) > 0) fwrite(buf, 1, n, f);
        fclose(old);
    }
    if (g_log_file) fclose(g_log_file);
    g_log_file = f;
    pthread_mutex_unlock(&g_log_file_lock);
    there = true;
    player_log("log: %s", path);
}

/*
 * And from the first line on where the APK is one of the library's, apks/<package>.apk: an app that ends before its report is read has left no log at all so far. A user's Passport had Discord "crash" as it
 * was opened, and in the logs they sent there was none of it, only that the library, the Play Store and a compile were ended in the same seconds: the machine's memory at the start is in the first line now.
 */
static void log_from_start(const char *apk)
{
    static const char apks[] = "/accounts/1000/shared/misc/megler/apks/";
    struct stat proc, app;
    char package[256], version[40] = "";
    FILE *f;
    size_t n;
    if (strncmp(apk, apks, sizeof(apks) - 1) != 0) return;
    snprintf(package, sizeof(package), "%s", apk + sizeof(apks) - 1);
    n = strlen(package);
    if (n < 5 || strcmp(package + n - 4, ".apk") || strchr(package, '/')) return;
    package[n - 4] = 0;
    log_to_shared(package);
    /* (Megler's number as its library tells it: Library.cpp.) */
    if ((f = fopen("/accounts/1000/shared/misc/megler/library/version", "r")) != NULL) {
        if (!fgets(version, sizeof(version), f)) version[0] = 0;
        fclose(f);
    }
    player_log("Megler %s, %s: %d MB of the phone's memory free at the start (it has %d MB), the APK %d MB", version[0] ? version : "?", package, stat("/proc", &proc) == 0 ? (int)(proc.st_size >> 20) : -1,
               (int)(mg_mem_physical() >> 20), stat(apk, &app) == 0 ? (int)(app.st_size >> 20) : -1);
    log_write();
}

/* --------------------------------------------------------------------------------------------------------------- run */

/*
 * Where the window is, told to the app as Android does: in front and the screen on = resumed and focused; a thumbnail (an
 * Active Frame) = paused; out of sight, or the screen off and locked = stopped (Android's activities stop as the screen
 * goes off). A music app's sound goes on through all of them.
 */
static int g_win_state = NAVIGATOR_WINDOW_FULLSCREEN, g_locked, g_settled;

/*
 * Started out of sight for another app's request (megler_system_host.background_app, the asking side in cards.c): as
 * Android starts the Play Store's process for the licensing service an app binds, with no activity. The asking app's player
 * invokes this app's card target, megler.<package>.background (tool.c's BAR), with the request as the invocation's data: BB10
 * starts this app's own BAR, in its own sandbox -- its accounts and its databases -- as a child card of the asking app. The
 * card asks the navigator to hold its window until it says it is ready, and never says so; it posts no window, has no
 * starting picture and is never focused; the request goes to megler_start_activity behind MEGLER_BACKGROUND_PREFIX before
 * the app runs (megler.AppRunner starts no activity for it). The asking app closes the card when it lets the request go
 * (NAVIGATOR_CARD_CLOSED here): the app's files and databases settled, it ends. Ten minutes at most.
 */
static bool g_background;
static long g_background_at;

/*
 * One request is the player's own: "megler.Storage" (megler.StorageUse in the framework: Android's Settings' Clear cache and
 * Clear data, and its figures of an app that never measured itself). An app's private files are its sandbox's to touch
 * alone, so its own BAR does it (megler_settle_storage) and none of the app's code runs. In a card of its own it is all the
 * card does; in the process of an app that runs, a thread does it. Of an app that runs in another process the cache goes from
 * under it, as Android's does; where its data is to go, that process ends first, as Android stops one: each player holds a
 * lock on its data folder, which says whose it is.
 */
#define STORAGE_REQUEST "megler.Storage"
static volatile int g_storage_asked;
static char g_storage_package[256], g_storage_apk[1100];
static int g_data_lock = -1;

/* And the same for megler-push, which is let into no app's folder: push/running/<package> in the shared one says that the app runs (app/bb10-push/push.c, runs). */
static void running_lock(void)
{
    static int fd = -1;
    char p[400];
    struct flock l;
    if (fd >= 0 || !g_storage_package[0]) return;
    mkdirs("/accounts/1000/shared/misc/megler/push/running");
    snprintf(p, sizeof(p), "/accounts/1000/shared/misc/megler/push/running/%s", g_storage_package);
    fd = open(p, O_RDWR | O_CREAT, 0666);
    if (fd < 0) return;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETLK, &l) == 0) return;
    close(fd);
    fd = -1;
}

static void data_lock(void)
{
    char p[1100];
    struct flock l;
    snprintf(p, sizeof(p), "%s/player.lock", g_player.data_dir);
    if (g_data_lock < 0) g_data_lock = open(p, O_RDWR | O_CREAT, 0644);
    if (g_data_lock < 0) return;
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    if (fcntl(g_data_lock, F_SETLK, &l) == 0) running_lock();
}

/* megler-push asked for, which the phone has ended (pushed.c, player_push_look). */
static void push_ask(void)
{
    navigator_invoke_invocation_t *inv = NULL;
    if (navigator_invoke_invocation_create(&inv) != BPS_SUCCESS) return;
    navigator_invoke_invocation_set_id(inv, "megler.push");
    navigator_invoke_invocation_set_target(inv, "megler.push.headless");
    navigator_invoke_invocation_set_action(inv, "bb.action.OPEN");
    navigator_invoke_invocation_set_type(inv, "application/x-megler-push");
    player_log("messages: megler-push does not run: %s", navigator_invoke_invocation_send(inv) == BPS_SUCCESS ? "the phone is asked for it" : "and could not be asked for");
    navigator_invoke_invocation_destroy(inv);
}

/* The process that has the app's data folder, 0 where none has (or it is this one). */
static pid_t data_holder(void)
{
    struct flock l;
    if (g_data_lock < 0) return 0;
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    return fcntl(g_data_lock, F_GETLK, &l) == 0 && l.l_type != F_UNLCK ? l.l_pid : 0;
}

static void *storage_main(void *unused)
{
    pid_t other = data_holder();
    bool done;
    (void)unused;
    player_thread_works();
    if (other > 0 && megler_clear_data_asked(g_storage_package)) {
        int i;
        player_log("storage: the app's data is to go: its process %d ends", (int)other);
        kill(other, SIGTERM);
        for (i = 0; i < 30 && data_holder() > 0; i++) usleep(100000);
        if (data_holder() > 0) kill(other, SIGKILL), usleep(300000);
    }
    done = megler_settle_storage(g_storage_package, g_storage_apk);
    player_log("storage: %s", done ? "what was asked of the app's storage is done, and it is measured" : "something is left for the app's next start");
    g_storage_asked = 0;
    return NULL;
}

/* An invocation of this app's: a request for its card (the target ending ".background") taken; others left as they are. */
static bool background_invoked(bps_event_t *ev)
{
    const navigator_invoke_invocation_t *inv = navigator_invoke_event_get_invocation(ev);
    const char *target = inv ? navigator_invoke_invocation_get_target(inv) : NULL;
    const char *data = inv ? (const char *)navigator_invoke_invocation_get_data(inv) : NULL;
    int n = inv ? navigator_invoke_invocation_get_data_length(inv) : 0;
    size_t tl = target ? strlen(target) : 0;
    char request[300];
    if (!target || tl < 11 || strcmp(target + tl - 11, ".background")) return false;
    if (!data || n <= 0) {
        player_log("background: the card was invoked with no request");
        return true;
    }
    snprintf(request, sizeof(request), "%s%.*s", MEGLER_BACKGROUND_PREFIX, n > 250 ? 250 : n, data);
    if (!strcmp(request + strlen(MEGLER_BACKGROUND_PREFIX), STORAGE_REQUEST) && megler_running()) {
        pthread_t t;
        if (__sync_lock_test_and_set(&g_storage_asked, 1)) return true;
        player_log("background: the app's own storage, asked while it runs");
        if (pthread_create(&t, NULL, storage_main, NULL) == 0) pthread_detach(t);
        else g_storage_asked = 0;
        return true;
    }
    if (!g_background) {
        g_background = true;
        g_background_at = since_start();
        megler_run_behind();
    }
    player_log("background: %s, for another app (a card that nothing is seen of)", request + strlen(MEGLER_BACKGROUND_PREFIX));
    if (!strcmp(request + strlen(MEGLER_BACKGROUND_PREFIX), STORAGE_REQUEST)) {
        g_storage_asked = 1;
        return true;
    }
    megler_start_activity(request);
    return true;
}

/*
 * The window of such a card: one that nothing is seen of and that takes no finger, so that the app that asked is seen under it and goes on in the user's hand. A card that has no
 * window yet is shown by the navigator as the app's icon on black, over the whole screen, for as long as it has none -- also one that asked it to wait
 * (navigator_card_request_card_ready_check): the Play Store's logo stood over TikTok Lite's video for a minute, while the store looked for a feature module (the Leap, 2026-12-28).
 */
static void window_unseen(void)
{
    int usage = SCREEN_USAGE_WRITE | SCREEN_USAGE_NATIVE, format = SCREEN_FORMAT_RGBA8888, untouched = SCREEN_SENSITIVITY_NEVER, over = SCREEN_TRANSPARENCY_SOURCE_OVER, unseen = 0;
    int size[2] = { 16, 16 }, all[4] = { 0, 0, 16, 16 }, stride = 0;
    screen_buffer_t buf = NULL;
    void *pixels = NULL;
    screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_SENSITIVITY, &untouched);
    screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_TRANSPARENCY, &over);
    screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_GLOBAL_ALPHA, &unseen);
    if (screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_USAGE, &usage) != 0 || screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_FORMAT, &format) != 0 ||
        screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_BUFFER_SIZE, size) != 0 || screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_SOURCE_SIZE, size) != 0 ||
        screen_create_window_buffers(g_player.win, 1) != 0 || screen_get_window_property_pv(g_player.win, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)&buf) != 0) {
        player_log("background: no window that is not seen (errno %d): the navigator shows the app's icon", errno);
        return;
    }
    if (screen_get_buffer_property_pv(buf, SCREEN_PROPERTY_POINTER, &pixels) == 0 && screen_get_buffer_property_iv(buf, SCREEN_PROPERTY_STRIDE, &stride) == 0 && pixels)
        memset(pixels, 0, (size_t)stride * 16);
    if (screen_post_window(g_player.win, buf, 1, all, 0) != 0) player_log("background: the window that is not seen is not shown (errno %d)", errno);
}

/* And back to what it was as it was made. */
static void window_seen(void)
{
    int touched = SCREEN_SENSITIVITY_TEST, opaque = SCREEN_TRANSPARENCY_NONE, seen = 255, size[2] = { g_player.screen_w, g_player.screen_h };
    screen_destroy_window_buffers(g_player.win);
    screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_SENSITIVITY, &touched);
    screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_TRANSPARENCY, &opaque);
    screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_GLOBAL_ALPHA, &seen);
    screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_SOURCE_SIZE, size);
}

/* At the start, before anything is shown: whether this process is such a card (its invocation comes first). */
static void background_check(int wait_ms)
{
    bps_event_t *ev = NULL;
    while (bps_get_event(&ev, g_background ? 0 : wait_ms) == BPS_SUCCESS && ev) {
        if (bps_event_get_domain(ev) != navigator_get_domain()) continue;
        if (bps_event_get_code(ev) == NAVIGATOR_INVOKE_TARGET) {
            if (!background_invoked(ev)) player_notices_invoked(ev);
        }
        else if (bps_event_get_code(ev) == NAVIGATOR_WINDOW_STATE) g_win_state = (int)navigator_event_get_window_state(ev);
        else if (bps_event_get_code(ev) == NAVIGATOR_DEVICE_LOCK_STATE) g_locked = navigator_event_get_device_lock_state(ev) != NAVIGATOR_DEVICE_LOCK_STATE_UNLOCKED;
    }
}

/*
 * Whether this process was made for a card. The home screen says so in its environment, WINDOW_TYPE: "main" for an app's own window, another word for a card's. What the card is for comes later, as an
 * event: 5 to 23 s later on a Leap where TikTok Lite was starting beside it (2026-12-29), and all that time the Play Store's logo stood on black over the app that had asked. So its window is made one
 * that is not seen before anything else, and the event waited for then: with no request there is nothing for the card to do, and the app's code has to know of it as it starts.
 */
static bool g_card;

static bool card_by_environment(void)
{
    const char *type = getenv("WINDOW_TYPE");
    return type && type[0] && strcmp(type, "main") != 0;
}

static void background_await(void)
{
    const long began = since_start();
    while (!g_background && since_start() - began < 30000) background_check(500);
    if (g_background) {
        player_log("background: the request came after %ld ms", since_start() - began);
        return;
    }
    /* (Not one of ours after all.) */
    player_log("background: a window of type \"%s\" and no request in 30 s: the app is shown", getenv("WINDOW_TYPE"));
    g_card = false;
    window_seen();
}

/*
 * What an app asks from its own threads -- the keyboard, a link, a notification -- is done by the main loop, which waits in
 * BPS for events, a fifth of a second at most: an event of our own on its channel wakes it at once. One on its way is enough.
 */
static int g_wake_channel;
static volatile int g_wake_domain, g_waking;

/*
 * The event is pushed by a thread of its own, at the loop's priority: pushed by the thread that asks, it would have the loop begin at that one's (phone_still_first). It pushes one
 * every fifth of a second as well, for what the loop looks at by itself: BPS wakes who waits for an event with a time by a pulse too, one of the process's own priority.
 */
#define LOOP_TURN_MS 200
static sem_t g_wake_asked;

static void *wake_main(void *unused)
{
    (void)unused;
    for (;;) {
        bps_event_t *ev = NULL;
        struct timespec until;
        clock_gettime(CLOCK_MONOTONIC, &until);
        until.tv_nsec += LOOP_TURN_MS * 1000000l;
        if (until.tv_nsec >= 1000000000l) until.tv_nsec -= 1000000000l, until.tv_sec++;
        if (sem_timedwait_monotonic(&g_wake_asked, &until) != 0 && (errno != ETIMEDOUT || __sync_lock_test_and_set(&g_waking, 1))) continue;
        if (bps_event_create(&ev, (unsigned)g_wake_domain, 0, NULL, NULL) == BPS_SUCCESS) {
            if (bps_channel_push_event(g_wake_channel, ev) == BPS_SUCCESS) continue;
            bps_event_destroy(ev);
        }
        __sync_lock_release(&g_waking);
    }
    return NULL;
}

static void wake_begin(void)
{
    struct sched_param prio;
    pthread_attr_t a;
    pthread_t t;
    const int domain = bps_register_domain();
    g_wake_channel = bps_channel_get_active();
    memset(&prio, 0, sizeof(prio));
    prio.sched_priority = PHONE_PRIORITY;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 32 * 1024);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&a, SCHED_RR);
    pthread_attr_setschedparam(&a, &prio);
    if (sem_init(&g_wake_asked, 0, 0) == 0 && pthread_create(&t, &a, wake_main, NULL) == 0) g_wake_domain = domain;
    else player_log("no thread that wakes the loop: what the app asks waits a fifth of a second at most");
    pthread_attr_destroy(&a);
}

void player_wake(void)
{
    if (g_wake_domain <= 0 || __sync_lock_test_and_set(&g_waking, 1)) return;
    sem_post(&g_wake_asked);
}

/* The app in front of its user says so, for the compiles that give way to it (aot.c). */
static char g_front_name[256];
static void in_front(bool now)
{
    player_in_front(g_front_name, now);
    g_push_foreground = now;
    if (g_front_name[0]) player_push_state(g_front_name, now ? "foreground" : "background");
}

static void win_shown(void)
{
    static int said = -1, shown = -1, noted;
    if (g_background) return;
    /* (MEGLER_SHOWN in the environment, which only a run over SSH has: the app goes on with the screen locked, to be measured with nobody at the phone.) */
    if (shown < 0) shown = getenv("MEGLER_SHOWN") != NULL;
    if (shown) g_locked = 0;
    int paused = g_win_state == NAVIGATOR_WINDOW_INVISIBLE || g_locked, focused = g_win_state == NAVIGATOR_WINDOW_FULLSCREEN && !g_locked;
    int now = paused * 2 + focused;
    if (now != said)
        player_log("navigator: the window %s%s: the app %s", g_win_state == NAVIGATOR_WINDOW_FULLSCREEN ? "in front" : g_win_state == NAVIGATOR_WINDOW_THUMBNAIL ? "a thumbnail" : "out of sight",
                   g_locked ? ", the screen locked" : "", paused ? "stopped" : focused ? "resumed" : "paused");
    said = now;
    if (paused != noted) ended_is(paused ? ENDED_OUT_OF_SIGHT : ENDED_NO_NOTE);
    noted = paused;
    in_front(focused != 0);
    megler_set_paused(paused != 0);
    megler_set_focused(focused != 0);
    player_hidden(paused != 0);
}

/*
 * The screen's size with the phone upright, whose coordinates every window's place and size are in, however it is turned. Screen says it as the screen is turned
 * just then -- 1280x720 where the app is started with the phone, or the app before, on its side --, and no BlackBerry 10 phone is wider than high.
 */
static int display_size(screen_context_t ctx, int *w, int *h)
{
    screen_display_t *displays;
    int n = 0, size[2] = { 720, 1280 };
    screen_get_context_property_iv(ctx, SCREEN_PROPERTY_DISPLAY_COUNT, &n);
    if (n > 0) {
        displays = (screen_display_t *)calloc((size_t)n, sizeof(*displays));
        screen_get_context_property_pv(ctx, SCREEN_PROPERTY_DISPLAYS, (void **)displays);
        screen_get_display_property_iv(displays[0], SCREEN_PROPERTY_SIZE, size);
        free(displays);
    }
    *w = size[0] < size[1] ? size[0] : size[1];
    *h = size[0] < size[1] ? size[1] : size[0];
    return 0;
}

/*
 * The density Android's phones have for a screen so many pixels across, upright: 360 to 480 of its units. BlackBerry 10's are 720 and 768 across for the most part, 320 dpi; the Passport's
 * 1440 are 480, for at 320 an app took it for a tablet and drew everything small, and the Z3's 540 are 240.
 */
static int density_of(int across) { return across >= 1000 ? 480 : across >= 650 ? 320 : 240; }

/*
 * megler-player <apk> [--splits <dir>] --root <root> --data <a folder of its own> --compile: the app's code compiled and nothing
 * more of it run (megler_compile_ahead_only), as Android's installd has dex2oat do when it installs an app: no window, no events.
 * What it says goes to stdout: "step: compile <package> <percent>" as it goes, "compiled: <how it went>" at the end. The exit: 0 compiled
 * (now or already), 1 failed, 3 it is being compiled already, or runs (--in-place), 4 there is nothing to compile, 5 ended from outside, 6 an app is in front of its user, to
 * which it gives way (aot.c; with --beside <package> not to that one: an app store waits for the app it installed) and which the phone has not the memory for beside it. With --more others are
 * to be compiled after it: its code is not looked into the phone's memory for a start of the app (2 to 5 s of the flash, and 70 MB that the next compile has a use for). --in-place: in the
 * folder the app's code is in. --second: another compile is under way, which began before. --light: its first code alone, quickened and verified, in half the time (the core's flag art-aot-light).
 */
static volatile int g_compile_result = -1;
static char g_compile_said[600];

static void MEGLER_CB compile_over(void *user, int result, const char *said)
{
    (void)user;
    snprintf(g_compile_said, sizeof(g_compile_said), "%s", said ? said : "");
    __sync_synchronize();
    g_compile_result = result;
}

static volatile sig_atomic_t g_compile_left;
static void compile_leave(int sig) { (void)sig; g_compile_left = 1; }

/* (The core has ended the app before it compiled anything: no word of the compile comes, and the library waited for one for good.) */
static volatile int g_compile_ended;
static char g_compile_why[400];             /* (for the library's log: this process's own goes with its folder) */
static void MEGLER_CB compile_ended(void *user, int status, const char *reason)
{
    (void)user;
    player_log("the app ended before it was compiled (status %d%s%s)", status, reason ? ": " : "", reason ? reason : "");
    snprintf(g_compile_why, sizeof(g_compile_why), "status %d%s%.*s", status, reason ? ", " : "", reason ? (int)strcspn(reason, "\r\n") : 0, reason ? reason : "");
    __sync_synchronize();
    g_compile_ended = 1;
}

static int compile_main(megler_run_config *run, const char *package, const char *beside, bool more, bool in_place, bool second)
{
    static char code[1100];
    struct sched_param p;
    struct flock all;
    char name[256];
    int policy, said = -1, fd, seconds, late = 0;
    bool away;
    if (player_other_in_front(beside, name, sizeof(name))) return 6;
    if (!player_code_next(package, in_place, code, sizeof(code))) {
        printf("compiled: %s %s\n", package, in_place ? "runs, or its code is being compiled already" : "is being compiled already");
        return 3;
    }
    run->code_dir = code;
    /* (Of the two that the library has compiled at once one sees to what every app has: it holds this to its end.) */
    memset(&all, 0, sizeof(all));
    all.l_type = F_WRLCK;
    all.l_whence = SEEK_SET;
    fd = open(AOT_FOLDER "/for-all.lock", O_RDWR | O_CREAT, 0664);
    megler_compile_leaves_out((fd >= 0 && fcntl(fd, F_SETLK, &all) == 0 ? 0 : MEGLER_COMPILE_NOT_SHARED) | (more ? MEGLER_COMPILE_NOT_IN_MEMORY : 0));
    /* (Below what is on the screen: the library, or an app opened meanwhile.) */
    if (pthread_getschedparam(pthread_self(), &policy, &p) == 0 && p.sched_priority > 8) {
        p.sched_priority = 8;
        pthread_setschedparam(pthread_self(), policy, &p);
    }
    /* (The library closed meanwhile, or its user stopped it: not a compile that failed.) */
    signal(SIGTERM, compile_leave);
    signal(SIGHUP, compile_leave);
    megler_compile_ahead_only(compile_over, NULL);
    run->on_exit = compile_ended;
    if (!megler_run(run)) {
        printf("compiled: %s\n", megler_last_error());
        return 1;
    }
    while (g_compile_result < 0) {
        const int now = megler_compile_progress();
        if (now >= 0 && now / 10 != said) printf("step: compile %s %d\n", package, said = now / 10);
        away = player_other_in_front(beside, name, sizeof(name));
        /*
         * (Once the compiler itself is at work: before that it has what other processes wait for -- the system's libraries' records --, and at the very end it is as good as done: for four
         * seconds. TikTok Lite's last split said 97 for seven minutes on the Leap, and went on beside Play Store, whose first frame came after half a minute.)
         */
        if (away && !g_compile_left && g_compile_result < 0 && now >= 1) {
            if (now >= 97 && late < 4000) late += 200, away = false;
            else if (player_compile_rests(package, beside, in_place, second ? 500 : 300, &g_compile_left)) late = 0, away = false;
        }
        if (g_compile_ended && g_compile_result < 0) {
            printf("compiled: %s ended before it was (%s)\n", package, g_compile_why);
            log_write();
            return 5;
        }
        if (g_compile_left || away) {
            player_compile_suspended(package, true);
            megler_compile_left();
            log_write();
            return away ? 6 : 5;
        }
        usleep(200000);
    }
    printf("compiled: %s\n", g_compile_said);
    if ((fd = player_compile_rested(&seconds)) != 0) printf("compiled: it stood still %d times, %d s in all, for apps in front of their user\n", fd, seconds);
    if (!in_place && (g_compile_result == MEGLER_COMPILED || g_compile_result == MEGLER_COMPILED_ALREADY) && !player_code_made(package))
        printf("compiled: %s runs: it has its new code from its next start on\n", package);
    log_write();
    return g_compile_result == MEGLER_COMPILED || g_compile_result == MEGLER_COMPILED_ALREADY ? 0 : g_compile_result == MEGLER_COMPILE_NONE ? 4 : 1;
}

/*
 * The app's window put away, as the phone's own apps put away theirs (bb::Application::minimize of BB10's libbb is this one message to the navigator): the app went to the back, by Back on its
 * root activity or by itself. The swipe down that is Back on the other phones left it in front, paused, until 0.1.0.52.
 */
static void put_away(void)
{
    static const char ask[] = "msg::minimizeWindow\n";
    const bool asked = navigator_raw_write(ask, sizeof(ask) - 1) == BPS_SUCCESS;
    player_log("navigator: asked to put the app's window away%s", asked ? "" : ": it did not take it");
}
static volatile bool g_away;
void player_put_away(void)
{
    g_away = true;
    player_wake();
}

/*
 * The keys of a Classic's belt, which BlackBerry 10.3.1 brought: Back is Android's, Send and End stay the phone's. The navigator takes one answer for each press (a second one is ignored)
 * and goes home when it is false or when none comes within some 150 ms: the app is asked first, and the navigator told once, as soon as the app answers, what it did with
 * the key -- taken (a page or a dialog went), or not (the app went to the back, and the navigator goes home as Android 12's Back on a task's root activity does). Send and End are the
 * phone's at once (Alex Nguyen, on a Classic). One that is slow is said to have taken it before the navigator goes home over its head (BELT_BY_MS), and put away
 * (put_away) if it went to the back after all. The calls are asked for by name, for an older system has none, and the player is to start there too.
 */
#define BELT_BY_MS 110
static int (*g_belt_answer)(const char *, bool);
static char g_belt_id[64];
static bool g_belt_home;                                   /* the navigator was told that the key is not the app's: it goes home itself */

static bool belt_back(bps_event_t *ev)
{
    int (*key_of)(bps_event_t *) = (int (*)(bps_event_t *))dlsym(RTLD_DEFAULT, "navigator_event_get_syskey_key");
    const char *(*id_of)(bps_event_t *) = (const char *(*)(bps_event_t *))dlsym(RTLD_DEFAULT, "navigator_event_get_syskey_id");
    const char *id = id_of ? id_of(ev) : NULL;
    const int key = key_of ? key_of(ev) : -1;
    g_belt_answer = (int (*)(const char *, bool))dlsym(RTLD_DEFAULT, "navigator_syskey_press_response");
    snprintf(g_belt_id, sizeof(g_belt_id), "%s", id ? id : "");
    if (g_belt_id[0] && g_belt_answer && key != NAVIGATOR_SYSKEY_BACK) g_belt_answer(g_belt_id, false);
    player_log("navigator: the belt's key %d%s", key, key == NAVIGATOR_SYSKEY_BACK ? ", the app's" : ", the phone's");
    return key == NAVIGATOR_SYSKEY_BACK;
}

/* megler_back_answered: the app's answer to the belt's Back, told to the navigator at once (the navigator takes one answer for each press). */
static void belt_answered(int verdict, void *user)
{
    (void)user;
    g_belt_home = verdict != MEGLER_BACK_TAKEN && g_belt_id[0] && g_belt_answer;
    if (g_belt_id[0] && g_belt_answer) g_belt_answer(g_belt_id, verdict == MEGLER_BACK_TAKEN);
}

/*
 * An app started for its message comes from root (push.c, start_script: __root, then `on -u 100:...`), and a program that root made another user's may be root again when it asks: BB10 lets it, as
 * probe/rootagain.c shows. Nothing of the app's code is to have that: given up for good before any of it runs, by this program and all it starts. False: it could still be root.
 */
static bool root_given_up(void)
{
    const unsigned no = PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AOP_INHERIT_YES;
    const uid_t me = geteuid();
    const int r = procmgr_ability(0, no | PROCMGR_AID_SETUID, no | PROCMGR_AID_SETGID, no | PROCMGR_AID_SPAWN_SETUID, no | PROCMGR_AID_SPAWN_SETGID, PROCMGR_AID_EOL);
    if (me == 0 || seteuid(0) != 0) return me != 0;
    player_log("root could not be given up (error %d)", r);
    seteuid(me);
    return false;
}

int main(int argc, char **argv)
{
    static megler_config cfg;
    static megler_run_config run;
    const char *apk = NULL, *root = NULL, *apps = NULL, *storage_arg = NULL, *splits = NULL, *beside = NULL;
    char log_path[1100], storage[1100];
    int density = 0, i, quit = 0;             /* (0: by the screen, density_of) */
    char *report, package[256], label[256], held[32], version_name[128];
    int app_version = 0, target_sdk = 0;
    static char code[1100];
    bool java, compile = false, more = false, in_place = false, second = false, light = false, push_meta_done = false, pushed = false;

    if (argc > 1 && !strcmp(argv[1], "--tool")) return player_tool(argc - 1, argv + 1);
    mg_guest_tp_early();   /* the key at the first of the process: a library's patch record holds its slot */
    g_main_loop = pthread_self();
    term_let(false);
    signal(SIGPIPE, SIG_IGN);
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = on_abort;
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGABRT, &sa, NULL);
    }
    clock_gettime(CLOCK_MONOTONIC, &g_t0);
    if ((g_card = card_by_environment()) != false) phone_first(true);        /* (its window before anything else's) */
    snprintf(g_player.data_dir, sizeof(g_player.data_dir), "%s", "/accounts/1000/shared/misc/megler/data");
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) snprintf(g_player.data_dir, sizeof(g_player.data_dir), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--data-home") && getenv("HOME")) snprintf(g_player.data_dir, sizeof(g_player.data_dir), "%s/megler", getenv("HOME"));
        else if (!strcmp(argv[i], "--storage") && i + 1 < argc) storage_arg = argv[++i];
        else if (!strcmp(argv[i], "--root") && i + 1 < argc) root = argv[++i];
        else if (!strcmp(argv[i], "--apps") && i + 1 < argc) apps = argv[++i];
        else if (!strcmp(argv[i], "--density") && i + 1 < argc) density = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--splits") && i + 1 < argc) splits = argv[++i];
        else if (!strcmp(argv[i], "--compile")) compile = true;
        else if (!strcmp(argv[i], "--beside") && i + 1 < argc) beside = argv[++i];
        else if (!strcmp(argv[i], "--in-place")) in_place = true;
        else if (!strcmp(argv[i], "--second")) second = true;
        else if (!strcmp(argv[i], "--light")) light = true;
        else if (!strcmp(argv[i], "--more")) more = true;
        else if (!strcmp(argv[i], "--push")) pushed = true;
        else if (!apk) apk = argv[i];
    }
    if (!apk) {
        fprintf(stderr, "usage: %s <apk> [--data <dir>] [--root <android root>] [--apps <dir>] [--density <dpi>]\n", argv[0]);
        return 2;
    }
    if (pushed && !root_given_up()) {
        player_log("this app was started for its message with a way back to root that does not close: it is not run so");
        return 1;
    }
    mkdirs(g_player.data_dir);
    if (compile && light) {
        /* (A flag of this process alone: its data folder is its own, and goes with it.) */
        char flag[1200];
        int fd;
        snprintf(flag, sizeof(flag), "%s/flags", g_player.data_dir);
        mkdirs(flag);
        snprintf(flag, sizeof(flag), "%s/flags/art-aot-light", g_player.data_dir);
        fd = open(flag, O_WRONLY | O_CREAT, 0664);
        if (fd >= 0) close(fd);
    }
    snprintf(log_path, sizeof(log_path), "%s/player.log", g_player.data_dir);
    g_log_file = fopen(log_path, "w");
    log_quietly();
    /* (BB10's EGL finds its driver by this; an app the navigator starts has it, one started over SSH may not.) */
    setenv("GRAPHICS_ROOT", "/usr/lib/graphics/msm8960", 0);

    if (compile) {
        term_let(true);                      /* (it has a handler of its own: compile_leave) */
        setvbuf(stdout, NULL, _IOLBF, 0);
        cfg.data_dir = g_player.data_dir;
        cfg.package_dir = g_player.data_dir;
        snprintf(storage, sizeof(storage), "%s/storage", g_player.data_dir);
        mkdirs(storage);
        cfg.storage_dir = storage;
        cfg.log = core_log;
        if (!root || !megler_init(&cfg)) return 1;
        report = apk_report_kept(apk, splits);
        report_string(report, "package", package, sizeof(package));
        if (!report || !strstr(report, "\"engine\":\"java\"")) {
            printf("compiled: %s has no code of its own\n", package);
            return 4;
        }
        run.apk_path = apk;
        run.splits_dir = splits;
        run.width = 720;
        run.height = 1280;
        run.density_dpi = density ? density : 320;
        run.android_root = root;
        run.ld_records_dir = AOT_FOLDER "/ld-cache";
        {
            /* (An update of Megler's puts another root there: not now, then.) */
            char framework[1100];
            snprintf(framework, sizeof(framework), "%s/framework", root);
            if (access(framework, F_OK) != 0) {
                printf("compiled: %s is not, there is no Android root\n", package);
                return 5;
            }
        }
        player_services(package[0] ? package : NULL, &run.gms_apk_path, &run.gms_splits_dir, &run.gsf_apk_path, &run.gms_backend);
        i = compile_main(&run, package, beside, more, in_place, second);
        fflush(NULL);
        _exit(i);
    }
    /* (Started for the messages it has, it may find the app running: that one's log is left alone, and this one's begins once it is sure to be the app's only one.) */
    if (!pushed) log_from_start(apk);
    phone_first(true);
    if (bps_initialize() != BPS_SUCCESS) player_log("bps_initialize failed");
    if (screen_create_context(&g_player.ctx, SCREEN_APPLICATION_CONTEXT) != 0) {
        player_log("no Screen context (errno %d): nothing can be shown", errno);
        return 1;
    }
    display_size(g_player.ctx, &g_player.screen_w, &g_player.screen_h);
    if (!density) density = density_of(g_player.screen_w);
    if (screen_create_window(&g_player.win, g_player.ctx) != 0) {
        player_log("no Screen window (errno %d)", errno);
        return 1;
    }
    {
        int size[2] = { g_player.screen_w, g_player.screen_h };
        char group[64];
        screen_set_window_property_iv(g_player.win, SCREEN_PROPERTY_SIZE, size);
        /* The window's group: what a child card -- the file picker, the camera, another app started out of sight (cards.c)
           -- is put over; the navigator refuses a card to an app with none ("viewer launch without a window group"). The
           GPU's child window joins it too (gpu.c). */
        snprintf(group, sizeof(group), "megler-%d", (int)getpid());
        if (screen_create_window_group(g_player.win, group) != 0) player_log("the window's group not made (errno %d): no card can be shown over it", errno);
    }
    if (g_card) window_unseen();
    screen_request_events(g_player.ctx);
    /* (With the extended data: navigator_raw_write is allowed so, put_away's.) */
    if (navigator_request_events(NAVIGATOR_EXTENDED_DATA) != BPS_SUCCESS) player_log("no navigator events (started over SSH?): the app is ended by its own exit");
    phone_first(false);
    g_player.surface_w = g_player.screen_w;
    g_player.surface_h = g_player.screen_h;

    cfg.data_dir = g_player.data_dir;
    cfg.package_dir = g_player.data_dir;
    if (storage_arg) snprintf(storage, sizeof(storage), "%s", storage_arg);
    else snprintf(storage, sizeof(storage), "%s/storage", g_player.data_dir);
    mkdirs(storage);
    cfg.storage_dir = storage;
    cfg.log = core_log;
    player_log("start: the window made%s; the core starting", g_card ? ", a card's, that nothing is seen of" : "");
    if (!megler_init(&cfg)) player_log("megler_init: this process cannot run Android code");
    player_phone_begin();
    mg_egl_set_provider(player_egl_resolve);
    mg_egl_set_native(true);

    report = apk_report_kept(apk, splits);
    java = report && strstr(report, "\"engine\":\"java\"") != NULL;
    if (java && root) megler_android_root_ahead(root);
    report_string(report, "package", package, sizeof(package));
    report_string(report, "label", label, sizeof(label));
    report_string(report, "orientation", held, sizeof(held));
    report_string(report, "versionName", version_name, sizeof(version_name));
    app_version = report_int(report, "versionCode", 0);
    target_sdk = report_int(report, "targetSdk", 0);
    player_permissions_app(package, label);
    if (java) player_phonewatch(package, report);
    free(report);
    if (!pushed) log_to_shared(package);
    player_settings_apply(package[0] ? package : NULL, &density);
    {
        /* (The app's own files/webview-vsync, before the shell window is made ahead of the app.) */
        char *internal = mg_run_internal_dir(g_player.data_dir, storage, package);
        if (internal) {
            mg_app_flags_apply(internal);
            free(internal);
        }
    }
    /*
     * Render Size (megler.renderCap, an app's own over it, as the W10M shell's): the longer side of the surface the app draws
     * to, in pixels -- 960, 1280 (the default), 1600, or 0 for the screen's own -- the window's buffer that size and the
     * compositor scaling it to the screen; the density less by as much, so that the app lays itself out for the screen's
     * real size. The Leap's 1280x720 is the default's own; 960 is lighter for its Adreno 225 in games.
     */
    {
        char v[16];
        int cap = 1280, longer = g_player.screen_w > g_player.screen_h ? g_player.screen_w : g_player.screen_h;
        if (player_setting(package[0] ? package : NULL, "renderCap", v, sizeof(v)) && v[0]) cap = atoi(v);
        if (cap > 0 && longer > cap) {
            double shrink = (double)cap / longer;
            g_player.surface_w = (int)(g_player.screen_w * shrink + 0.5) & ~1;
            g_player.surface_h = (int)(g_player.screen_h * shrink + 0.5) & ~1;
            density = (int)(density * shrink + 0.5);
            if (density < 120) density = 120;
            player_log("render size: %d at most: the surface %dx%d for the screen's %dx%d, density %d", cap, g_player.surface_w, g_player.surface_h,
                       g_player.screen_w, g_player.screen_h, density);
        }
    }
    g_player.upright_w = g_player.surface_w;
    g_player.upright_h = g_player.surface_h;
    g_player.density = density;
    player_turn_surface(player_turn_first(held));
    if (g_player.angle) player_log("turn: %d degrees from the start (%s): the surface %dx%d", g_player.angle, held[0] ? held : "as the phone is held", g_player.surface_w, g_player.surface_h);
    player_turn_begin();
    player_input_begin();
    virtualkeyboard_request_events(0);
    wake_begin();

    snprintf(g_bridge_package, sizeof(g_bridge_package), "%s", package);
    if (java) player_push_begin(package, storage);
    player_notices_host(package[0] ? package : NULL);
    background_check(0);
    if (pushed) {
        /* (By megler-push, for the messages the app has: as for another app's request, and no window of it is ever seen.) */
        g_background = true;
        g_background_at = since_start();
        megler_run_behind();
        megler_start_activity(MEGLER_BACKGROUND_PREFIX MEGLER_PUSH_REQUEST);
    }
    if (g_card && !g_background) background_await();
    if (g_background && !g_card) window_unseen();
    snprintf(g_storage_package, sizeof(g_storage_package), "%s", package);
    snprintf(g_storage_apk, sizeof(g_storage_apk), "%s", apk);
    snprintf(g_front_name, sizeof(g_front_name), "%s", package);
    if (package[0]) player_push_state(package, g_background ? "background" : "start");
    if (!g_background) in_front(true);       /* (from its start on; then as its window is: win_shown) */
    data_lock();
    if (data_holder() > 0) {
        /* (The app runs already: it has its messages. Or one that was started for them runs, and the user opens the app.) */
        if (pushed) {
            player_log("messages: the app runs already, process %d", (int)data_holder());
            player_log_flush();
            return 0;
        }
        if (!g_background && player_push_give_way(data_holder(), data_holder)) data_lock();
    }
    if (pushed) {
        log_from_start(apk);
        log_to_shared(package);
        player_push_alone();
    }
    if (java && !g_background) {
        char key[24];
        if (player_hub_pressed(key, sizeof(key))) player_notice_pressed(key);
    }
    if (g_storage_asked) {
        storage_main(NULL);
        navigator_card_close("done", NULL, NULL);
        player_log_flush();
        return 0;
    }
    run.apk_path = apk;
    run.splits_dir = splits;
    run.width = g_player.surface_w;
    run.height = g_player.surface_h;
    run.density_dpi = density;
    run.rotation = g_player.angle / 90;
    player_window_host(&run.window);
    run.audio = player_audio_host();
    run.sensors = player_sensor_host();
    run.on_exit = on_exit_app;
    if (!g_background) {
        /* (A run for another app's request says nothing of it, and leaves the note as it is.) */
        run.ended_unseen = ended_how(g_player.data_dir, up_s(), (long long)time(NULL));
        g_ended_noted = true;
        if (run.ended_unseen == MEGLER_ENDED_UNSEEN) player_log("the phone ended the app while it was out of sight: it comes back on the page it was on");
    }
    term_begin();
    if (java) {
        run.android_root = root;
        /* (An app of BB10's own shared folder alone: a run over SSH with a data folder of its own keeps its code there too.) */
        run.ld_records_dir = AOT_FOLDER "/ld-cache";
        if (player_code_folder(package, g_background, code, sizeof(code))) run.code_dir = code;
        else player_log("code: being compiled by the library now: the app runs without it this time");
        player_gfx_fonts(root);
        /* (The window drawn on the GPU unless the flag gfx-soft says otherwise: gpu.c; every other canvas by gfx.c.) */
        run.gfx = player_gpu_host(player_gfx_host());
        {
            static megler_host_font fonts[256];
            run.host_font_count = player_gfx_host_fonts(fonts, 256);
            run.host_fonts = fonts;
        }
        {
            struct stat times_flag;
            if (getenv("MEGLER_GFX_TIMES") || stat("/accounts/1000/shared/misc/megler/flags/gfx-times", &times_flag) == 0) run.gfx = player_gfx_timed(run.gfx);
        }
        if (!g_background) player_splash(apk, &run.gfx);
        if (!g_background) player_gpu_ahead(g_player.surface_w, g_player.surface_h);
        /* (The phone's apps as the library lists them, apps/ of the shared folder, unless the BAR says another: an app
           store's install waits for its app to be there, and a launcher lists them.) */
        if (!apps) {
            struct stat apps_st;
            mkdir("/accounts/1000/shared/misc/megler/apps", 0775);
            if (stat("/accounts/1000/shared/misc/megler/apps", &apps_st) == 0) apps = "/accounts/1000/shared/misc/megler/apps";
        }
        run.apps_dir = apps;
        run.location = player_location_host();
        run.microphone = player_microphone_host();
        run.camera = player_camera_host();
        run.wifi = player_wifi_host();
        run.bluetooth = player_bluetooth_host();
        player_services(package[0] ? package : NULL, &run.gms_apk_path, &run.gms_splits_dir, &run.gsf_apk_path, &run.gms_backend);
        run.keyboard = player_keyboard_host();
        player_method_begin();
        run.system = player_system_host();
        player_permissions_host(&run.system);
        player_cards_host(&run.system, package);
        run.storage = player_storage_host(package[0] ? package : NULL);
        run.display = player_display_host();
        run.codec = player_codec_host();
        run.media = player_media_host();
        run.media_session = player_nowplaying_host(package[0] ? package : NULL);
        run.notifications = player_notices_host(package[0] ? package : NULL);
        run.speech = player_speech_host(root);
    }
    player_phone_told();
    player_log("run: %s, a surface of %dx%d at %d dpi%s", apk, run.width, run.height, run.density_dpi, java ? ", Java" : "");
    if (!megler_run(&run)) {
        player_log("megler_run: %s", megler_last_error());
        return 1;
    }
    if (!g_background) {
        megler_set_focused(true);
        player_keys_begin();
    }

    flags_begin();
    phone_first(true);
    while (!quit) {
        static long looked;
        bps_event_t *ev = NULL;
        int got;
        player_devices_apply();
        player_keyboard_apply();
        if (player_push_asked()) push_ask();
        player_installs_apply();
        if (g_away) {
            g_away = false;
            put_away();
        }
        player_permissions_apply();
        player_awake_apply();
        player_turn_apply();
        player_nowplaying_apply();
        player_cards_apply();
        player_notices_apply();
        if (!push_meta_done && package[0]) {
            char icon[1100], invocation[300];
            const char *appdir = apps && apps[0] ? apps : "/accounts/1000/shared/misc/megler/apps";
            snprintf(icon, sizeof(icon), "%s/%s.png", appdir, package);
            snprintf(invocation, sizeof(invocation), "megler.%s.open", package);
            player_push_metadata_extra(package, label, icon, invocation, player_notices_allowed(), app_version, target_sdk, version_name);
            push_meta_done = true;
        }
        player_volume_apply();
        player_phone_apply();
        if (g_background && since_start() - g_background_at > 10 * 60 * 1000) {
            player_log("background: ten minutes for another app's request: the card ends");
            megler_settle_files();
            megler_settle_databases(1000);
            navigator_card_close("done", NULL, NULL);
            megler_stop();
            quit = 1;
            continue;
        }
        /* (By the clock and not where no event comes: an app that reads the phone's sensors has one every few tens of milliseconds, and no wait for one ends without.) */
        if (since_start() - looked >= 200) {
            looked = since_start();
            heap_said();
        }
        if (g_flags_there) {
            g_flags_there = 0;
            flag_taps();
            player_turn_flag();
            player_window_flags();
        }
        got = bps_get_event(&ev, g_wake_domain > 0 ? -1 : LOOP_TURN_MS);
        phone_still_first();
        if (got != BPS_SUCCESS || !ev) continue;
        if (g_wake_domain > 0 && bps_event_get_domain(ev) == g_wake_domain) {
            __sync_lock_release(&g_waking);          /* (before the loop's turn takes what was asked: what comes after wakes it again) */
            continue;
        }
        if (player_turn_event(ev)) continue;
        if (player_devices_event(ev)) continue;
        if (player_nowplaying_event(ev)) continue;
        if (player_keyboard_event(ev)) continue;
        if (player_permissions_event(ev)) continue;
        if (player_installs_event(ev)) continue;
        if (player_cards_event(ev)) continue;
        if (player_notices_event(ev)) continue;
        if (player_volume_event(ev)) continue;
        if (player_phone_event(ev)) continue;
        if (bps_event_get_domain(ev) == screen_get_domain()) {
            screen_event_t sev = screen_event_get_event(ev);
            int type = 0;
            screen_get_event_property_iv(sev, SCREEN_PROPERTY_TYPE, &type);
            if (type == SCREEN_EVENT_MTOUCH_TOUCH || type == SCREEN_EVENT_MTOUCH_MOVE || type == SCREEN_EVENT_MTOUCH_RELEASE)
                touch_event(sev, type);
            else if (type == SCREEN_EVENT_KEYBOARD)
                player_keyboard_screen(sev);
            else {
                if (type == SCREEN_EVENT_INPUT_CONTROL) player_keys_gone();
                player_input_screen(sev, type);
            }
        } else if (bps_event_get_domain(ev) == navigator_get_domain()) {
            int code = (int)bps_event_get_code(ev);
            if (code == NAVIGATOR_INVOKE_TARGET) {
                if (!background_invoked(ev)) player_notices_invoked(ev);
            } else if (code == NAVIGATOR_CARD_READY_CHECK) {
                navigator_card_send_card_ready();
            } else if (code == NAVIGATOR_CARD_CLOSED) {
                player_log("background: the asking app closed the card (%s): the app ends", navigator_event_get_card_closed_reason(ev) ? navigator_event_get_card_closed_reason(ev) : "?");
                megler_settle_files();
                megler_settle_databases(1000);
                megler_stop();
                quit = 1;
            } else if (code == NAVIGATOR_EXIT) {
                player_log("navigator: exit");
                ended_is(ENDED_CLOSED);
                player_installs_leave();
                player_log_flush();                     /* (the navigator waits a moment, and no longer) */
                megler_stop();
                quit = 1;
            } else if (code == NAVIGATOR_SWIPE_DOWN || code == NAVIGATOR_BACK || (code == NAVIGATOR_SYSKEY_PRESS && belt_back(ev))) {
                /* BB10 has no Back key, but for a Classic's: the swipe down from the top edge is it here (the keyboard's while it is up). */
                const bool belt = code == NAVIGATOR_SYSKEY_PRESS;
                g_belt_home = false;
                if (player_keyboard_back()) {
                    if (belt) belt_answered(MEGLER_BACK_TAKEN, NULL);
                } else {
                    /* (The belt's: the navigator is answered within its short wait, belt_answered.) */
                    const int r = belt ? megler_back_answered(500, 3000, BELT_BY_MS, belt_answered, NULL) : megler_back(500, 3000);
                    player_log("navigator: back (%d)", r);
                    if (r == MEGLER_BACK_LEAVE && !g_belt_home) put_away();
                }
            } else if (code == NAVIGATOR_WINDOW_ACTIVE || code == NAVIGATOR_WINDOW_COVER_EXIT) {
                if (!g_background) player_window_again();
            } else if (code == NAVIGATOR_WINDOW_STATE) {
                g_win_state = (int)navigator_event_get_window_state(ev);
                win_shown();
            } else if (code == NAVIGATOR_DEVICE_LOCK_STATE) {
                g_locked = navigator_event_get_device_lock_state(ev) != NAVIGATOR_DEVICE_LOCK_STATE_UNLOCKED;
                win_shown();
            } else if (code == NAVIGATOR_LOW_MEMORY) {
                /* (The app itself is told by the core, which looks at the same twice a second: mg_mem_room.) */
                player_log("navigator: the phone is short of memory (%d)", navigator_event_get_severity(ev));
                player_gpu_trim();
                player_hidden_short();
            } else if (code == NAVIGATOR_APP_STATE) {
                /* The scheduler's partitions: an app without run_when_backgrounded is stopped behind others (a frozen
                 * process, as Windows' suspended app): what it holds is let go first, and taken back as it runs again. */
                int s = navigator_event_get_app_state(ev);
                player_log("navigator: the app %s", s == NAVIGATOR_APP_FOREGROUND ? "in front" : s == NAVIGATOR_APP_BACKGROUND ? "behind others" : "to be stopped");
                if (s == NAVIGATOR_APP_STOPPING) {
                    megler_settle_files();
                    megler_settle_databases(500);
                    g_settled = 1;
                } else if (g_settled) {
                    megler_resume_databases();
                    g_settled = 0;
                }
            }
        }
    }
    if (g_storage_package[0]) player_push_state(g_storage_package, "exit");
    player_omx_end();
    if (player_omx_stands()) {
        player_log_flush();
        mg_files_settle();
        player_omx_leave();
        _exit(0);
    }
    return 0;
}
