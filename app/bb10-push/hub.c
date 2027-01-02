/*
 * The chats of Megler's apps in the BlackBerry Hub, each app with a place of its own there as BlackBerry 10's own messengers have (docs/PUSH-BB10.md, "Chats in the Hub").
 *
 * The Hub takes accounts and their messages from a program by libunifieddatasourcec (bb/pim/unified/unified_data_source.h), one registration for each: this one, which is always there, has it for
 * all apps. A player whose app shows a notification of a conversation (Android's MessagingStyle) writes it down instead of giving it to the phone's notifications (app/bb10/notices.c):
 * push/hub/<package>/<its key>, and says so by a byte in push/hub.fifo. An app's account is made at its first conversation, and goes when the app or the switch does.
 *
 *   show <title> / <text> / <time> / <how>    a new message in it, or another: unread
 *   read                                      the app took its notification away: it was read there
 *
 * An entry stays in the Hub once it is read, as in BlackBerry's own. Pressed, the Hub looks for whoever takes bb.action.VIEW of its type -- the account's own target name counts for nothing, it says
 * so in the phone's log --, which is this program (tools/make-push-bar.py): it has the app the entry is of opened, and its player told which one (hub_pressed, push/pressed/<package>).
 */
#include "hub.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <bb/pim/unified/unified_data_source.h>

void player_log(const char *fmt, ...);

#ifndef PUSH_SHARED
#define PUSH_SHARED "/accounts/1000/shared/misc/megler"
#define PUSH_APPS "/apps"
#endif
#define FOLDER PUSH_SHARED "/push"
#ifndef HUB_AGAIN_MS
#define HUB_AGAIN_MS 5000
#endif
#define HUB FOLDER "/hub"
#define ACCOUNTS FOLDER "/accounts.txt"
#define SERVICE "megler"
#define FIRST_ACCOUNT 48101

/* ------------------------------------------------------------------------------------------------------- the accounts */

typedef struct account { char package[200]; long long id; } account;
static account *g_accounts;
static int g_count;
static uds_context_t g_hub;
static bool g_open;

static void accounts_read(void)
{
    char line[300], package[200];
    long long id;
    FILE *f = fopen(ACCOUNTS, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        account *more;
        if (sscanf(line, "%lld %199s", &id, package) != 2) continue;
        more = (account *)realloc(g_accounts, sizeof(account) * (size_t)(g_count + 1));
        if (!more) break;
        g_accounts = more;
        snprintf(g_accounts[g_count].package, sizeof(g_accounts[0].package), "%s", package);
        g_accounts[g_count++].id = id;
    }
    fclose(f);
}

static void accounts_write(void)
{
    int i;
    FILE *f = fopen(ACCOUNTS ".new", "w");
    if (!f) return;
    for (i = 0; i < g_count; i++) fprintf(f, "%lld %s\n", g_accounts[i].id, g_accounts[i].package);
    if (fclose(f) == 0) rename(ACCOUNTS ".new", ACCOUNTS);
}

/* The app's name as the home screen has it (apps/apps.txt: package, activity, label, ... by tabs); its package where that does not say. */
static void label_of(const char *package, char *out, size_t cap)
{
    char line[1000];
    const size_t n = strlen(package);
    FILE *f = fopen(PUSH_SHARED "/apps/apps.txt", "r");
    snprintf(out, cap, "%s", package);
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *at;
        if (strncmp(line, package, n) || line[n] != '\t') continue;
        at = strchr(line + n + 1, '\t');
        if (!at) break;
        at++;
        at[strcspn(at, "\t\r\n")] = 0;
        if (at[0]) snprintf(out, cap, "%s", at);
        break;
    }
    fclose(f);
}

/*
 * Whether Megler has the app on the home screen, and its icon there, by its name from /apps on: what BlackBerry 10's installer puts into a package's public/ is there for every program, and the
 * Hub is one of the phone's own, which may not look into Megler's shared folder.
 */
