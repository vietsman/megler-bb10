/*
 * The folders of the apps' compiled code (app/bb10/aot.c) tried on a PC, with processes of their own for the apps and the compiles: who has which code when, what a compile is told as apps
 * come and go in front of their user, and that an app never waits for one.
 *
 *     gcc -std=gnu11 -Wall -g -fsanitize=address,undefined -DAOT_FOLDER='"/tmp/test-aot.d"' -Itools/pc -Iapp/bb10 -Icore/include -o /tmp/test-aot tools/test-aot.c && /tmp/test-aot
 */
#define _GNU_SOURCE
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/wait.h>

/* The phone, which all the processes here see. */
static struct phone { volatile int memory_mb, held, holds, no_hold; } *P;
#define MEMORY_LEFT_MB() (P->memory_mb)
static bool hold(bool on) { if (on && P->no_hold) return false; P->held = on; if (on) P->holds++; return true; }
#define THREADS_HELD(on) hold(on)
#define AOT_WAIT_US 2000
#include "../app/bb10/aot.c"
#include <stdarg.h>

static int g_checks, g_failed;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); } } while (0)
void player_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); printf("    "); vprintf(fmt, ap); printf("\n"); va_end(ap); }

static void put(const char *path, const char *text)
{
    char p[700], *s;
    FILE *f;
    snprintf(p, sizeof(p), AOT_FOLDER "/%s", path);
    s = strrchr(p, '/');
    *s = 0;
    folder_made(p);
    *s = '/';
    if ((f = fopen(p, "wb")) != NULL) { fputs(text, f); fclose(f); }
}
static const char *got(const char *path)
{
    static char b[4][200];
    static int k;
    char p[700];
    FILE *f;
    k = (k + 1) & 3;
    snprintf(p, sizeof(p), AOT_FOLDER "/%s", path);
    b[k][0] = 0;
    if (!(f = fopen(p, "rb"))) return "none";
    b[k][fread(b[k], 1, 199, f)] = 0;
    fclose(f);
    return b[k];
}
static bool is(const char *path, const char *text) { return !strcmp(got(path), text); }
static void large(const char *path, char c)
{
    static char b[LARGE + 4096];
    memset(b, c, sizeof(b) - 1);
    b[199] = 0;
    put(path, "");
    { char p[700]; FILE *f; snprintf(p, sizeof(p), AOT_FOLDER "/%s", path); f = fopen(p, "wb"); fwrite(b, 1, sizeof(b), f); fclose(f); }
}
static unsigned long inode(const char *path) { char p[700]; struct stat s; snprintf(p, sizeof(p), AOT_FOLDER "/%s", path); return stat(p, &s) == 0 ? (unsigned long)s.st_ino : 0; }
#define CODE "/dalvik-cache/arm/base.dex"
#define OWN "/dalvik-cache/arm/base.own"

/* A process: does `what`, says "ready", and ends when it is told to. */
typedef struct proc { pid_t pid; int in, out; } proc;
static proc begin(int (*what)(int go))
{
    proc c;
    int a[2], b[2];
    if (pipe(a) || pipe(b)) exit(9);
    fflush(stdout);
    if (!(c.pid = fork())) {
        close(a[1]);
        close(b[0]);
        dup2(b[1], 100);
        _exit(what(a[0]));
    }
    close(a[0]);
    close(b[1]);
    c.in = a[1];
    c.out = b[0];
    return c;
}
static void say(char c) { if (write(100, &c, 1) != 1) _exit(8); }
static char heard(proc *c) { char r = 0; return read(c->out, &r, 1) == 1 ? r : 0; }
static void told(proc *c) { if (write(c->in, "x", 1) != 1) exit(7); }
static int over(proc *c) { int s = 0; close(c->in); waitpid(c->pid, &s, 0); close(c->out); return WIFEXITED(s) ? WEXITSTATUS(s) : 200; }
static void wait_for(int go) { char c; if (read(go, &c, 1) < 0) _exit(6); }

