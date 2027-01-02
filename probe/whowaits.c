/*
 * Who waits for what in a process while the phone's storage stands still: pidin stands still itself then, as its own pages and the shell's come from there. This one is in memory
 * before, asks the system alone (/proc/<pid>/as, opened before), and writes what it saw at the end.
 *
 *   whowaits <pid> <seconds> [ms between the looks]          (0 for the pid: every process there is)
 *
 * For each look: a thread that waits for a page (however short: one that reads a whole file through a view is seen so, its address going up), with the address and what is mapped
 * there; one that has waited 150 ms or more for another process' answer, with the place in the code; and the process manager's own threads that wait for the file system's answer.
 */
#include <devctl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iomsg.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>
#include <time.h>
#include <unistd.h>

#define MOST (4u << 20)
static int g_all, g_disk;                /* (every process: whoever asks the file system or the process manager, however short) */
static char *g_out;
static size_t g_at;

static void say(const char *f, ...)
{
    va_list a;
    if (g_at > MOST - 600) return;
    va_start(a, f);
    g_at += (size_t)vsnprintf(g_out + g_at, 600, f, a);
    va_end(a);
}

static void place(int fd, unsigned long long at, char *out, size_t size)
{
    struct { procfs_debuginfo i; char more[PATH_MAX]; } m;
    memset(&m, 0, sizeof(m));
    m.i.vaddr = at;
    if (!at || devctl(fd, DCMD_PROC_MAPDEBUG, &m, sizeof(m), NULL) != EOK) { snprintf(out, size, "%llx", at); return; }
    { const char *n = strrchr(m.i.path, '/'); snprintf(out, size, "%llx %s+%llx", at, n ? n + 1 : m.i.path, at - m.i.vaddr); }
}

/* The name its program gave a thread, and the words of its stack that are addresses in the program itself (for addr2line): who called, and for what. */
static void stack(int fd, int tid, unsigned long long sp, unsigned long long base, const char *when)
{
    struct { procfs_threadctl c; char more[128]; } t;
    unsigned words[1024];
    int i, n, said = 0;
    memset(&t, 0, sizeof(t));
    t.c.cmd = _NTO_TCTL_NAME;
    t.c.tid = tid;
    { struct _thread_name *w = (struct _thread_name *)t.c.data; w->new_name_len = -1; w->name_buf_len = 100; }
    say("%s     thread %d", when, tid);
    if (devctl(fd, DCMD_PROC_THREADCTL, &t, sizeof(t), NULL) == EOK) say(" \"%s\"", ((struct _thread_name *)t.c.data)->name_buf);
    if (!base || lseek64(fd, (off64_t)sp, SEEK_SET) < 0 || (n = read(fd, words, sizeof(words))) <= 0) { say(" (its stack could not be read)\n"); return; }
    for (i = 0; i < n / 4 && said < 30; i++) if (words[i] >= base && words[i] < base + 0xA00000) { say(" %x", words[i]); said++; }
    say("\n");
}

/* What a thread that waits for an answer has asked: the message itself, from its memory -- its kind (sys/iomsg.h), for a connect how and the path, and for the rest the first words. */
static void asked(int fd, int tid, const char *when)
{
    procfs_greg r;
    unsigned iov[2], at, size;
    union { unsigned char b[440]; unsigned short h[220]; unsigned w[110]; } m;
    int n, i;
    pthread_t t = tid;
    memset(&r, 0, sizeof(r));
    memset(&m, 0, sizeof(m));
    if (devctl(fd, DCMD_PROC_CURTHREAD, &t, sizeof(t), NULL) != EOK || devctl(fd, DCMD_PROC_GETGREG, &r, sizeof(r), NULL) != EOK) { say("%s     (its registers could not be read)\n", when); return; }
    at = r.arm.gpr[1];
    size = r.arm.gpr[2];
    if (size && size < 12 && lseek64(fd, (off64_t)at, SEEK_SET) >= 0 && read(fd, iov, sizeof(iov)) == sizeof(iov)) { at = iov[0]; size = iov[1]; }     /* (parts) */
    n = lseek64(fd, (off64_t)at, SEEK_SET) >= 0 ? read(fd, &m, size && size < sizeof(m) - 1 ? size : sizeof(m) - 1) : -1;
    if (n < 4) { say("%s     (its message could not be read: %x, %u)\n", when, at, size); return; }
    say("%s     asks: kernel call %u, coid %x, message %03x.%u of %u bytes, lr %x", when, (unsigned)r.arm.gpr[12], (unsigned)r.arm.gpr[0], m.h[0], m.h[1], size, (unsigned)r.arm.gpr[14]);
    if (m.h[0] == 0x100) {
        const struct _io_connect *c = (const struct _io_connect *)m.b;
        say(" connect, ioflag %x, mode %x, path '%.300s'\n", (unsigned)c->ioflag, (unsigned)c->mode, c->path);
        return;
    }
    for (i = 0; i < 10 && i * 4 < n; i++) say(" %x", m.w[i]);
    say("\n");
}