static bool here(const char *package, char *icon, size_t cap)
{
    char head[300];
    struct dirent *e;
    bool found = false;
    DIR *d = opendir(PUSH_APPS);
    size_t n;
    if (icon) icon[0] = 0;
    if (!d) return true;
    n = (size_t)snprintf(head, sizeof(head), "megler.%s.testDev", package);
    while (!found && (e = readdir(d))) {
        found = !strncmp(e->d_name, head, n) && !strchr(e->d_name + n, '.');
        if (found && icon) snprintf(icon, cap, "%s/public/native/icon.png", e->d_name);
    }
    closedir(d);
    return found;
}

static int account_put(const account *a, bool update)
{
    char label[200], icon[330], target[260];
    uds_account_data_t *d = uds_account_data_create();
    int r;
    label_of(a->package, label, sizeof(label));
    here(a->package, icon, sizeof(icon));
    snprintf(target, sizeof(target), "megler.%s.open", a->package);
    uds_account_data_set_id(d, a->id);
    uds_account_data_set_name(d, label);
    uds_account_data_set_description(d, label);
    uds_account_data_set_icon(d, icon);
    uds_account_data_set_locked_icon(d, icon);
    uds_account_data_set_compose_icon(d, icon);
    uds_account_data_set_supports_compose(d, false);
    uds_account_data_set_target_name(d, target);
    uds_account_data_set_type(d, UDS_ACCOUNT_TYPE_IM);
    r = update ? uds_account_updated(g_hub, d) : uds_account_added(g_hub, d);
    uds_account_data_destroy(d);
    return r;
}

static bool hub_open(void)
{
    int r, i;
    if (g_open) return true;
    r = uds_init(&g_hub, false);
    if (r != UDS_SUCCESS) {
        player_log("hub: the BlackBerry Hub is not reached (%d, errno %d)", r, errno);
        return false;
    }
    r = uds_register_client(g_hub, SERVICE, "", PUSH_APPS "/");
    if (r != UDS_SUCCESS) {
        player_log("hub: the BlackBerry Hub takes no accounts from here (%d)", r);
        uds_close(&g_hub);
        return false;
    }
    g_open = true;
    if (!g_accounts) accounts_read();
    /* (A Hub that has forgotten them, after an update of the phone's system: the accounts anew. Their chats come with the next message.) */
    if (uds_get_service_status(g_hub) == UDS_REGISTRATION_NEW)
        for (i = 0; i < g_count; i++) account_put(&g_accounts[i], false);
    player_log("hub: the BlackBerry Hub takes the apps' chats, %d account%s so far", g_count, g_count == 1 ? "" : "s");
    return true;
}

static void hub_lost(int r)
{
    if (r != UDS_ERROR_DISCONNECTED || !g_open) return;
    player_log("hub: the connection to the BlackBerry Hub is lost");
    uds_close(&g_hub);
    g_open = false;
}

static const account *account_of(const char *package)
{
    account *more;
    long long id = FIRST_ACCOUNT;
    int i, r;
    for (i = 0; i < g_count; i++) {
        if (!strcmp(g_accounts[i].package, package)) return &g_accounts[i];
        if (g_accounts[i].id >= id) id = g_accounts[i].id + 1;
    }
    more = (account *)realloc(g_accounts, sizeof(account) * (size_t)(g_count + 1));
    if (!more) return NULL;
    g_accounts = more;
    snprintf(g_accounts[g_count].package, sizeof(g_accounts[0].package), "%s", package);
    g_accounts[g_count].id = id;
    r = account_put(&g_accounts[g_count], false);
    if (r != UDS_SUCCESS) {
        player_log("hub: no account for %s (%d)", package, r);
        hub_lost(r);
        return NULL;
    }
    g_count++;
    accounts_write();
    player_log("hub: %s has a place in the BlackBerry Hub", package);
    return &g_accounts[g_count - 1];
}