/* The app "a": takes its code, says 'y' and whether it has any ('c'), or 'n'. */
static int app_a(int go)
{
    char out[700];
    say(player_code_folder("a", false, out, sizeof(out)) ? is("a" CODE, "none") ? 'y' : 'c' : 'n');
    wait_for(go);
    return 0;
}
/* The app "b", in front of its user from its start until it is told. */
static int app_b_in_front(int go) { player_in_front("b", true); say('f'); wait_for(go); player_in_front("b", false); say('g'); wait_for(go); return 0; }
static int app_a_in_front(int go) { player_in_front("a", true); say('f'); wait_for(go); player_in_front("a", false); return 0; }

/* Megler itself on the screen, until it is told (Compile.cpp's frontLock). */
static int library_in_front(int go)
{
    struct flock l;
    const int fd = open(AOT_FOLDER "/library-front.lock", O_RDWR | O_CREAT, 0664);
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    if (fd < 0 || fcntl(fd, F_SETLK, &l) != 0) return 4;
    say('f');
    wait_for(go);
    return 0;
}

/* Says the app that is in front, '-' where none is; and once more when it is told. */
static int who_is_in_front(int go)
{
    char name[64];
    say(player_other_in_front(NULL, name, sizeof(name)) ? name[0] : '-');
    wait_for(go);
    say(player_other_in_front(NULL, name, sizeof(name)) && !player_other_in_front("b", name, sizeof(name)) ? name[0] : '-');
    return 0;
}

static volatile sig_atomic_t g_left;
static void leave(int s) { (void)s; g_left = 1; }
/* A compile of "a": says 'n' where it may not begin; writes half, says 'h', and once told rests, says 'r' or 'e'; writes all and says what became of it. */
static int compile(int go, bool in_place)
{
    char out[700];
    signal(SIGTERM, leave);
    if (!player_code_next("a", in_place, out, sizeof(out))) { say('n'); return 3; }
    put(in_place ? "a" CODE : "a.next" CODE, "half");
    say('h');
    wait_for(go);
    if (!player_compile_rests("a", NULL, in_place, 400, &g_left)) { say('e'); return 6; }
    say('r');
    wait_for(go);
    put(in_place ? "a" CODE : "a.next" CODE, "new");
    if (in_place) say('d');
    else say(player_code_made("a") ? 'p' : 'l');
    return 0;
}
static int compile_next(int go) { return compile(go, false); }
static int compile_in_place(int go) { return compile(go, true); }

static void clean(void)
{
    if (system("rm -rf " AOT_FOLDER)) exit(5);
    folder_made(AOT_FOLDER);
    P->memory_mb = 900;
    P->holds = P->held = P->no_hold = 0;
}

