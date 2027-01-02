/*
 * Chats in the BlackBerry Hub tried on a PC: what a player writes down (app/bb10/pushed.c) and what the Hub is told of it (app/bb10-push/hub.c), with a stand-in for the Hub.
 *
 *     gcc -std=gnu11 -Wall -Itools/pc -Iapp/bb10 -Icore/include -o /tmp/test-hub tools/test-hub.c -lpthread && /tmp/test-hub
 */
#define HUB_AGAIN_MS 200
#define PUSH_SHARED "/tmp/test-hub.d/shared"
#define PUSH_APPS "/tmp/test-hub.d/apps"
#include "../app/bb10/pushed.c"
#include "../app/bb10-push/hub.c"
#include <stdarg.h>
#include <sys/wait.h>

static int g_checks, g_failed;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); } } while (0)
void player_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); printf("    "); vprintf(fmt, ap); printf("\n"); va_end(ap); }
player g_player;
void megler_set_push_elsewhere(bool on) { (void)on; }
void megler_start_activity(const char *what) { (void)what; }
void player_notice_pressed(const char *key) { (void)key; }

/* The Hub. */
static uds_account_data_t H_accounts[10];
static uds_inbox_item_data_t H_items[20];
static int H_na, H_ni, H_registered, H_inits, H_refuses, H_lost, H_late, H_status = UDS_REGISTRATION_NEW;
static char H_assets[200];
int uds_init(uds_context_t *h, bool async) { CHECK(!async); H_inits++; *h = &H_na; return H_refuses ? UDS_ERROR_FAILED : UDS_SUCCESS; }
int uds_close(uds_context_t *h) { *h = NULL; return 0; }
int uds_register_client(uds_context_t h, const char *s, const char *l, const char *a) { (void)h; (void)l; CHECK(s[0]); snprintf(H_assets, sizeof(H_assets), "%s", a); H_registered = 1; return 0; }
int uds_unregister_client(uds_context_t h) { (void)h; H_registered = 0; return 0; }
int uds_get_service_status(uds_context_t h) { (void)h; return H_status; }
uds_account_data_t *uds_account_data_create() { return calloc(1, sizeof(uds_account_data_t)); }
void uds_account_data_destroy(uds_account_data_t *a) { free(a); }
void uds_account_data_set_id(uds_account_data_t *a, long long id) { a->id = id; }
void uds_account_data_set_name(uds_account_data_t *a, const char *s) { snprintf(a->name, sizeof(a->name), "%s", s); }
void uds_account_data_set_description(uds_account_data_t *a, const char *s) { (void)a; (void)s; }
void uds_account_data_set_icon(uds_account_data_t *a, const char *s) { snprintf(a->icon, sizeof(a->icon), "%s", s); }
void uds_account_data_set_locked_icon(uds_account_data_t *a, const char *s) { (void)a; (void)s; }
void uds_account_data_set_compose_icon(uds_account_data_t *a, const char *s) { (void)a; (void)s; }
void uds_account_data_set_supports_compose(uds_account_data_t *a, bool b) { (void)a; CHECK(!b); }
void uds_account_data_set_target_name(uds_account_data_t *a, const char *s) { snprintf(a->target, sizeof(a->target), "%s", s); }
void uds_account_data_set_type(uds_account_data_t *a, uds_account_type_t t) { a->type = t; }
static int account_at(long long id) { int i; for (i = 0; i < H_na; i++) if (H_accounts[i].id == id) return i; return -1; }
int uds_account_added(uds_context_t h, uds_account_data_t *a) { (void)h; if (account_at(a->id) >= 0) return UDS_ERROR_FAILED; H_accounts[H_na++] = *a; return 0; }
int uds_account_updated(uds_context_t h, uds_account_data_t *a) { (void)h; (void)a; return 0; }
int uds_account_removed(uds_context_t h, long long id) { int k = account_at(id), i, n = 0; (void)h; if (k < 0) return 603; H_accounts[k] = H_accounts[--H_na]; for (i = 0; i < H_ni; i++) if (H_items[i].account != id) H_items[n++] = H_items[i]; H_ni = n; return 0; }
uds_inbox_item_data_t *uds_inbox_item_data_create() { return calloc(1, sizeof(uds_inbox_item_data_t)); }
void uds_inbox_item_data_destroy(uds_inbox_item_data_t *d) { free(d); }
void uds_inbox_item_data_set_account_id(uds_inbox_item_data_t *d, long long id) { d->account = id; }
void uds_inbox_item_data_set_source_id(uds_inbox_item_data_t *d, char *s) { snprintf(d->source, sizeof(d->source), "%s", s); }
void uds_inbox_item_data_set_sync_id(uds_inbox_item_data_t *d, char *s) { (void)d; (void)s; }
void uds_inbox_item_data_set_name(uds_inbox_item_data_t *d, const char *s) { snprintf(d->name, sizeof(d->name), "%s", s); }
void uds_inbox_item_data_set_description(uds_inbox_item_data_t *d, const char *s) { snprintf(d->words, sizeof(d->words), "%s", s); }
void uds_inbox_item_data_set_icon(uds_inbox_item_data_t *d, const char *s) { snprintf(d->icon, sizeof(d->icon), "%s", s); }
void uds_inbox_item_data_set_mime_type(uds_inbox_item_data_t *d, const char *s) { snprintf(d->mime, sizeof(d->mime), "%s", s); }
void uds_inbox_item_data_set_user_data(uds_inbox_item_data_t *d, const char *s) { snprintf(d->data, sizeof(d->data), "%s", s); }
void uds_inbox_item_data_set_timestamp(uds_inbox_item_data_t *d, long long t) { d->time = t; }
void uds_inbox_item_data_set_unread_count(uds_inbox_item_data_t *d, int n) { d->unread = n; }
void uds_inbox_item_data_set_total_count(uds_inbox_item_data_t *d, int n) { (void)d; (void)n; }
void uds_inbox_item_data_set_context_state(uds_inbox_item_data_t *d, unsigned n) { (void)d; (void)n; }
void uds_inbox_item_data_set_notification_state(uds_inbox_item_data_t *d, bool b) { d->notify = b; }
static uds_inbox_item_data_t *item(const char *source) { int i; for (i = 0; i < H_ni; i++) if (!strcmp(H_items[i].source, source)) return &H_items[i]; return NULL; }
int uds_item_added(uds_context_t h, const uds_inbox_item_data_t *d) { (void)h; if (H_lost) return UDS_ERROR_DISCONNECTED; if (H_late) { H_late--; return UDS_ERROR_TIMEOUT; } if (item(d->source)) return UDS_ERROR_FAILED; H_items[H_ni++] = *d; return 0; }
int uds_item_updated(uds_context_t h, const uds_inbox_item_data_t *d) { uds_inbox_item_data_t *i = item(d->source); (void)h; if (H_lost) return UDS_ERROR_DISCONNECTED; if (!i) return UDS_ERROR_FAILED; *i = *d; return 0; }