/* What the app's chats last said, and the marks of them, are gone with its place. */
static void forget(const char *package)
{
    const char *home = getenv("HOME");
    char head[300], path[900];
    struct dirent *e;
    size_t n = (size_t)snprintf(head, sizeof(head), "chat-%s-", package);
    DIR *d = opendir(home ? home : FOLDER);
    while (d && (e = readdir(d))) {
        if (strncmp(e->d_name, head, n)) continue;
        snprintf(path, sizeof(path), "%s/%s", home ? home : FOLDER, e->d_name);
        unlink(path);
    }
    if (d) closedir(d);
    snprintf(path, sizeof(path), HUB "/%s", package);
    d = opendir(path);
    while (d && (e = readdir(d))) {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || strcmp(dot, ".kept")) continue;
        snprintf(path, sizeof(path), HUB "/%s/%s", package, e->d_name);
        unlink(path);
    }
    if (d) closedir(d);
}

/* The accounts of apps that Megler has no more, or all of them. */
static void hub_clear(bool all)
{
    int i, n = 0;
    if (!g_accounts) accounts_read();
    if (!g_count) return;
    for (i = 0; i < g_count; i++) {
        if (!all && here(g_accounts[i].package, NULL, 0)) {
            g_accounts[n++] = g_accounts[i];
            continue;
        }
        if (!hub_open()) return;
        player_log("hub: %s goes from the BlackBerry Hub (%d)", g_accounts[i].package, uds_account_removed(g_hub, g_accounts[i].id));
        forget(g_accounts[i].package);
    }
    if (n == g_count) return;
    g_count = n;
    accounts_write();
    if (all && g_open) {
        uds_unregister_client(g_hub);
        uds_close(&g_hub);
        g_open = false;
    }
}

/* ---------------------------------------------------------------------------------------------------------- the chats */

static void unescape(char *s)
{
    char *out = s;
    if (!s) return;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) {
            s++;
            *out++ = *s == 'n' ? '\n' : *s;
        } else *out++ = *s;
    }
    *out = 0;
}

/* A chat as a player wrote it down: its lines in place, NULL where there are fewer. */
typedef struct entry { char text[8000]; char *kind, *title, *words, *time, *how; } entry;

static bool entry_read(const char *path, entry *e)
{
    char **line[5] = { &e->kind, &e->title, &e->words, &e->time, &e->how }, *at = e->text;
    FILE *f = fopen(path, "r");
    size_t n;
    int i;
    for (i = 0; i < 5; i++) *line[i] = NULL;
    if (!f) return false;
    n = fread(e->text, 1, sizeof(e->text) - 1, f);
    fclose(f);
    e->text[n] = 0;
    for (i = 0; i < 5 && at; i++) {
        *line[i] = at;
        at = strchr(at, '\n');
        if (at) *at++ = 0;
    }
    return true;
}

/*
 * What a chat last said is kept, for the Hub is told all of an entry each time, also as it is read: in this program's own folder, not in the one that other programs of the phone may read. Beside the
 * players' files is an empty one of its name (<key>.kept), by which a player knows that the Hub has it.
 */
static void kept_path(const char *package, const char *key, char *out, size_t cap)
{
    const char *home = getenv("HOME");
    snprintf(out, cap, "%s/chat-%s-%s", home ? home : FOLDER, package, key);
}

static void keep(const char *path, const char *kept, const char *mark)
{
    char some[2048];
    size_t n;
    FILE *in = fopen(path, "r"), *out = fopen(kept, "w");
    if (out) fchmod(fileno(out), 0600);
    while (in && out && (n = fread(some, 1, sizeof(some), in)) > 0) fwrite(some, 1, n, out);
    if (in) fclose(in);
    if (out) fclose(out);
    out = fopen(mark, "w");
    if (out) fclose(out);
}

