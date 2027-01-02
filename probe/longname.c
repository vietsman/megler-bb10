/*
 * When QNX's file system looks through its file of long names (more than 27 characters, a block each) for a free one. newfile.c: one empty file with such a name was 7.4 s, 5,887 reads, 47 MB, and
 * everything that makes, opens or renames a file waited.
 *
 *   longname <folder> <steps>         each letter a step, 300 ms apart: c a file made, with a long name; s with a short one; r the oldest of them removed; R the newest removed; m a short one renamed to
 *                                     a long name; k a file with a long name that stays when this ends (a free place taken for good); o the newest renamed over the oldest (both long); w eleven seconds waited (a snapshot has passed)
 *
 * Each step with its time, the disk's reads, and how many blocks' places the file system looked up (a search is thousands, in memory or not). Everything of its own is removed at the end.
 */
#include <devctl.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dcmd_blk.h>
#include <sys/fs_stats.h>
#include <time.h>
#include <unistd.h>

static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static char g_name[4096][80];

int main(int n, char **v)
{
    int first = 0, last = 0, i, disk, here, fd, serial = 0;
    char p[800], q[800];
    if (n < 3 || strlen(v[2]) > 4000) return 2;
    disk = open("/dev/emmc/user0", O_RDONLY);
    here = open(v[1], O_RDONLY);
    for (i = 0; v[2][i]; i++) {
        struct fs_stats a, b, c, d;
        double t;
        memset(&a, 0, sizeof(a)); b = c = d = a;
        if (v[2][i] == 'w') { printf("   -- eleven seconds\n"); fflush(stdout); sleep(11); continue; }
        if (v[2][i] == 'm') { snprintf(q, sizeof(q), "%s/short-%d", v[1], serial); if ((fd = open(q, O_WRONLY | O_CREAT, 0600)) >= 0) close(fd); }
        devctl(disk, DCMD_FSYS_STATISTICS, &a, sizeof(a), NULL);
        devctl(here, DCMD_FSYS_STATISTICS, &c, sizeof(c), NULL);
        t = ms();
        switch (v[2][i]) {
        case 'c': case 's': case 'm':
            snprintf(g_name[last], sizeof(g_name[last]), v[2][i] == 's' ? "short-%d" : "a-name-of-more-than-twenty-seven-letters-%d", serial++);
            snprintf(p, sizeof(p), "%s/%s", v[1], g_name[last++]);
            if (v[2][i] == 'm') { if (rename(q, p)) perror(p); }
            else if ((fd = open(p, O_WRONLY | O_CREAT | O_EXCL, 0600)) < 0) perror(p);
            else close(fd);
            break;
        case 'k': snprintf(p, sizeof(p), "%s/kept-a-name-of-more-than-twenty-seven-letters-%ld-%d", v[1], (long)getpid(), i); if ((fd = open(p, O_WRONLY | O_CREAT | O_EXCL, 0600)) < 0) perror(p); else close(fd); break;
        case 'r': if (first < last) { snprintf(p, sizeof(p), "%s/%s", v[1], g_name[first++]); unlink(p); } break;
        case 'R': if (first < last) { snprintf(p, sizeof(p), "%s/%s", v[1], g_name[--last]); unlink(p); } break;
        case 'o': if (first + 1 < last) { snprintf(q, sizeof(q), "%s/%s", v[1], g_name[--last]); snprintf(p, sizeof(p), "%s/%s", v[1], g_name[first]); rename(q, p); } break;
        default: return 2;
        }
        t = ms() - t;
        devctl(here, DCMD_FSYS_STATISTICS, &d, sizeof(d), NULL);
        devctl(disk, DCMD_FSYS_STATISTICS, &b, sizeof(b), NULL);
        printf("%3d %c %8.1f ms, %5llu reads, %6llu places%s\n", i, v[2][i], t, (unsigned long long)(b.s_buf_rphys - a.s_buf_rphys), (unsigned long long)(d.s_map_hits - c.s_map_hits),
               d.s_map_hits - c.s_map_hits > 1000 ? "   <== a search" : "");
        fflush(stdout);
        usleep(300000);
    }
    while (first < last) { snprintf(p, sizeof(p), "%s/%s", v[1], g_name[first++]); unlink(p); }
    return 0;
}
