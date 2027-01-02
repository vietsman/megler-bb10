/*
 * Where a thread of another process is, from outside: its registers and the words of its stack that point into code, each with the file they are of and the place in
 * it, some times over. For a thread that keeps the processors from the others of its process, so that the process cannot say anything of itself.
 *
 *   stackof <the program's name or its pid> <a part of the thread's name, or its tid> [how many times, 5] [ms between, 100] [KB of the stack, 24] [a part of a file's name: all words into it, for ARM code whose pages are not said to be run]
 */
#include <devctl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/debug.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <unistd.h>

typedef struct { unsigned at, end, off, prot; char path[256]; } place;
static place *g_p;
static int g_n;

static int pid_of(const char *name)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    int pid = 0;
    while (d && (e = readdir(d)) != NULL) {
        struct { procfs_debuginfo i; char b[1024]; } x;
        char path[64];
        const int p = atoi(e->d_name);
        int fd;
        const char *s;
        if (p <= 1) continue;
        snprintf(path, sizeof(path), "/proc/%d/as", p);
        if ((fd = open(path, O_RDONLY)) < 0) continue;
        memset(&x, 0, sizeof(x));
        if (devctl(fd, DCMD_PROC_MAPDEBUG_BASE, &x, sizeof(x), 0) == EOK) {
            s = strrchr(x.i.path, '/');
            if (!strcmp(s ? s + 1 : x.i.path, name) && (!pid || p < pid)) pid = p;
        }
        close(fd);
    }
    if (d) closedir(d);
    return pid;
}

/* The process's mappings that hold code (/proc/<pid>/pmap: vaddr,size,flags,prot,maxprot,dev,ino,offset,rsv,guardsize,refcnt,mapcnt,path). */
static void places(int pid)
{
    char path[64], line[1200];
    FILE *f;
    snprintf(path, sizeof(path), "/proc/%d/pmap", pid);
    f = fopen(path, "r");
    if (!f) return;
    g_p = (place *)calloc(20000, sizeof(*g_p));
    while (fgets(line, sizeof(line), f) && g_n < 20000) {
        unsigned long long v[12];
        char *s = line, *e;
        int i;
        for (i = 0; i < 12; i++) {
            v[i] = strtoull(s, &e, 16);
            if (e == s || *e != ',') break;
            s = e + 1;
        }
        if (i < 12) continue;
        s[strcspn(s, "\r\n")] = 0;
        g_p[g_n].at = (unsigned)v[0];
        g_p[g_n].end = (unsigned)(v[0] + v[1]);
        g_p[g_n].prot = (unsigned)v[3];
        g_p[g_n].off = (unsigned)v[7];
        snprintf(g_p[g_n].path, sizeof(g_p[g_n].path), "%s", strlen(s) > 250 ? s + strlen(s) - 250 : s);
        g_n++;
    }
    fclose(f);
}

static const place *place_of(unsigned a)
{
    int i;
    for (i = 0; i < g_n; i++) if (a >= g_p[i].at && a < g_p[i].end) return &g_p[i];
    return NULL;
}

static void say(const char *what, unsigned a)
{
    const place *p = place_of(a & ~1u);
    printf("  %-8s %08x  +%x %s%s\n", what, a, p ? (a & ~1u) - p->at + p->off : 0, p ? p->path : "?", p && !(p->prot & 4) ? " (not said to be run)" : "");
}

int main(int argc, char **argv)
{
    const int times = argc > 3 ? atoi(argv[3]) : 5, ms = argc > 4 ? atoi(argv[4]) : 100, kb = argc > 5 ? atoi(argv[5]) : 24;
    int pid = argc > 1 ? atoi(argv[1]) : 0, fd, tid = argc > 2 ? atoi(argv[2]) : 0, k, i;
    char path[64];
    unsigned *w = (unsigned *)malloc((size_t)kb * 1024);
    if (argc < 3) return 1;
    if (!pid) pid = pid_of(argv[1]);
    snprintf(path, sizeof(path), "/proc/%d/as", pid);
    fd = open(path, O_RDWR);
    if (fd < 0) { printf("no process %s\n", argv[1]); return 1; }
    if (!tid) {
        procfs_status st;
        memset(&st, 0, sizeof(st));
        for (st.tid = 1; devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof(st), 0) == EOK; st.tid++) {
            struct { struct _thread_name n; char b[128]; } nm;
            memset(&nm, 0, sizeof(nm));
            nm.n.new_name_len = -1;
            nm.n.name_buf_len = sizeof(nm.b);
            if (ThreadCtlExt(pid, st.tid, _NTO_TCTL_NAME, &nm) != -1 && strstr(nm.n.name_buf, argv[2])) { tid = st.tid; printf("thread %d is %s\n", tid, nm.n.name_buf); break; }
        }
    }
    if (!tid) { printf("no thread %s\n", argv[2]); return 1; }
    places(pid);
    for (k = 0; k < times; k++) {
        procfs_status st;
        procfs_greg g;
        pthread_t t = tid;
        int got = 0;
        memset(&g, 0, sizeof(g));
        if (devctl(fd, DCMD_PROC_STOP, &st, sizeof(st), 0) != EOK) { printf("not stopped: %s\n", strerror(errno)); return 1; }
        if (devctl(fd, DCMD_PROC_CURTHREAD, &t, sizeof(t), 0) == EOK && devctl(fd, DCMD_PROC_GETGREG, &g, sizeof(g), 0) == EOK) {
            const unsigned sp = g.arm.gpr[13];
            for (got = 0; got < kb * 1024; got += 64) {
                if (lseek(fd, (off_t)(sp + got), SEEK_SET) < 0 || read(fd, (char *)w + got, 64) != 64) break;
            }
        }
        {
            procfs_run r;
            memset(&r, 0, sizeof(r));
            devctl(fd, DCMD_PROC_RUN, &r, sizeof(r), 0);
        }
        printf("== %d\n", k);
        say("pc", g.arm.gpr[15] | ((g.arm.spsr >> 5) & 1));
        say("lr", g.arm.gpr[14]);
        for (i = 0; i < got / 4; i++) {
            const place *p;
            char at[16];
            if (w[i] < 0x10000) continue;
            p = place_of(w[i] & ~1u);
            /* (Code whose pages the app opened one by one is not said to be run by its mapping: a return into it has its lowest bit set.) */
            if (!p || !((p->prot & 4) || (argc > 6 && strstr(p->path, argv[6])) || ((w[i] & 1) && (strstr(p->path, "classes.") || strstr(p->path, ".odex") || strstr(p->path, ".oat") || strstr(p->path, ".so"))))) continue;
            snprintf(at, sizeof(at), "sp+%x", i * 4);
            say(at, w[i]);
        }
        usleep(ms * 1000);
    }
    return 0;
}
