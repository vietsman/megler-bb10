/*
 * The folders whose listing is dear on QNX's file system: a name of more than 27 characters is kept in a block of 8 KB of its own, and listing a folder reads each of them.
 *
 *   longnames <folder> [least]        the folders below it with `least` (300) or more such names: how many, of how many, and how long this listing took
 *
 * Names are counted alone, none is shown but the folders'. (It lists everything below the folder once: as dear as what it looks for.)
 */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int g_least = 300;
static unsigned long long g_folders, g_names, g_long;

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static void walk(const char *path, int deep)
{
    const double t0 = now();
    DIR *d = opendir(path);
    struct dirent *e;
    char **sub = NULL;
    int n = 0, lng = 0, nsub = 0, i;
    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        n++;
        if (strlen(e->d_name) > 27) lng++;
        if (deep < 24) {
            sub = realloc(sub, (size_t)(nsub + 1) * sizeof(*sub));
            sub[nsub] = malloc(strlen(path) + strlen(e->d_name) + 2);
            sprintf(sub[nsub++], "%s/%s", path, e->d_name);
        }
    }
    closedir(d);
    g_folders++; g_names += n; g_long += lng;
    if (lng >= g_least) { printf("%6d long of %6d names, listed in %6.0f ms: %s\n", lng, n, now() - t0, path); fflush(stdout); }
    for (i = 0; i < nsub; i++) {
        struct stat s;
        if (lstat(sub[i], &s) == 0 && S_ISDIR(s.st_mode)) walk(sub[i], deep + 1);
        free(sub[i]);
    }
    free(sub);
}

int main(int n, char **v)
{
    if (n < 2) { fprintf(stderr, "longnames <folder> [least]\n"); return 2; }
    if (n > 2) g_least = atoi(v[2]);
    walk(v[1], 0);
    printf("%llu folders, %llu names, %llu of them long\n", g_folders, g_names, g_long);
    return 0;
}
