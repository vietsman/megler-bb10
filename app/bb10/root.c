/*
 * A shell script run as root. The rooted phone (AutoRoot, docs/ROOT-LEAP.md, /var/rootdata/use.root) has BB10's own
 * helpers that read commands from their input and run them as another user -- __root for root among them -- of which an
 * app may run some; which are there and which work from an app's sandbox is the phone's to say, so each is tried in turn,
 * a script's answer known by the marker it prints last. A process that is root already (over SSH) runs the script itself.
 */
#include "root.h"

#include <errno.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
void player_log(const char *fmt, ...);

const char *const ROOT_HELPERS[] = { "/base/bin/__root", "/usr/bin/__root", "/bin/__root", "/var/rootdata/__root",
                                           "/base/bin/u_root", "/usr/bin/u_root", "/bin/u_root", "/var/rootdata/u_root", NULL };

static int run_with_input(const char *program, char *const argv[], const char *input, char *out, size_t cap)
{
    int in[2], outp[2], status = -1;
    pid_t pid;
    posix_spawn_file_actions_t fa;
    size_t got = 0;
    if (pipe(in) != 0) return -1;
    if (pipe(outp) != 0) { close(in[0]); close(in[1]); return -1; }
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, in[0], 0);
    posix_spawn_file_actions_adddup2(&fa, outp[1], 1);
    posix_spawn_file_actions_adddup2(&fa, outp[1], 2);
    posix_spawn_file_actions_addclose(&fa, in[1]);
    posix_spawn_file_actions_addclose(&fa, outp[0]);
    if (posix_spawn(&pid, program, &fa, NULL, argv, environ) != 0) {
        posix_spawn_file_actions_destroy(&fa);
        close(in[0]); close(in[1]); close(outp[0]); close(outp[1]);
        return -1;
    }
    posix_spawn_file_actions_destroy(&fa);
    close(in[0]);
    close(outp[1]);
    if (input) {
        size_t n = strlen(input);
        if (write(in[1], input, n) != (ssize_t)n) { /* the helper ended early: what it said tells */ }
    }
    close(in[1]);
    for (;;) {
        char tmp[1024];
        ssize_t n = read(outp[0], tmp, sizeof(tmp));
        if (n <= 0) break;
        if (out && got + 1 < cap) {
            size_t take = (size_t)n < cap - 1 - got ? (size_t)n : cap - 1 - got;
            memcpy(out + got, tmp, take);
            got += take;
        }
    }
    if (out) out[got] = 0;
    close(outp[0]);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return status;
}

#define ROOT_MARK "MEGLER-ROOT-DONE"

/* Runs `script` as root; its output (marker taken away) in `out`. Which way worked in *how ("self", a helper's path). */
bool root_run(const char *script, char *out, size_t cap, const char **how)
{
    static char text[8192];
    char *full;
    int i;
    size_t n = strlen(script) + 128;
    full = (char *)malloc(n);
    snprintf(full, n, "%s\necho %s\nexit\n", script, ROOT_MARK);
    if (geteuid() == 0) {
        char *const argv[] = { "sh", NULL };
        run_with_input("/bin/sh", argv, full, text, sizeof(text));
        if (strstr(text, ROOT_MARK)) {
            *strstr(text, ROOT_MARK) = 0;
            if (out) snprintf(out, cap, "%s", text);
            if (how) *how = "self";
            free(full);
            return true;
        }
    }
    for (i = 0; ROOT_HELPERS[i]; i++) {
        char *const argv[] = { (char *)ROOT_HELPERS[i], NULL };
        if (access(ROOT_HELPERS[i], X_OK) != 0) continue;
        run_with_input(ROOT_HELPERS[i], argv, full, text, sizeof(text));
        if (strstr(text, ROOT_MARK)) {
            *strstr(text, ROOT_MARK) = 0;
            if (out) snprintf(out, cap, "%s", text);
            if (how) *how = ROOT_HELPERS[i];
            free(full);
            return true;
        }
        player_log("root: %s did not run the script: %.300s", ROOT_HELPERS[i], text);
    }
    free(full);
    if (out) snprintf(out, cap, "no way to root: none of BB10's root helpers ran a script for this process (uid %d)", (int)getuid());
    if (how) *how = NULL;
    return false;
}