static void sh(const char *c) { if (system(c) != 0) printf("(%s)\n", c); }
static void soon(void) { usleep(150000); }

void player_wake(void) {}

int main(void)
{
    struct flock l;
    uds_inbox_item_data_t *i;
    struct stat st;
    pid_t child;
    setenv("HOME", "/tmp/test-hub.d/own", 1);
    sh("rm -rf /tmp/test-hub.d; mkdir -p /tmp/test-hub.d/own " PUSH_SHARED "/push/pressed " PUSH_SHARED "/apps " PUSH_APPS "/megler.com.whatsapp.testDev_x " PUSH_APPS "/megler.org.telegram.messenger.testDev_y");
    sh("printf 'com.whatsapp.w4b\\tx\\tBusiness\\t1\\ncom.whatsapp\\tcom.whatsapp.Main\\tWhatsApp\\t2.26\\t1\\n' > " PUSH_SHARED "/apps/apps.txt");
    player_push_begin("com.whatsapp", PUSH_SHARED "/storage");
    CHECK(!player_hub_show("00000000000000aa", "Anna", "Hello", 16));       /* no such program */
    /* It runs: the lock is another process's. */
    child = fork();
    if (!child) {
        int fd = open(PUSH_SHARED "/push/push.lock", O_RDWR | O_CREAT, 0666);
        memset(&l, 0, sizeof(l));
        l.l_type = F_WRLCK;
        fcntl(fd, F_SETLK, &l);
        for (;;) pause();
    }
    soon();
    CHECK(!player_hub_show("00000000000000aa", "Anna", "Hello", 16));       /* the Hub has not said that it takes any */
    hub_begin();
    soon();
    CHECK(H_registered && !strcmp(H_assets, PUSH_APPS "/") && H_na == 0 && stat(PUSH_SHARED "/push/hub.on", &st) == 0);
    CHECK(player_hub_show("00000000000000aa", "Anna", "Hello\nand \\ again", 16));
    soon();
    CHECK(H_na == 1 && !strcmp(H_accounts[0].name, "WhatsApp") && !strcmp(H_accounts[0].target, "megler.com.whatsapp.open") && !strcmp(H_accounts[0].icon, "megler.com.whatsapp.testDev_x/public/native/icon.png"));
    i = item("00000000000000aa");
    CHECK(i && !strcmp(i->name, "Anna") && !strcmp(i->words, "Hello\nand \\ again") && i->unread == 1 && i->notify && i->time > 1700000000000ll && !strcmp(i->data, "megler.chat:com.whatsapp/00000000000000aa;") && !strcmp(i->mime, HUB_MIME));
    /* (What it says is in the program's own folder alone.) */
    CHECK(stat("/tmp/test-hub.d/own/chat-com.whatsapp-00000000000000aa", &st) == 0 && (st.st_mode & 0777) == 0600 && st.st_size > 20);
    CHECK(stat(PUSH_SHARED "/push/hub/com.whatsapp/00000000000000aa.kept", &st) == 0 && st.st_size == 0 && stat(PUSH_SHARED "/push/hub/com.whatsapp/00000000000000aa", &st) != 0);
    /* Another message in it, quietly; and one in another chat. */
    CHECK(player_hub_show("00000000000000aa", "Anna", "Third", 17) && player_hub_show("00000000000000bb", "Family", "Mum: hi", 16));
    soon();
    i = item("00000000000000aa");
    CHECK(H_ni == 2 && i && !strcmp(i->words, "Third") && !i->notify);
    /* Read in the app: it stays, with what it said. */
    player_hub_read("00000000000000aa");
    player_hub_read("00000000000000cc");                                    /* (the Hub has none of that name) */
    soon();
    i = item("00000000000000aa");
    CHECK(H_ni == 2 && i && i->unread == 0 && !strcmp(i->name, "Anna") && !strcmp(i->words, "Third") && !i->notify);
    /* Another chat pressed in the Hub: whose and which, and it is read. */
    {
        static const char *const none[] = { "", "{}", "{\"user\":\"megler.chat:\"}", "megler.chat:com.whatsapp/", "megler.chat:../etc/0a;" };
        const char *json = "{\"attributes\":{\"id\":\"1\",\"userData\":\"megler.chat:com.whatsapp\\/00000000000000bb;\"}}";
        char package[200], key[24];
        size_t n;
        for (n = 0; n < sizeof(none) / sizeof(none[0]); n++) CHECK(!hub_pressed(none[n], (int)strlen(none[n]), package, sizeof(package), key, sizeof(key)));
        CHECK(item("00000000000000bb")->unread == 1);
        CHECK(hub_pressed(json, (int)strlen(json), package, sizeof(package), key, sizeof(key)) && !strcmp(package, "com.whatsapp") && !strcmp(key, "00000000000000bb"));
        CHECK(player_hub_pressed(key, sizeof(key)) && !strcmp(key, "00000000000000bb") && !player_hub_pressed(key, sizeof(key)));
        soon();
        CHECK(item("00000000000000bb")->unread == 0 && !strcmp(item("00000000000000bb")->words, "Mum: hi"));
    }
    /* The Hub went away and is back: what could not be told is told with the next word. */
    H_lost = 1;
    CHECK(player_hub_show("00000000000000bb", "Family", "Dad: ho", 16));
    soon();
    CHECK(!strcmp(item("00000000000000bb")->words, "Mum: hi"));
    H_lost = 0;
    H_status = UDS_REGISTRATION_EXISTS;
    hub_wake();
    soon();
    CHECK(!strcmp(item("00000000000000bb")->words, "Dad: ho") && H_inits == 2 && H_na == 1);
    /* It is late twice: the chat is there a little later, with no other word. */
    H_late = 2;
    CHECK(player_hub_show("00000000000000dd", "Late", "at last", 16));
    soon();
    CHECK(!item("00000000000000dd"));
    usleep(700000);
    CHECK(item("00000000000000dd") && !strcmp(item("00000000000000dd")->words, "at last") && !H_late);
    /* An app that Megler has no more. */
    sh("rm -rf " PUSH_APPS "/megler.com.whatsapp.testDev_x");
    hub_wake();
    soon();
    CHECK(H_na == 0 && H_ni == 0 && H_registered);
    CHECK(stat("/tmp/test-hub.d/own/chat-com.whatsapp-00000000000000aa", &st) != 0 && stat(PUSH_SHARED "/push/hub/com.whatsapp/00000000000000aa.kept", &st) != 0);
    sh("mkdir -p " PUSH_APPS "/megler.com.whatsapp.testDev_x");
    CHECK(player_hub_show("00000000000000dd", "Anna", "Back", 16));
    soon();
    CHECK(H_na == 1 && H_ni == 1);
    /* Switched off in Megler's settings: all of it goes, and the players' chats are the phone's notifications again. */
    sh("printf 'megler.push=on\\nmegler.hub=off\\n' > " PUSH_SHARED "/settings.ini");
    hub_wake();
    soon();
    CHECK(H_na == 0 && !H_registered && stat(PUSH_SHARED "/push/hub.on", &st) != 0 && !player_hub_show("00000000000000dd", "Anna", "Off", 16));
    sh("printf 'megler.push=on\\n' > " PUSH_SHARED "/settings.ini");
    H_refuses = 1;
    hub_wake();
    soon();
    CHECK(stat(PUSH_SHARED "/push/hub.on", &st) != 0);
    H_refuses = 0;
    hub_wake();
    soon();
    CHECK(H_registered && player_hub_show("00000000000000dd", "Anna", "On", 16));
    soon();
    CHECK(H_na == 1 && H_ni == 1);
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    CHECK(!player_hub_show("00000000000000dd", "Anna", "Gone", 16));
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