/* One file of a player's: true where it is done with. */
static bool chat(const char *package, const char *key, const char *path)
{
    static entry e;
    static int again;
    char kept[900], mark[900], data[300], icon[330], source[40];
    const account *a;
    uds_inbox_item_data_t *d;
    bool read;
    int r;
    if (!entry_read(path, &e) || !e.kind) return true;
    snprintf(mark, sizeof(mark), "%s.kept", path);
    kept_path(package, key, kept, sizeof(kept));
    read = !strcmp(e.kind, "read");
    if (read && !entry_read(kept, &e)) return true;             /* (never shown there) */
    if (!e.kind || strcmp(e.kind, "show") || !e.how) return true;
    if (!hub_open()) return false;
    a = account_of(package);
    if (!a) return g_open;
    if (!read) keep(path, kept, mark);
    d = uds_inbox_item_data_create();
    snprintf(source, sizeof(source), "%s", key);
    snprintf(data, sizeof(data), HUB_ENTRY "%s/%s;", package, key);
    here(package, icon, sizeof(icon));
    unescape(e.title);
    unescape(e.words);
    uds_inbox_item_data_set_account_id(d, a->id);
    uds_inbox_item_data_set_source_id(d, source);
    uds_inbox_item_data_set_sync_id(d, source);
    uds_inbox_item_data_set_name(d, e.title);
    uds_inbox_item_data_set_description(d, e.words);
    uds_inbox_item_data_set_icon(d, icon);
    uds_inbox_item_data_set_mime_type(d, HUB_MIME);
    uds_inbox_item_data_set_user_data(d, data);
    uds_inbox_item_data_set_timestamp(d, atoll(e.time) > 0 ? atoll(e.time) : (long long)time(NULL) * 1000);
    uds_inbox_item_data_set_unread_count(d, read ? 0 : 1);
    uds_inbox_item_data_set_total_count(d, 1);
    uds_inbox_item_data_set_context_state(d, read ? 2 : 1);
    uds_inbox_item_data_set_notification_state(d, !read && !(atoi(e.how) & 1));
    r = uds_item_updated(g_hub, d);
    if (r != UDS_SUCCESS && !read) r = uds_item_added(g_hub, d);
    uds_inbox_item_data_destroy(d);
    if (r != UDS_SUCCESS) {
        player_log("hub: a chat of %s was not taken (%d)", package, r);
        hub_lost(r);
        /* (A phone short of memory: the Hub is late, or refuses. Asked again at the next looks, five in all; then the chat is told with its next word.) */
        if (g_open && ++again < 5) return false;
        again = 0;
        return g_open;
    }
    again = 0;
    return true;
}

/* Megler's setting "Chats in the Hub" (megler.hub=off), and for the players whether they are to write chats down (push/hub.on). */
static bool hub_on(void)
{
    char line[300];
    bool on = true;
    FILE *f = fopen(PUSH_SHARED "/settings.ini", "r");
    while (f && fgets(line, sizeof(line), f)) if (!strncmp(line, "megler.hub=off", 14)) on = false;
    if (f) fclose(f);
    if (on) on = hub_open();
    else hub_clear(true);
    if (on) {
        const int fd = open(FOLDER "/hub.on", O_WRONLY | O_CREAT, 0666);
        if (fd >= 0) close(fd);
    } else unlink(FOLDER "/hub.on");
    return on;
}

/* All that the players wrote down since. */
/* Whether something is left there that the Hub has not taken. */
static bool hub_look(void)
{
    struct dirent *e, *k;
    DIR *d, *in;
    bool left = false;
    if (!hub_on()) return false;
    hub_clear(false);
    d = opendir(HUB);
    if (!d) return false;
    while ((e = readdir(d))) {
        char folder[500], path[800];
        if (e->d_name[0] == '.' || strlen(e->d_name) >= 200) continue;
        snprintf(folder, sizeof(folder), HUB "/%s", e->d_name);
        in = opendir(folder);
        if (!in) continue;
        while ((k = readdir(in))) {
            if (k->d_name[0] == '.' || strchr(k->d_name, '.') || strlen(k->d_name) >= 40) continue;
            snprintf(path, sizeof(path), "%s/%s", folder, k->d_name);
            if (chat(e->d_name, k->d_name, path)) unlink(path);
            else left = true;
        }
        closedir(in);
    }
    closedir(d);
    return left;
}

