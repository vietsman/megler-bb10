/*
 * test-permissions.c: app/bb10/permissions.c on a PC, with a dialog, a settings' file and a main loop of the test's own (tools/test-permissions.sh).
 * What it looks at: a question nobody answers. It must not be kept as the user's no, its dialog must go before the next question is shown, a late touch
 * of it must answer nothing, and a thread that waits for its turn must have it.
 */
#ifndef QUESTION_S
#define QUESTION_S 1
#endif
#include PERMISSIONS_C
#include <stdarg.h>

static int g_failed, g_checks;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("line %d: %s\n", __LINE__, #x); } } while (0)

struct dialog { int shown; char text[1024]; };
static struct dialog g_dialogs[16];
static int g_made, g_gone;
static pthread_mutex_t g_test = PTHREAD_MUTEX_INITIALIZER;
static char g_kept[8][2][300];
static struct { dialog_instance_t d; int index; } g_ev;

int dialog_create_alert(dialog_instance_t *d) { *d = (dialog_instance_t)&g_dialogs[g_made++]; return BPS_SUCCESS; }
int dialog_set_alert_message_text(dialog_instance_t d, const char *t) { snprintf(((struct dialog *)d)->text, 1024, "%s", t); return BPS_SUCCESS; }
int dialog_set_title_text(dialog_instance_t d, const char *t) { (void)d; (void)t; return BPS_SUCCESS; }
int dialog_add_button(dialog_instance_t d, const char *l, bool e, const char *c, bool v) { (void)d; (void)l; (void)e; (void)c; (void)v; return BPS_SUCCESS; }
int dialog_set_cancel_required(dialog_instance_t d, bool c) { (void)d; (void)c; return BPS_SUCCESS; }
static int g_no_dialogs;
int dialog_show(dialog_instance_t d) { if (g_no_dialogs) return BPS_FAILURE; ((struct dialog *)d)->shown = 1; return BPS_SUCCESS; }
int dialog_cancel(dialog_instance_t d) { ((struct dialog *)d)->shown = 0; return BPS_SUCCESS; }
int dialog_destroy(dialog_instance_t d) { ((struct dialog *)d)->shown = 0; g_gone++; return BPS_SUCCESS; }
int dialog_request_events(int f) { (void)f; return BPS_SUCCESS; }
int dialog_get_domain(void) { return 7; }
int bps_event_get_domain(bps_event_t *e) { (void)e; return 7; }
unsigned int bps_event_get_code(bps_event_t *e) { (void)e; return DIALOG_RESPONSE; }
dialog_instance_t dialog_event_get_dialog_instance(bps_event_t *e) { (void)e; return g_ev.d; }
int dialog_event_get_selected_index(bps_event_t *e) { (void)e; return g_ev.index; }

void player_log(const char *f, ...) { (void)f; }
void player_wake(void) {}
const char *player_language(void) { return "en"; }
const char *player_setting(const char *package, const char *key, char *out, size_t cap)
{
    char k[300];
    char *r = NULL;
    int i;
    if (package) snprintf(k, sizeof(k), "app.%s.%s", package, key); else snprintf(k, sizeof(k), "megler.%s", key);
    pthread_mutex_lock(&g_test);
    for (i = 0; i < 8; i++) if (!strcmp(g_kept[i][0], k)) { snprintf(out, cap, "%s", g_kept[i][1]); r = out; }
    pthread_mutex_unlock(&g_test);
    return r;
}
void player_setting_set(const char *key, const char *value)
{
    int i;
    pthread_mutex_lock(&g_test);
    for (i = 0; i < 8; i++) if (!g_kept[i][0][0] || !strcmp(g_kept[i][0], key)) break;
    snprintf(g_kept[i][0], 300, "%s", key);
    snprintf(g_kept[i][1], 300, "%s", value);
    pthread_mutex_unlock(&g_test);
}

static int g_result[2] = { -9, -9 };
static void *ask_phone(void *u) { (void)u; g_result[0] = s_permission(NULL, "phone", true); return NULL; }
static void *ask_sms(void *u) { (void)u; g_result[1] = s_permission(NULL, "sms", true); return NULL; }

static struct dialog *shown(void)
{
    int i;
    for (i = g_made - 1; i >= 0; i--) if (g_dialogs[i].shown) return &g_dialogs[i];
    return NULL;
}
static int shown_count(void) { int i, n = 0; for (i = 0; i < g_made; i++) n += g_dialogs[i].shown; return n; }
/* The main loop's turns for `ms`, or until `until` dialogs were made. */
static void turns(int ms, int until)
{
    for (; ms > 0 && (until < 0 || g_made < until); ms -= 10) { player_permissions_apply(); usleep(10000); }
}
static void touch(struct dialog *d, int index) { g_ev.d = (dialog_instance_t)d; g_ev.index = index; player_permissions_event(NULL); }
static char *kept(const char *group, char *out)
{
    char k[100];
    snprintf(k, sizeof(k), "permission.%s", group);
    if (!player_setting("a.b", k, out, 32)) out[0] = 0;
    return out;
}

int main(void)
{
    pthread_t a, b;
    struct dialog *first, *d;
    char k[32];
    alarm(20);
    setvbuf(stdout, NULL, _IONBF, 0);
    player_permissions_app("a.b", "App");
    /* A question nobody answers, and another thread's behind it. */
    pthread_create(&a, NULL, ask_phone, NULL);
    turns(500, 1);
    first = shown();
    CHECK(first != NULL);
    pthread_create(&b, NULL, ask_sms, NULL);
    turns(QUESTION_S * 1000 + 700, 2);
    CHECK(g_result[0] == MEGLER_PERMISSION_DENIED);
    CHECK(!strcmp(kept("phone", k), ""));
    CHECK(g_made == 2);                 /* the second question is shown, */
    CHECK(shown_count() == 1);          /* alone, */
    touch(first, 1);                    /* and a late touch of the first is no answer to it */
    usleep(100000);
    CHECK(g_result[1] == -9);
    d = shown();
    if (d && d != first) touch(d, 0);
    turns(300, -1);
    CHECK(g_result[1] == MEGLER_PERMISSION_DENIED);
    CHECK(!strcmp(kept("sms", k), "denied"));
    if (g_result[1] == -9) { printf("the second thread waits for good\n%d checks, %d failed\n", g_checks, g_failed); return 1; }
    pthread_join(a, NULL);
    pthread_join(b, NULL);
    /* Asked again it is asked, and allowed; the other's second no is for good. */
    pthread_create(&a, NULL, ask_phone, NULL);
    turns(500, 3);
    d = shown();
    CHECK(d != NULL);
    if (d) touch(d, 1);
    pthread_join(a, NULL);
    CHECK(g_result[0] == MEGLER_PERMISSION_GRANTED && !strcmp(kept("phone", k), "granted"));
    pthread_create(&b, NULL, ask_sms, NULL);
    turns(500, 4);
    d = shown();
    CHECK(d != NULL);
    if (d) touch(d, 0);
    pthread_join(b, NULL);
    CHECK(g_result[1] == MEGLER_PERMISSION_DENIED_FIXED && !strcmp(kept("sms", k), "denied-fixed"));
    CHECK(shown_count() == 0);
    /* Where BlackBerry shows no dialog the app hears no at once, and it is not kept. */
    g_no_dialogs = 1;
    memset(g_kept, 0, sizeof(g_kept));
    g_result[0] = -9;
    pthread_create(&a, NULL, ask_phone, NULL);
    turns(300, 5);
    turns(100, -1);
    CHECK(g_result[0] == MEGLER_PERMISSION_DENIED && !strcmp(kept("phone", k), ""));
    g_no_dialogs = 0;
    pthread_join(a, NULL);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