static void look(int fd, int pid, const char *who, unsigned long long base, const char *when)
{
    procfs_status s;
    int tid;
    for (tid = 1; tid < 400; tid++) {
        char ip[200], page[200];
        memset(&s, 0, sizeof(s));
        s.tid = tid;
        if (devctl(fd, DCMD_PROC_TIDSTATUS, &s, sizeof(s), NULL) != EOK) break;
        tid = s.tid;
        if (s.state != STATE_WAITPAGE && s.state != STATE_REPLY) continue;
        if (s.state == STATE_REPLY && pid != 1 && (g_all ? g_disk != s.blocked.connect.pid && s.blocked.connect.pid != 1 : s.nsec_since_block < 150000000ull)) continue;
        if (s.state == STATE_REPLY && pid == 1 && s.blocked.connect.pid == 1) continue;
        if (pid == 1) { say("%s  manager %d REPLY pid %d, %llu ms\n", when, tid, (int)s.blocked.connect.pid, s.nsec_since_block / 1000000); continue; }
        if (s.state == STATE_REPLY && s.nsec_since_block > 20000000000ull) continue;
        place(fd, s.ip, ip, sizeof(ip));
        if (s.state == STATE_WAITPAGE) {
            place(fd, s.blocked.waitpage.vaddr, page, sizeof(page));
            say("%s  %s %d prio %d PAGE of %s (pid %d), at %s, %llu ms\n", when, who, tid, s.priority, page, (int)s.blocked.waitpage.pid, ip, s.nsec_since_block / 1000000);
        } else say("%s  %s %d prio %d REPLY pid %d, at %s, %llu ms\n", when, who, tid, s.priority, (int)s.blocked.connect.pid, ip, s.nsec_since_block / 1000000);
        if (s.nsec_since_block > 600000000ull && s.nsec_since_block < 900000000ull && s.blocked.connect.pid != 1) { stack(fd, tid, s.sp, base, when); asked(fd, tid, when); }
    }
}

#define PROCESSES 400
static struct { int fd, pid; unsigned long long base; char name[40]; } g_p[PROCESSES];
static int g_np;

static void process_add(int pid)
{
    struct { procfs_debuginfo i; char more[PATH_MAX]; } m;
    char path[64];
    const char *n;
    int fd;
    snprintf(path, sizeof(path), "/proc/%d/as", pid);
    if (g_np == PROCESSES || (fd = open(path, O_RDONLY)) < 0) return;
    memset(&m, 0, sizeof(m));
    if (pid != 1) devctl(fd, DCMD_PROC_MAPDEBUG_BASE, &m, sizeof(m), NULL);
    n = strrchr(m.i.path, '/');
    g_p[g_np].fd = fd;
    g_p[g_np].pid = pid;
    g_p[g_np].base = m.i.vaddr;
    snprintf(g_p[g_np].name, sizeof(g_p[g_np].name), "%.24s/%d", n ? n + 1 : m.i.path, pid);
    g_np++;
}

int main(int n, char **v)
{
    const int pid = n > 1 ? atoi(v[1]) : -1, secs = n > 2 ? atoi(v[2]) : 30, gap = n > 3 ? atoi(v[3]) : 250;
    struct timespec began;
    int i, k;
    if (pid < 0) { fprintf(stderr, "whowaits <pid or 0> <seconds> [ms]\n"); return 2; }
    g_all = !pid;
    { int fd = open("/accounts/1000", O_RDONLY); struct _server_info si; if (fd >= 0 && ConnectServerInfo(0, fd, &si) == fd) g_disk = si.pid; }
    process_add(1);
    if (pid) process_add(pid);
    else {
        DIR *d = opendir("/proc");
        struct dirent *e;
        while (d && (e = readdir(d)) != NULL) if (atoi(e->d_name) > 1 && atoi(e->d_name) != getpid()) process_add(atoi(e->d_name));
    }
    if (g_np < 2) { fprintf(stderr, "no such process\n"); return 1; }
    g_out = mmap(NULL, MOST, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (g_out == MAP_FAILED) return 1;
    mlockall(MCL_CURRENT);
    clock_gettime(CLOCK_MONOTONIC, &began);
    for (i = 0; ; i++) {
        struct timespec t;
        struct tm m;
        char when[32];
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (t.tv_sec - began.tv_sec >= secs) break;
        clock_gettime(CLOCK_REALTIME, &t);
        localtime_r(&t.tv_sec, &m);
        snprintf(when, sizeof(when), "%02d:%02d:%02d.%03d", m.tm_hour, m.tm_min, m.tm_sec, (int)(t.tv_nsec / 1000000));
        for (k = 0; k < g_np; k++) look(g_p[k].fd, g_p[k].pid, g_p[k].name, g_p[k].base, when);
        usleep((useconds_t)gap * 1000);
    }
    fwrite(g_out, 1, g_at, stdout);
    return 0;
}
