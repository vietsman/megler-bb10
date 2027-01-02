/*
 * Whether a program that root started as the user 100 (push.c, start_script: __root, then `on -u 100:...`) can become root again, and whether it cannot once it has given that up (procmgr_ability).
 * Nothing is done as root: the ids are said, and it ends. Give it "drop" for the second.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    int r;
    printf("uid %d euid %d gid %d", (int)getuid(), (int)geteuid(), (int)getgid());
    if (argc > 1 && !strcmp(argv[1], "drop")) {
        const unsigned no = PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK;
        r = procmgr_ability(0, no | PROCMGR_AID_SETUID, no | PROCMGR_AID_SETGID, no | PROCMGR_AID_SPAWN_SETUID, no | PROCMGR_AID_SPAWN_SETGID, PROCMGR_AID_EOL);
        printf("; given up: %d (%s)", r, r ? strerror(r) : "done");
    }
    errno = 0;
    r = seteuid(0);
    printf("; seteuid(0): %d (%s), euid %d", r, r ? strerror(errno) : "done", (int)geteuid());
    errno = 0;
    r = setuid(0);
    printf("; setuid(0): %d (%s), uid %d euid %d\n", r, r ? strerror(errno) : "done", (int)getuid(), (int)geteuid());
    return 0;
}
