/*
 * An Android app's notifications (megler_notification_host) where BlackBerry 10 keeps them: the Notifications of the
 * BlackBerry Hub, through BPS's notification service, as the W10M shell makes Windows' toasts of them. The core says which
 * of the app's are for the user to see, and how (the framework's megler.Notifications); here:
 *
 *   show     An item in the Hub with the app's icon, its title and its words. The phone's own settings (Notifications, by
 *            app) say whether it sounds, shakes, blinks and shows a banner; a quiet one is given silence for its sound. One
 *            with the key of one that is there takes its place: BB10 refuses a second item of the same name, so the
 *            earlier is taken away first. A call that comes in, or an alarm, is BB10's alert instead: a dialog over
 *            whatever is on the screen, with the notification's buttons (four at most), until it is answered.
 *   hide     The item taken out of the Hub, or the dialog closed.
 *            (Megler's own, for an APK that waits to be installed -- installs.c -- opens Megler's library on it.)
 *   pressed  The item opens the app by its invoke target megler.<package>.open, which every BAR of Megler's has, with
 *            MEGLER_NOTIFICATION_PREFIX and the key as its data. An app that runs comes to the front and opens the page
 *            (megler_notification_answer); one that does not is started, and opens it as megler_start_activity's.
 *            A notification pnsagent posted for a closed app (application/vnd.megler.fcm) carries the base64 click
 *            marker as its data: its message is acked clicked here.
 *
 * An item of the Hub has neither buttons nor pictures: an ordinary notification's buttons and its field for a reply are to
 * be found in the app, on the page it opens. The app tells from its own threads; BPS's calls are the main loop's
 * (player_notices_apply). The BAR asks the permission post_notification (tool.c); an app put on the home screen by a
 * Megler before this has not asked it, until Update All makes it again: the log says so, and the app is told that its
 * notifications are off. What a notification says is the user's: it is in no line of the log.
 */
#include "player.h"
#include "pushbridge.h"

#include <bps/navigator.h>
#include <bps/navigator_invoke.h>
#include <bps/notification.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SILENCE "/accounts/1000/shared/misc/megler/silence.wav"

typedef struct notice {
    struct notice *next;
    bool hide;
    char key[24];
    char *title, *text, *apk;
    int how, count;
    struct { int number, kind; char title[80]; } buttons[NOTIFICATION_MAX_PROMPT_CHOICES];
} notice;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static notice *g_first, **g_last = &g_first;     /* asked, in order, and not yet done */
static char g_target[300];
static volatile int g_service;                   /* the phone's service: 0 not asked yet, 1 there, -1 refused */

/* ------------------------------------------------------------------------------------- the core's calls: the app's threads */

static void put(notice *n)
{
    pthread_mutex_lock(&g_lock);
    *g_last = n;
    g_last = &n->next;
    pthread_mutex_unlock(&g_lock);
    player_wake();
}

static bool MEGLER_CB n_allowed(void *user)
{
    (void)user;
    return g_service > 0;
}

static void MEGLER_CB n_show(void *user, const megler_notification *s)
{
    notice *n = (notice *)calloc(1, sizeof(*n));
    size_t cap;
    int i;
    (void)user;
    if (!n) return;
    snprintf(n->key, sizeof(n->key), "%s", s->key);
    /* (What stands apart -- an account, a chat -- after the title: the item has two lines, and the second is the words'.) */
    cap = strlen(s->title) + strlen(s->sub) + 8;
    n->title = (char *)malloc(cap);
    if (n->title) snprintf(n->title, cap, "%s%s%s", s->title, s->title[0] && s->sub[0] ? " \xC2\xB7 " : "", s->sub);
    n->text = strdup(s->text);
    n->how = s->how;
    for (i = 0; i < s->button_count && n->count < NOTIFICATION_MAX_PROMPT_CHOICES; i++) {
        /* (A reply has no field here: the button would answer with no words.) */
        if (s->buttons[i].kind == MEGLER_NOTIFICATION_REPLIES) continue;
        n->buttons[n->count].number = s->buttons[i].number;
        n->buttons[n->count].kind = s->buttons[i].kind;
        snprintf(n->buttons[n->count++].title, sizeof(n->buttons[0].title), "%s", s->buttons[i].title);
    }
    put(n);
}