static void *hub_main(void *unused)
{
    char some[64];
    int fd, wait = HUB_AGAIN_MS;
    (void)unused;
    /* (Open for both, it never ends as the last player closes it.) */
    if (mkfifo(FOLDER "/hub.fifo", 0666) != 0 && errno != EEXIST) player_log("hub: no pipe for the players' word (errno %d)", errno);
    fd = open(FOLDER "/hub.fifo", O_RDWR);
    if (fd < 0) return NULL;
    for (;;) {
        struct pollfd p = { fd, POLLIN, 0 };
        ssize_t n;
        /* (What the Hub did not take is told again by itself: after five seconds, then twice as long each time, up to some minutes.) */
        if (!hub_look()) wait = HUB_AGAIN_MS;
        else if (poll(&p, 1, wait) == 0) {
            if (wait < 300000) wait *= 2;
            continue;
        }
        n = read(fd, some, sizeof(some));
        if (n < 0 && errno != EINTR) break;
        if (n <= 0) sleep(1);
    }
    close(fd);
    return NULL;
}

/*
 * An entry was pressed: whose it is and which, out of what the Hub hands over (a JSON object with the entry's user data in it somewhere). It is read from now on.
 */
bool hub_pressed(const char *data, int n, char *package, size_t cap, char *key, size_t key_cap)
{
    const size_t head = strlen(HUB_ENTRY);
    char path[700];
    size_t k;
    int at;
    for (at = 0; at + (int)head < n && strncmp(data + at, HUB_ENTRY, head); at++) {}
    if (at + (int)head >= n) return false;
    at += (int)head;
    for (k = 0; at < n && data[at] != '/' && data[at] != '\\' && k + 1 < cap; at++) package[k++] = data[at];
    package[k] = 0;
    /* (A slash is "\/" in some JSON.) */
    while (at < n && (data[at] == '\\' || data[at] == '/')) at++;
    for (k = 0; at < n && ((data[at] >= '0' && data[at] <= '9') || (data[at] >= 'a' && data[at] <= 'f')) && k + 1 < key_cap; at++) key[k++] = data[at];
    key[k] = 0;
    if (!package[0] || package[0] == '.' || strstr(package, "..") || strlen(key) != 16 || strspn(package, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._") != strlen(package)) return false;
    snprintf(path, sizeof(path), HUB "/%s/%s", package, key);
    {
        FILE *f = access(path, F_OK) == 0 ? NULL : fopen(path, "w");       /* (a new message in it, not told yet, is not read) */
        if (f) {
            fputs("read\n", f);
            fclose(f);
            chmod(path, 0666);
        }
        snprintf(path, sizeof(path), FOLDER "/pressed/%s", package);
        f = fopen(path, "w");
        if (f) {
            fprintf(f, "%s\n", key);
            fclose(f);
            chmod(path, 0666);
        }
    }
    hub_wake();
    return true;
}

void hub_wake(void)
{
    const int fd = open(FOLDER "/hub.fifo", O_WRONLY | O_NONBLOCK);
    if (fd < 0) return;
    if (write(fd, "x", 1) < 0) { /* (nobody reads it) */ }
    close(fd);
}

void hub_begin(void)
{
    const mode_t was = umask(0);
    pthread_attr_t a;
    pthread_t t;
    mkdir(HUB, 0777);
    umask(was);
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 128 * 1024);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, hub_main, NULL) != 0) player_log("hub: no thread (errno %d)", errno);
    pthread_attr_destroy(&a);
}