int main(void)
{
    proc a, b, c, d;
    int i;
    P = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    setvbuf(stdout, NULL, _IOLBF, 0);

    puts("an app with no code yet, compiled, and opened after it");
    clean();
    c = begin(compile_next);
    CHECK(heard(&c) == 'h' && is("a" CODE, "none"));
    told(&c);
    CHECK(heard(&c) == 'r' && !P->holds);
    told(&c);
    CHECK(heard(&c) == 'p' && over(&c) == 0);
    CHECK(is("a" CODE, "new") && is("a.next/ready", "none") && is("a.next" CODE, "none"));
    a = begin(app_a);
    CHECK(heard(&a) == 'c');
    told(&a);
    CHECK(over(&a) == 0);

    puts("compiled while it runs: its own code stays until its next start");
    clean();
    put("a" CODE, "old");
    put("a" OWN, "what it ran");
    put("a/dalvik-cache/arm/base.own.txt", "the book");
    put("a/dalvik-cache/arm/base.used", "used");
    a = begin(app_a);
    CHECK(heard(&a) == 'c');
    c = begin(compile_next);
    CHECK(heard(&c) == 'h');
    CHECK(is("a.next" OWN, "what it ran") && is("a.next/dalvik-cache/arm/base.own.txt", "the book") && is("a.next/dalvik-cache/arm/base.used", "used"));
    told(&c);
    CHECK(heard(&c) == 'r');
    told(&c);
    CHECK(heard(&c) == 'l' && over(&c) == 0);
    CHECK(is("a" CODE, "old") && is("a.next" CODE, "new") && is("a.next/ready", ""));
    /* (Another process of the app's: it shares the old.) */
    b = begin(app_a);
    CHECK(heard(&b) == 'c' && is("a" CODE, "old"));
    told(&b);
    over(&b);
    told(&a);
    over(&a);
    a = begin(app_a);
    CHECK(heard(&a) == 'c' && is("a" CODE, "new") && is("a.next/ready", "none"));
    /* (What was there is the library's to take away.) */
    CHECK(system("ls -d " AOT_FOLDER "/work-* > /dev/null") == 0);
    told(&a);
    over(&a);

    puts("opened in the middle of its compile: it has the old at once, and the compile goes on after it");
    clean();
    put("a" CODE, "old");
    c = begin(compile_next);
    CHECK(heard(&c) == 'h');
    {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        a = begin(app_a);
        CHECK(heard(&a) == 'c' && is("a" CODE, "old"));
        clock_gettime(CLOCK_MONOTONIC, &t1);
        CHECK((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000 < 150);
    }
    d = begin(app_a_in_front);
    CHECK(heard(&d) == 'f');
    told(&c);
    usleep(500000);
    CHECK(P->held == 1);
    told(&d);
    over(&d);
    CHECK(heard(&c) == 'r' && !P->held && P->holds == 1);
    told(&c);
    CHECK(heard(&c) == 'l' && over(&c) == 0);
    told(&a);
    over(&a);
    CHECK(player_code_put("a") && is("a" CODE, "new") && !player_code_put("a"));

    puts("an app that holds its lock still while Megler is on the screen: not in the way then, and in the way once Megler is not");
    clean();
    a = begin(library_in_front);
    CHECK(heard(&a) == 'f');
    b = begin(app_b_in_front);
    CHECK(heard(&b) == 'f');
    c = begin(who_is_in_front);
    CHECK(heard(&c) == '-');
    told(&a);
    CHECK(over(&a) == 0);
    told(&c);
    CHECK(heard(&c) == 'b' && over(&c) == 0);
    told(&b);
    CHECK(heard(&b) == 'g');
    told(&b);
    over(&b);

    puts("another app in front: the compile stands still, and goes on");
    clean();
    c = begin(compile_next);
    CHECK(heard(&c) == 'h');
    b = begin(app_b_in_front);
    CHECK(heard(&b) == 'f');
    told(&c);
    usleep(700000);
    CHECK(P->held == 1 && is("a.suspended", ""));
    told(&b);
    CHECK(heard(&b) == 'g');
    CHECK(heard(&c) == 'r' && !P->held && is("a.suspended", "none"));
    told(&c);
    CHECK(heard(&c) == 'p' && over(&c) == 0);
    told(&b);
    over(&b);

    puts("and ends where the phone runs short of memory meanwhile, or has little to begin with, or it is asked to");
    for (i = 0; i < 4; i++) {
        clean();
        c = begin(compile_next);
        CHECK(heard(&c) == 'h');
        b = begin(app_b_in_front);
        CHECK(heard(&b) == 'f');
        if (i == 1) P->memory_mb = 300;
        if (i == 3) P->no_hold = 1;
        told(&c);
        usleep(400000);
        if (i == 0) { CHECK(P->held == 1); P->memory_mb = 390; }
        if (i == 2) { CHECK(P->held == 1); kill(c.pid, SIGTERM); }
        CHECK(heard(&c) == 'e' && over(&c) == 6 && !P->held);
        CHECK(is("a" CODE, "none") && is("a.next/ready", "none"));
        told(&b);
        told(&b);
        over(&b);
        /* (What it had done is there for the next, which takes the folder as it is.) */
        CHECK(is("a.next" CODE, "half"));
    }

    puts("in the app's own folder: not while it runs, and it gives way to the app itself");
    clean();
    put("a" CODE, "old");
    a = begin(app_a);
    CHECK(heard(&a) == 'c');
    c = begin(compile_in_place);
    CHECK(heard(&c) == 'n' && over(&c) == 3);
    told(&a);
    over(&a);
    c = begin(compile_in_place);
    CHECK(heard(&c) == 'h');
    d = begin(app_a_in_front);
    CHECK(heard(&d) == 'f');
    told(&c);
    CHECK(heard(&c) == 'e' && over(&c) == 6);
    a = begin(app_a);
    CHECK(heard(&a) == 'c');
    told(&a);
    over(&a);
    told(&d);
    over(&d);

    puts("two of one app: the second does not begin; and a compile that was killed leaves nothing in the way");
    clean();
    c = begin(compile_next);
    CHECK(heard(&c) == 'h');
    d = begin(compile_next);
    CHECK(heard(&d) == 'n' && over(&d) == 3);
    kill(c.pid, SIGKILL);
    over(&c);
    d = begin(compile_next);
    CHECK(heard(&d) == 'h');
    told(&d);
    CHECK(heard(&d) == 'r');
    told(&d);
    CHECK(heard(&d) == 'p' && over(&d) == 0 && is("a" CODE, "new"));

    puts("the code it has is brought to where other is made: the large by a second name, the marks copied; and what a compile had done that was cut off is kept while that is so");
    clean();
    large("a/dalvik-cache/arm/base.oat", 'o');
    put("a/dalvik-cache/arm/base.stamp", "of the old");
    for (i = 0; i < 3; i++) {
        char out[700];
        if (i == 2) large("a/dalvik-cache/arm/base.vdex", 'v');
        CHECK(player_code_next("a", false, out, sizeof(out)));
        CHECK(inode("a.next/dalvik-cache/arm/base.oat") == inode("a/dalvik-cache/arm/base.oat") && inode("a.next/dalvik-cache/arm/base.oat"));
        CHECK(inode("a.next/dalvik-cache/arm/base.stamp") != inode("a/dalvik-cache/arm/base.stamp"));
        CHECK(is("a.next/dalvik-cache/arm/base.stamp", i == 1 ? "begun" : "of the old"));
        CHECK(is("a.next/dalvik-cache/arm/base.before", i == 1 ? "half" : "none"));
        CHECK((inode("a.next/dalvik-cache/arm/base.vdex") != 0) == (i == 2));
        put("a.next/dalvik-cache/arm/base.stamp", "begun");
        put("a.next/dalvik-cache/arm/base.before", "half");
        CHECK(is("a/dalvik-cache/arm/base.stamp", "of the old"));
        close(g_code_lock);
    }
    /* (Made: the new in place of the old, whose bytes are as they were.) */
    {
        char p[700];
        snprintf(p, sizeof(p), AOT_FOLDER "/a.next/dalvik-cache/arm/base.oat");
        unlink(p);
        large("a.next/dalvik-cache/arm/base.oat", 'n');
        CHECK(got("a/dalvik-cache/arm/base.oat")[0] == 'o');
        CHECK(player_code_made("a"));
        CHECK(got("a/dalvik-cache/arm/base.oat")[0] == 'n' && is("a.next/from", "none") && is("a.next/ready", "none"));
    }

    puts("ended between the two moves of putting it in place");
    clean();
    put("a.next/ready", "");
    CHECK(!player_code_put("a") && is("a.next/ready", "none"));
    put("a" CODE, "old");
    put("a.next/ready", "");
    put("a.next" CODE, "new");
    if (system("mv " AOT_FOLDER "/a/dalvik-cache " AOT_FOLDER "/work-x")) return 4;
    CHECK(player_code_put("a") && is("a" CODE, "new"));

    printf("%d checks, %d failed\n", g_checks, g_failed);
    if (system("rm -rf " AOT_FOLDER)) return 5;
    return g_failed != 0;
}