static void MEGLER_CB n_hide(void *user, const char *key)
{
    notice *n = (notice *)calloc(1, sizeof(*n));
    (void)user;
    if (!n) return;
    n->hide = true;
    snprintf(n->key, sizeof(n->key), "%s", key);
    put(n);
}

/* An APK that waits for Megler's library (installs.c): pressed, the library is opened on it. */
void player_notice_install(const char *key, const char *title, const char *text, const char *apk)
{
    notice *n = (notice *)calloc(1, sizeof(*n));
    if (!n) return;
    snprintf(n->key, sizeof(n->key), "%s", key);
    n->title = strdup(title);
    n->text = strdup(text);
    n->apk = strdup(apk);
    put(n);
}

void player_notice_gone(const char *key) { n_hide(NULL, key); }

megler_notification_host player_notices_host(const char *package)
{
    megler_notification_host h;
    memset(&h, 0, sizeof(h));
    if (!package || !package[0]) return h;
    snprintf(g_target, sizeof(g_target), "megler.%s.open", package);
    h.allowed = n_allowed;
    h.show = n_show;
    h.hide = n_hide;
    return h;
}

/* ------------------------------------------------------------------------------------------------------ the main loop's */

/* A twentieth of a second of silence as a WAV file, for a notification that is to make no sound: made once. */
static const char *silence(void)
{
    static const unsigned char head[44] = { 'R', 'I', 'F', 'F', 0xC4, 6, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
                                            0x80, 0x3E, 0, 0, 0, 0x7D, 0, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a', 0xA0, 6, 0, 0 };
    static const unsigned char none[1696];        /* 0.053 s at 16 kHz, 16 bits, one channel */
    struct stat st;
    FILE *f;
    if (stat(SILENCE, &st) == 0 && st.st_size == (off_t)(sizeof(head) + sizeof(none))) return "file://" SILENCE;
    f = fopen(SILENCE, "wb");
    if (!f) return NULL;
    fwrite(head, 1, sizeof(head), f);
    fwrite(none, 1, sizeof(none), f);
    if (fclose(f) != 0) return NULL;
    chmod(SILENCE, 0664);
    return "file://" SILENCE;
}

static void take_away(const char *key)
{
    notification_message_t *m = NULL;
    if (notification_message_create(&m) != BPS_SUCCESS) return;
    notification_message_set_item_id(m, key);
    notification_delete(m);
    notification_message_destroy(&m);
}

static void show_now(const notice *n)
{
    notification_message_t *m = NULL;
    const bool alert = (n->how & (MEGLER_NOTIFICATION_CALL | MEGLER_NOTIFICATION_ALARM)) != 0;
    char data[80], id[32];
    static unsigned serial;
    int i, r;
    take_away(n->key);
    /* (A conversation's: in the app's own place in the Hub, where there is one. MEGLER_NOTIFICATION_ROUND is Android's MessagingStyle, whose picture is somebody's portrait.) */
    if (!alert && !n->apk && (n->how & MEGLER_NOTIFICATION_ROUND) && player_hub_show(n->key, n->title, n->text, n->how)) {
        player_log("notifications: a chat, given to the app's place in the Hub");
        return;
    }
    if (notification_message_create(&m) != BPS_SUCCESS) return;
    snprintf(id, sizeof(id), "n%u", ++serial);
    notification_message_set_request_id(m, id);
    notification_message_set_item_id(m, n->key);
    if (n->title && n->title[0]) notification_message_set_title(m, n->title);
    if (n->text && n->text[0]) notification_message_set_subtitle(m, n->text);
    if (alert) {
        /* The button's number and kind come back with the choice (player_notices_event). */
        for (i = 0; i < n->count; i++) {
            char context[32];
            snprintf(context, sizeof(context), "%d %d", n->buttons[i].number, n->buttons[i].kind);
            notification_message_add_prompt_choice(m, n->buttons[i].title, context);
        }
        if (!n->count) {
            char open[32], away[32];
            snprintf(open, sizeof(open), "%d %d", MEGLER_NOTIFICATION_PRESSED, MEGLER_NOTIFICATION_OPENS);
            snprintf(away, sizeof(away), "%d %d", MEGLER_NOTIFICATION_PUT_AWAY, MEGLER_NOTIFICATION_ACTS);
            notification_message_add_prompt_choice(m, "Open", open);
            notification_message_add_prompt_choice(m, "Close", away);
        }
        r = notification_alert(m);
    } else {
        /* (One of usual importance while its app is in front: Android shows no banner of it and sounds it.) */
        if ((n->how & MEGLER_NOTIFICATION_SILENT) || (n->how & (MEGLER_NOTIFICATION_QUIET | MEGLER_NOTIFICATION_HEARD)) == MEGLER_NOTIFICATION_QUIET) {
            const char *s = silence();
            if (s) notification_message_set_sound_url(m, s);
        }
        notification_message_set_invocation_action(m, "bb.action.OPEN");
        if (n->apk) {
            char uri[1000];
            snprintf(uri, sizeof(uri), "file://%s", n->apk);
            notification_message_set_invocation_target(m, "megler.library.apk");
            notification_message_set_invocation_type(m, "application/vnd.android.package-archive");
            notification_message_set_invocation_payload_uri(m, uri);
        } else {
            snprintf(data, sizeof(data), "%s%s", MEGLER_NOTIFICATION_PREFIX, n->key);
            notification_message_set_invocation_target(m, g_target);
            notification_message_set_invocation_type(m, "application/x-megler");
            notification_message_set_invocation_payload(m, data, (int)strlen(data));
        }
        r = notification_notify(m);
    }
    player_log("notifications: %s %s%s (%s)", alert ? "an alert" : "one", id, (n->how & MEGLER_NOTIFICATION_HEARD) ? ", to be heard" : (n->how & MEGLER_NOTIFICATION_QUIET) ? ", quiet" : (n->how & MEGLER_NOTIFICATION_SILENT) ? ", silent" : "",
               r == BPS_SUCCESS ? "given to the Hub" : "not taken");
    notification_message_destroy(&m);
}

bool player_notices_allowed(void) { return g_service > 0; }

void player_notices_apply(void)
{
    notice *n, *next;
    if (!g_target[0]) return;
    if (!g_service) {
        g_service = notification_request_events(0) == BPS_SUCCESS ? 1 : -1;
        if (g_service < 0) player_log("notifications: BlackBerry 10 takes none from this app: its BAR does not ask the permission post_notification (Update All in Megler makes it again)");
    }
    pthread_mutex_lock(&g_lock);
    n = g_first;
    g_first = NULL;
    g_last = &g_first;
    pthread_mutex_unlock(&g_lock);
    for (; n; n = next) {
        next = n->next;
        if (g_service > 0) {
            if (n->hide) {
                take_away(n->key);
                player_hub_read(n->key);
            } else show_now(n);
        }
        free(n->title);
        free(n->text);
        free(n->apk);
        free(n);
    }
}

/* The app's own window to the front: its invoke target, as its icon on the home screen would. */
static void to_front(void)
{
    navigator_invoke_invocation_t *inv = NULL;
    if (navigator_invoke_invocation_create(&inv) != BPS_SUCCESS) return;
    navigator_invoke_invocation_set_target(inv, g_target);
    navigator_invoke_invocation_set_action(inv, "bb.action.OPEN");
    navigator_invoke_invocation_set_type(inv, "application/x-megler");
    if (navigator_invoke_invocation_send(inv) != BPS_SUCCESS) player_log("notifications: the app could not be brought to the front");
    navigator_invoke_invocation_destroy(inv);
}

/* What the user did with one, told to the app where it runs; else, where the notification itself was pressed, kept for its start. */
static void answer(const char *key, int what)
{
    char page[80];
    if (megler_notification_answer(key, what, NULL)) return;
    if (what != MEGLER_NOTIFICATION_PRESSED) return;
    snprintf(page, sizeof(page), "%s%s", MEGLER_NOTIFICATION_PREFIX, key);
    megler_start_activity(page);
}

bool player_notices_event(bps_event_t *ev)
{
    if (g_service <= 0 || bps_event_get_domain(ev) != notification_get_domain()) return false;
    switch (notification_event_get_response(ev)) {
    case NOTIFICATION_ERROR: {
        const char *id = notification_event_get_request_id(ev);
        player_log("notifications: BlackBerry 10 refused %s", id ? id : "one");
        break;
    }
    case NOTIFICATION_CHOICE: {
        const char *key = notification_event_get_item_id(ev), *context = notification_event_get_context(ev);
        int number, kind;
        if (!key || !context || sscanf(context, "%d %d", &number, &kind) != 2) break;
        player_log("notifications: a button of an alert was pressed");
        if (kind == MEGLER_NOTIFICATION_OPENS) to_front();
        answer(key, number);
        break;
    }
    default:
        break;
    }
    return true;
}

/* One of the app's chats was pressed in the Hub: from any thread. */
void player_notice_pressed(const char *key)
{
    player_log("notifications: a chat was pressed in the Hub");
    answer(key, MEGLER_NOTIFICATION_PRESSED);
}

static bool package_ok(const char *name)
{
    const char *p;
    if (!name || !name[0] || name[0] == '.' || strlen(name) > 200) return false;
    for (p = name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '_' || *p == '-'))
            return false;
    return true;
}

