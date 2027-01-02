/*
 * Who waits for the phone's storage, and when: a small file of its own opened, written and put in another's place every 20 ms in a folder of the same file system, each call that took long said
 * with the time of day, and what the file system counted in each second that had one (physical reads and writes, and its snapshots). fsstall <a folder to work in> <seconds> [say from ms: 80] [every second too]; 0 ms: the counters alone
 */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dcmd_blk.h>
#include <sys/fs_stats.h>
#include <time.h>
#include <unistd.h>

static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static void day(char *out, size_t n) { struct timespec t; struct tm l; clock_gettime(CLOCK_REALTIME, &t); localtime_r(&t.tv_sec, &l); snprintf(out, n, "%02d:%02d:%02d.%03d", l.tm_hour, l.tm_min, l.tm_sec, (int)(t.tv_nsec / 1000000)); }

/* RAISE=<priority> in the environment: each call made at that one, and the rest as the process was begun. */
static int g_raise, g_own;
static void at(int priority) { struct sched_param q; if (!g_raise) return; memset(&q, 0, sizeof(q)); q.sched_priority = priority; pthread_setschedparam(pthread_self(), SCHED_RR, &q); }

int main(int argc, char **argv)
{
    char a[600], b[600], when[32];
    struct fs_stats s0, s1, d0, d1;
    const double most = argc > 3 ? atof(argv[3]) : 80, end = ms() + (argc > 2 ? atof(argv[2]) : 30) * 1000;
    double sum[4] = { 0 }, top[4] = { 0 }, second, late_up = 0, top_up = 0;   /* (and how late a sleep of 20 ms ended: the processor's queue) */
    unsigned n_up = 0;
    unsigned n = 0, late[4] = { 0 };
    int fd, k, looks, disk, said = 0;
    static const char *const what[4] = { "open", "create", "write", "rename" };
    struct sched_param own;
    int policy, gap;
    if (argc < 2) return 2;
    pthread_getschedparam(pthread_self(), &policy, &own);
    g_own = own.sched_priority;
    gap = getenv("GAP") ? atoi(getenv("GAP")) : 20;                                           /* (GAP=<ms>: between two rounds, for fewer files of its own) */
    g_raise = getenv("RAISE") ? atoi(getenv("RAISE")) : 0;
    snprintf(a, sizeof(a), "%s/stall-a", argv[1]);
    snprintf(b, sizeof(b), "%s/stall-b", argv[1]);
    if ((fd = open(b, O_RDWR | O_CREAT, 0600)) < 0) { perror(b); return 1; }
    looks = open(argv[1], O_RDONLY);
    disk = open("/dev/emmc/user0", O_RDONLY);          /* (what was read and written for all: the device's own count) */
    memset(&d0, 0, sizeof(d0));
    devctl(disk, DCMD_FSYS_STATISTICS, &d0, sizeof(d0), NULL);
    close(fd);
    memset(&s0, 0, sizeof(s0));
    if (devctl(looks, DCMD_FSYS_STATISTICS, &s0, sizeof(s0), NULL) != EOK) printf("no statistics of the file system\n");
    second = ms();
    while (ms() < end) {
        double t[5];
        if (most <= 0) {                     /* (The counters alone: what others do with no file of this one's.) */
            usleep(200000);
            said = 1;
            goto counts;
        }
        t[0] = ms();
        at(g_raise);
        fd = open(b, O_RDONLY);
        if (fd >= 0) close(fd);
        at(g_own);
        t[1] = ms();
        at(g_raise);
        fd = open(a, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        at(g_own);
        t[2] = ms();
        at(g_raise);
        if (fd >= 0) { if (write(fd, when, sizeof(when)) < 0) perror("write"); close(fd); }
        at(g_own);
        t[3] = ms();
        at(g_raise);
        rename(a, b);
        at(g_own);
        t[4] = ms();
        n++;
        for (k = 0; k < 4; k++) {
            const double d = t[k + 1] - t[k];
            sum[k] += d;
            if (d > top[k]) top[k] = d;
            if (d < most) continue;
            late[k]++;
            said = 1;
            day(when, sizeof(when));
            printf("%s %s took %.0f ms\n", when, what[k], d);
        }
counts:
        if (ms() - second >= 1000) {
            if (devctl(looks, DCMD_FSYS_STATISTICS, &s1, sizeof(s1), NULL) == EOK) {
#define OF(x) (unsigned long long)(s1.x - s0.x)
                if (said || argc > 4)
                    {
#define ON(x) (unsigned long long)(d1.x - d0.x)
                        day(when, sizeof(when));
                        if (devctl(disk, DCMD_FSYS_STATISTICS, &d1, sizeof(d1), NULL) != EOK) d1 = d0;
                        printf("    %s: the disk read %llu times, %llu KB (%llu KB ahead), wrote %llu, %llu KB; opens %llu, made %llu, renamed %llu, removed %llu, cut %llu, sync %llu, periodic %llu; read() %llu times, %llu KB, write() %llu, %llu KB\n", when,
                               ON(s_buf_rphys), ON(s_buf_rphys_bytes) / 1024, ON(s_buf_readahead_bytes) / 1024, ON(s_buf_wphys), ON(s_buf_wphys_bytes) / 1024, OF(s_syscall_open), OF(s_syscall_create),
                               OF(s_syscall_rename), OF(s_syscall_unlink), OF(s_syscall_trunc), OF(s_syscall_sync), OF(s_vfs_periodic), OF(s_syscall_read), OF(s_syscall_read_bytes) / 1024,
                               OF(s_syscall_write), OF(s_syscall_write_bytes) / 1024);
                        if (getenv("EACH")) {          /* (EACH=1: every one of its counts that changed, by its place in struct fs_stats) */
                            const uint64_t *x = &s1.s_buf_rphys, *y = &s0.s_buf_rphys;
                            const int last = (int)(&s1.s_spare[0] - &s1.s_buf_rphys);
                            int i;
                            printf("        ");
                            for (i = 0; i < last; i++) if (x[i] != y[i]) printf(" %d:%lld", i, (long long)(x[i] - y[i]));
                            printf("\n");
                        }
                        d0 = d1;
                    }
                s0 = s1;
            }
            second = ms();
            said = 0;
            fflush(stdout);
        }
        if (most > 0) {
            const double from = ms();
            usleep((unsigned)gap * 1000);
            late_up += ms() - from - gap, n_up++;
            if (ms() - from - gap > top_up) top_up = ms() - from - gap;
        }
    }
    for (k = 0; k < 4 && n; k++) printf("%-7s %5.1f ms on average, %6.0f at the most, %u of %u over %.0f\n", what[k], sum[k] / n, top[k], late[k], n, most);
    if (n_up) printf("%-7s %5.1f ms on average, %6.0f at the most\n", "awake", late_up / n_up, top_up);
    unlink(a);
    unlink(b);
    return 0;
}
