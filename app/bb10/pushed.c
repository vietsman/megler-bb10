/*
 * The messages Google sent this app while megler-push (app/bb10-push) has the phone's connection to Google for all of Megler's
 * apps: each is a file in the app's folder of the services' shared data, which is looked at twice a second here (by the thread
 * of the flags, player.c), and the framework is told that there are some (megler.h, MEGLER_PUSH_REQUEST). Google Play services
 * in the app make no such connection of their own as long as that program runs: it holds a lock while it does.
 *
 * An app that does not run is started by it for its messages, out of sight (--push). The user may open the app meanwhile: the
 * process they open is another, and two of one app would write the same files. So the one that was started for messages writes
 * its number down, and the one that is opened ends it first.
 */
#include "player.h"
#include "pushbridge.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef PUSH_SHARED
#define PUSH_SHARED "/accounts/1000/shared/misc/megler"
#endif

static char g_folder[600], g_package[256];
static bool g_alone;                             /* started for messages, and seen by nobody */

/* Whether megler-push runs: it has its file locked. */
static bool elsewhere(void)
{
    struct flock l;
    bool held;
    const int fd = open(PUSH_SHARED "/push/push.lock", O_RDWR);
    if (fd < 0) return false;
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    held = fcntl(fd, F_GETLK, &l) == 0 && l.l_type != F_UNLCK;
    close(fd);
    return held;
}

static bool any(void)
{
    struct dirent *e;
    bool found = false;
    DIR *d = opendir(g_folder);
    if (!d) return false;
    while (!found && (e = readdir(d))) found = !strchr(e->d_name, '.');
    closedir(d);
    return found;
}

/* Before the app runs: its package, and the shared storage that has the services' data. */
void player_push_begin(const char *package, const char *storage)
{
    if (!package[0]) return;
    snprintf(g_package, sizeof(g_package), "%s", package);
    megler_set_push_elsewhere(elsewhere());
    snprintf(g_folder, sizeof(g_folder), "%s/services/data/push/%s", storage, package);
    player_push_bridge_begin(storage);
}

/* The chat of the app's that was pressed in the Hub a moment ago (app/bb10-push/hub.c), told once: the app was opened for it, or brought to the front. */
bool player_hub_pressed(char *key, size_t cap)
{
    char path[700];
    struct stat st;
    FILE *f;
    if (!g_package[0]) return false;
    snprintf(path, sizeof(path), PUSH_SHARED "/push/pressed/%s", g_package);
    if (stat(path, &st) != 0) return false;
    f = fopen(path, "r");
    key[0] = 0;
    if (f) {
        if (fgets(key, (int)cap, f)) key[strcspn(key, "\r\n")] = 0;
        fclose(f);
    }
    unlink(path);
    /* (One that nobody took in its time is nobody's wish any more.) */
    return key[0] && time(NULL) - st.st_mtime < 60;
}

/*
 * Whether megler-push is to be asked for by the player: it is on the phone and does not run. Where memory is short the phone ends the programs that were opened the longest ago, and one without a
 * window is never opened: on a Leap it was gone ten minutes after its start, as Kodi and TikTok had been there. It has a timer of the phone's for that (push.c, timer_set); an app that runs is sooner.
 */
static volatile int g_ask;
bool player_push_asked(void) { return __sync_lock_test_and_set(&g_ask, 0) != 0; }

/* Twice a second, from a thread of the player's own. */
void player_push_look(void)
{
    static time_t was;
    static unsigned turn, told;
    struct stat st;
    char key[24];
    if (!g_folder[0]) return;
    turn++;
    if (!g_alone && player_hub_pressed(key, sizeof(key))) player_notice_pressed(key);
    if (turn % 30 == 0) {
        const bool there = elsewhere();
        megler_set_push_elsewhere(there);
        if (!there && !g_alone && turn % 120 == 30 && access(PUSH_SHARED "/push/installed.txt", F_OK) == 0) {
            g_ask = 1;
            player_wake();
        }
    }
    if (stat(g_folder, &st) != 0) return;
    /* (A folder's time is in whole seconds: one that was changed a moment ago is read each time.) */
    if (st.st_mtime == was && time(NULL) - st.st_mtime >= 3 && !(told && turn - told >= 10)) return;
    was = st.st_mtime;
    if (!any()) {
        told = 0;
        return;
    }
    if (told && turn - told < 4) return;
    told = turn;
    megler_start_activity(MEGLER_PUSH_REQUEST);
}

