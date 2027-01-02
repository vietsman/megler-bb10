/*
 * What it costs to ask QNX's file system how much room it has (statvfs), and what else waits meanwhile: the answer has the number of free inodes in it.
 *
 *   freespace <path> [times = 3] [ms between = 300]
 *
 * For each: how long it took, how many blocks the disk was asked for meanwhile; and the longest open() of another thread's, one each 20 ms, while it was under way.
 */
#include <devctl.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dcmd_blk.h>
#include <sys/fs_stats.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static volatile double g_longest;
static const char *g_path;

static void *opens(void *arg)
{
    (void)arg;
    for (;;) {
        const double t = ms();
        const int fd = open(g_path, O_RDONLY);
        const double took = ms() - t;
        if (fd >= 0) close(fd);
        if (took > g_longest) g_longest = took;
        usleep(20000);
    }
    return NULL;
}

int main(int n, char **v)
{
    const int times = n > 2 ? atoi(v[2]) : 3, gap = n > 3 ? atoi(v[3]) : 300;
    const int disk = open("/dev/emmc/user0", O_RDONLY);
    pthread_t t;
    int i;
    if (n < 2) return 2;
    g_path = v[1];
    pthread_create(&t, NULL, opens, NULL);
    usleep(200000);
    for (i = 0; i < times; i++) {
        struct statvfs f;
        struct fs_stats a, b;
        double took;
        memset(&a, 0, sizeof(a)); b = a;
        devctl(disk, DCMD_FSYS_STATISTICS, &a, sizeof(a), NULL);
        g_longest = 0;
        took = ms();
        if (statvfs(v[1], &f)) { perror(v[1]); return 1; }
        took = ms() - took;
        usleep(50000);
        devctl(disk, DCMD_FSYS_STATISTICS, &b, sizeof(b), NULL);
        printf("%d: %7.1f ms; the disk read %llu times, %llu KB; the longest open beside it %.1f ms (%llu of %llu inodes free)\n", i, took, (unsigned long long)(b.s_buf_rphys - a.s_buf_rphys),
               (unsigned long long)(b.s_buf_rphys_bytes - a.s_buf_rphys_bytes) / 1024, g_longest, (unsigned long long)f.f_ffree, (unsigned long long)f.f_files);
        fflush(stdout);
        usleep((useconds_t)gap * 1000);
    }
    return 0;
}