static bool own_package(char *out, size_t cap)
{
    const char *mine = g_target;
    size_t len;
    if (!cap || !mine[0] || strncmp(mine, "megler.", 7) || strlen(mine) <= 12 || strcmp(mine + strlen(mine) - 5, ".open")) return false;
    len = strlen(mine) - 12;
    if (len >= cap) return false;
    memcpy(out, mine + 7, len);
    out[len] = 0;
    return package_ok(out);
}

/* An FCM notification pnsagent posted was pressed: its click is staged for the app and acknowledged. */
static bool fcm_click(const void *data, size_t len)
{
    player_push_click click;
    char own[200];
    char *message;
    if (!player_push_click_parse(data, len, &click)) {
        player_log("notifications: an FCM notification's click marker could not be read");
        return true;
    }
    if (!own_package(own, sizeof(own))) {
        player_log("notifications: an FCM notification was pressed before the app's target was known");
        player_push_click_free(&click);
        return true;
    }
    if (strcmp(own, click.package)) {
        player_log("notifications: an FCM notification for another app was pressed");
        player_push_click_free(&click);
        return true;
    }
    message = player_push_message_json(click.id, click.package);
    if (player_push_stage_click(&click, message)) {
        if (player_push_ack(click.id, click.package, "clicked")) player_log("notifications: an FCM notification was pressed");
        else player_log("notifications: an FCM notification's ack could not be written");
        megler_start_activity(MEGLER_PUSH_REQUEST);
    } else {
        player_log("notifications: an FCM notification's click could not be staged for the app");
    }
    free(message);
    player_push_click_free(&click);
    return true;
}