/* ---------------------------------------------------------------------------------------------------- chats in the Hub */

/*
 * A notification of a conversation has an entry of the app's own place in the BlackBerry Hub, which megler-push keeps (app/bb10-push/hub.c): it is written down for it, push/hub/<package>/<key>,
 * and a byte into its pipe says so. Where that program does not run, or the Hub takes no places from it, the notification is one of the phone's as before (false).
 */
static void put_escaped(FILE *f, const char *s)
{
    for (; *s; s++) {
        if (*s == '\n') fputs("\\n", f);
        else if (*s == '\\') fputs("\\\\", f);
        else if (*s != '\r') fputc(*s, f);
    }
    fputc('\n', f);
}

static bool hub_told(void)
{
    const int fd = open(PUSH_SHARED "/push/hub.fifo", O_WRONLY | O_NONBLOCK);
    bool told;
    if (fd < 0) return false;                       /* (nobody reads it: no such program runs) */
    told = write(fd, "x", 1) == 1;
    close(fd);
    return told;
}

static bool hub_file(const char *key, char *out, size_t cap)
{
    struct stat st;
    if (!g_package[0] || stat(PUSH_SHARED "/push/hub.on", &st) != 0) return false;
    snprintf(out, cap, PUSH_SHARED "/push/hub/%s", g_package);
    if (mkdir(out, 0777) == 0) chmod(out, 0777);
    snprintf(out, cap, PUSH_SHARED "/push/hub/%s/%s", g_package, key);
    return true;
}

bool player_hub_show(const char *key, const char *title, const char *text, int how)
{
    char path[700], tmp[720];
    FILE *f;
    if (!hub_file(key, path, sizeof(path)) || !elsewhere()) return false;
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    f = fopen(tmp, "w");
    if (!f) return false;
    fchmod(fileno(f), 0666);
    fputs("show\n", f);
    put_escaped(f, title ? title : "");
    put_escaped(f, text ? text : "");
    fprintf(f, "%lld\n%d\n", (long long)time(NULL) * 1000, how);
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
    if (hub_told()) return true;
    unlink(path);
    return false;
}

/* The app took it away: it was read there. (Of a chat the Hub does not have, nothing is said.) */
void player_hub_read(const char *key)
{
    char path[700], kept[720];
    struct stat st;
    FILE *f;
    if (!hub_file(key, path, sizeof(path))) return;
    snprintf(kept, sizeof(kept), "%s.kept", path);
    if (stat(kept, &st) != 0 && stat(path, &st) != 0) return;
    f = fopen(path, "w");
    if (!f) return;
    fchmod(fileno(f), 0666);
    fputs("read\n", f);
    fclose(f);
    hub_told();
}

/* ------------------------------------------------------------------------------------------- started for messages alone */

static void number_file(char *out, size_t cap) { snprintf(out, cap, "%s/push.pid", g_player.data_dir); }

/* This process was started for its app's messages: said to whoever opens the app. */
void player_push_alone(void)
{
    char p[1100];
    FILE *f;
    g_alone = true;
    number_file(p, sizeof(p));
    f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "%d\n", (int)getpid());
    fclose(f);
}

/* The app is opened by its user: `other`, which has its data, ends if it was started for messages. True where it did. */
bool player_push_give_way(pid_t other, pid_t (*holder)(void))
{
    char p[1100];
    int number = 0, i;
    FILE *f;
    number_file(p, sizeof(p));
    f = fopen(p, "r");
    if (!f) return false;
    if (fscanf(f, "%d", &number) != 1) number = 0;
    fclose(f);
    if (number <= 0 || other != (pid_t)number) return false;
    player_log("messages: process %d, which was started for the app's messages, ends: the app is opened", number);
    kill(other, SIGTERM);
    for (i = 0; i < 40 && holder() == other; i++) usleep(100000);
    if (holder() == other) {
        kill(other, SIGKILL);
        for (i = 0; i < 20 && holder() == other; i++) usleep(100000);
    }
    unlink(p);
    return true;
}
