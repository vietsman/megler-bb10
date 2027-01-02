/*
 * What the making of a file costs on QNX's file system: with a short name, and with one of more than 27 characters, which has a block of its own in a file of such names that the file system
 * looks through for a free one.
 *
 *   newfile <folder> [files = 12] [ms between them = 1000] [remove|-] [long|rename]
 *
 * The folder's file system's inodes, all and free; then a file made at a time: how long it took, its inode's number, and how many blocks the disk was asked for meanwhile. `remove` as the fourth word:
 * each is taken away at once (the next may have its inode); without it all of them at the end. `long`: names of 44 characters. `rename`: made with a short one, and what is timed is its rename to a long one.
 */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dcmd_blk.h>
#include <sys/fs_stats.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

int main(int n, char **v)
{
    const int files = n > 2 ? atoi(v[2]) : 12, gap = n > 3 ? atoi(v[3]) : 1000, away = n > 4 && !strcmp(v[4], "remove");
    struct statvfs f;
    struct fs_stats a, b;
    const int lng = n > 5 && !strcmp(v[5], "long"), ren = n > 5 && !strcmp(v[5], "rename");
    char p[700], q[700];
    int i, disk, fd;
    if (n < 2) return 2;
    if (statvfs(v[1], &f)) { perror(v[1]); return 1; }
    printf("blocks of %lu bytes; %llu inodes, %llu of them free: %llu in use\n", (unsigned long)f.f_bsize, (unsigned long long)f.f_files, (unsigned long long)f.f_ffree, (unsigned long long)(f.f_files - f.f_ffree));
    disk = open("/dev/emmc/user0", O_RDONLY);
    for (i = 0; i < files; i++) {
        struct stat s;
        double t;
        snprintf(p, sizeof(p), lng ? "%s/newfile-of-more-than-twenty-seven-letters-%d" : "%s/newfile-%d", v[1], i);
        snprintf(q, sizeof(q), "%s/newfile-of-more-than-twenty-seven-letters-%d", v[1], i);
        if (ren && (fd = open(p, O_WRONLY | O_CREAT | O_EXCL, 0600)) >= 0) close(fd);
        memset(&a, 0, sizeof(a)); b = a; memset(&s, 0, sizeof(s));
        devctl(disk, DCMD_FSYS_STATISTICS, &a, sizeof(a), NULL);
        t = ms();
        fd = ren ? rename(p, q) : open(p, O_WRONLY | O_CREAT | O_EXCL, 0600);
        t = ms() - t;
        if (ren && fd == 0) { snprintf(p, sizeof(p), "%s", q); fd = open(p, O_RDONLY); }
        devctl(disk, DCMD_FSYS_STATISTICS, &b, sizeof(b), NULL);
        if (fd < 0) { perror(p); break; }
        fstat(fd, &s);
        close(fd);
        printf("%3d: %7.1f ms, inode %llu, the disk read %llu times, %llu KB\n", i, t, (unsigned long long)s.st_ino, (unsigned long long)(b.s_buf_rphys - a.s_buf_rphys), (unsigned long long)(b.s_buf_rphys_bytes - a.s_buf_rphys_bytes) / 1024);
        fflush(stdout);
        if (away) unlink(p);
        usleep((useconds_t)gap * 1000);
    }
    if (!away) while (i-- > 0) { snprintf(p, sizeof(p), lng || ren ? "%s/newfile-of-more-than-twenty-seven-letters-%d" : "%s/newfile-%d", v[1], i); unlink(p); }
    return 0;
}