/* An invocation of this app's that an item of the Hub made (show_now's data): taken; others left as they are. */
bool player_notices_invoked(bps_event_t *ev)
{
    const navigator_invoke_invocation_t *inv = navigator_invoke_event_get_invocation(ev);
    const char *data = inv ? (const char *)navigator_invoke_invocation_get_data(inv) : NULL;
    const int n = inv ? navigator_invoke_invocation_get_data_length(inv) : 0, prefix = (int)strlen(MEGLER_NOTIFICATION_PREFIX);
    const char *type = inv ? navigator_invoke_invocation_get_type(inv) : NULL;
    char key[24];
    if (type && !strcmp(type, "application/vnd.megler.fcm")) return fcm_click(data, n > 0 ? (size_t)n : 0);
    if (type && !strcmp(type, "application/x-megler") && data && n > prefix && strncmp(data, MEGLER_NOTIFICATION_PREFIX, (size_t)prefix)
        && (data[0] == '{' || (n >= 4 && !memcmp(data, "eyJ", 3)))) {
        /* (pnsagent may use Megler's existing invoke type: its payload is the JSON marker, raw or base64.) */
        return fcm_click(data, (size_t)n);
    }
    if (!data || n <= prefix || n - prefix >= (int)sizeof(key) || strncmp(data, MEGLER_NOTIFICATION_PREFIX, (size_t)prefix)) return false;
    memcpy(key, data + prefix, (size_t)(n - prefix));
    key[n - prefix] = 0;
    player_log("notifications: one was pressed in the Hub");
    answer(key, MEGLER_NOTIFICATION_PRESSED);
    return true;
}
