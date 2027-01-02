/*
 * Megler on BlackBerry 10: what the phone's own Shift and Alt have the next key be, in the corner of the app's picture: an arrow for a capital, ALT for the number or sign printed on the key; on blue when it is so for
 * every key until Shift or Alt is touched again.
 *
 * BlackBerry 10 shows such a sign itself, but only over apps whose fields its input method types in (input_service, an IMF session); one of Screen's own gets the keys and nothing else, as vietsman found out on a
 * Classic, whose idea this is. keyboard.c says what is to be shown, gpu.c draws it over the app's picture in the window's own frame.
 *
 * The phone's own pictures are used first: sys.dialogservice's images/keyboard/shift.png, shift_locked.png, alt.png and alt_locked.png, as dialogservice draws them for input_service's KeyboardIndicator. They stay on
 * the phone, none is bundled with Megler: the app cannot read that folder, so a thread started here (cap_phone_thread) has the root helper copy them once into Megler's shared folder (capsule/) and reads them from
 * there. Where the phone's pictures cannot be read, Megler's own drawing of them (below) is the fallback.
 */
#include "player.h"
#include "png.h"
#include "raster.h"
#include "untar.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static volatile int g_state;                    /* PLAYER_CAPSULE_* */

static const char *const k_phone_names[] = { NULL, "shift", "shift_locked", "alt", "alt_locked" };
static unsigned char g_phone_png[4][4096];
static int g_phone_n[4];
static bool g_phone_ready;
static volatile int g_phone_serial;             /* bumped when the phone's own pictures have been read */
static pthread_mutex_t g_phone_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_phone_started;

/* The phone's own pictures, copied once into Megler's shared folder by the root helper and read from there. Any thread. */
static void *cap_phone_thread(void *unused)
{
    static const char dir[] = "/accounts/1000/shared/misc/megler/capsule";
    static const char from[] = "/apps/sys.dialogservice/native/assets/images/keyboard";
    char path[600];
    int i, got = 0;
    (void)unused;
    for (i = 1; i <= 4; i++) {
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s.png", dir, k_phone_names[i]);
        if (stat(path, &st) != 0 || st.st_size < 100 || st.st_size > (off_t)sizeof(g_phone_png[0])) break;
    }
    if (i <= 4) {
        char script[700];
        snprintf(script, sizeof(script), "D=%s; S=%s; mkdir -p $D; for n in shift shift_locked alt alt_locked; do [ -s $S/$n.png ] || continue; rm -f $D/$n.png; cat $S/$n.png > $D/$n.png && chmod 644 $D/$n.png; done", dir, from);
        player_root(script);
    }
    for (i = 1; i <= 4; i++) {
        FILE *f;
        snprintf(path, sizeof(path), "%s/%s.png", dir, k_phone_names[i]);
        if (!(f = fopen(path, "rb"))) continue;
        g_phone_n[i - 1] = (int)fread(g_phone_png[i - 1], 1, sizeof(g_phone_png[0]), f);
        fclose(f);
        if (g_phone_n[i - 1] < 100) g_phone_n[i - 1] = 0;
        else got++;
    }
    pthread_mutex_lock(&g_phone_lock);
    g_phone_ready = got == 4;
    pthread_mutex_unlock(&g_phone_lock);
    player_log("capsule: the phone's own pictures: %d of 4 read%s", got, got == 4 ? "" : " (Megler's own drawn ones are used)");
    if (got > 0) {
        __sync_add_and_fetch(&g_phone_serial, 1);
        megler_redraw();
    }
    return NULL;
}

static void phone_start(void)
{
    pthread_t t;
    if (__sync_lock_test_and_set(&g_phone_started, 1)) return;
    if (pthread_create(&t, NULL, cap_phone_thread, NULL) == 0) pthread_detach(t);
}

void player_capsule_state(int state)
{
    static int said;
    /* (Not before there is something to show: a phone without keys never has it.) */
    if (state != PLAYER_CAPSULE_NONE) phone_start();
    if (__sync_lock_test_and_set(&g_state, state) == state) return;
    if (!said && state != PLAYER_CAPSULE_NONE) {
        said = 1;
        player_log("capsule: Shift or Alt of the phone's keys is shown in the picture's corner");
    }
    /* (The app may have nothing to draw: it is asked for its picture again.) */
    megler_redraw();
}

int player_capsule_wanted(void) { return g_state; }

int player_capsule_phone(void) { return g_phone_serial; }

#define M(x, y) MEGLER_GFX_PATH_MOVE, x, y
#define L(x, y) MEGLER_GFX_PATH_LINE, x, y
#define C(ax, ay, bx, by, x, y) MEGLER_GFX_PATH_CUBIC, ax, ay, bx, by, x, y
#define E_ MEGLER_GFX_PATH_CLOSE

/* On 72 by 72: the ground, 44 wide in the middle, with round corners; the arrow; the bar under it for a lock; the three letters. */
static const float k_ground[] = {
    M(22, 14), L(50, 14), C(54.4f, 14, 58, 17.6f, 58, 22), L(58, 50), C(58, 54.4f, 54.4f, 58, 50, 58), L(22, 58), C(17.6f, 58, 14, 54.4f, 14, 50), L(14, 22), C(14, 17.6f, 17.6f, 14, 22, 14), E_ };
static const float k_arrow[] = { M(36, 21), L(49, 35), L(41.5f, 35), L(41.5f, 45), L(30.5f, 45), L(30.5f, 35), L(23, 35), E_ };
static const float k_bar[] = { M(30.5f, 48), L(41.5f, 48), L(41.5f, 51.5f), L(30.5f, 51.5f), E_ };
static const float k_alt[] = {
    /* A, with the hole over its bar */
    M(17.5f, 43.5f), L(23, 28.5f), L(26.6f, 28.5f), L(32.1f, 43.5f), L(28.9f, 43.5f), L(27.8f, 40.2f), L(21.8f, 40.2f), L(20.7f, 43.5f), E_, M(22.6f, 37.7f), L(27, 37.7f), L(24.8f, 31.2f), E_,
    M(34, 28.5f), L(37, 28.5f), L(37, 40.9f), L(43.4f, 40.9f), L(43.4f, 43.5f), L(34, 43.5f), E_,
    M(42.8f, 28.5f), L(54.6f, 28.5f), L(54.6f, 31.1f), L(50.2f, 31.1f), L(50.2f, 43.5f), L(47.2f, 43.5f), L(47.2f, 31.1f), L(42.8f, 31.1f), E_ };
#undef M
#undef L
#undef C
#undef E_

/* The shape in `color` over what is there. */
static bool over(uint32_t *px, const float *path, size_t count, unsigned color)
{
    static const float same[6] = { 1, 0, 0, 0, 1, 0 };
    enum { SIDE = PLAYER_CAPSULE_SIDE };
    static uint8_t mask[SIDE * SIDE];
    const int box[4] = { 0, 0, SIDE, SIDE };
    size_t i;
    int s;
    memset(mask, 0, sizeof(mask));
    if (!player_raster_mask(path, (int)count, MEGLER_GFX_EVEN_ODD, NULL, same, box, mask, SIDE)) return false;
    for (i = 0; i < sizeof(mask); i++) {
        const unsigned a = (color >> 24) * mask[i] / 255;
        uint32_t was = px[i], is = 0;
        if (!a) continue;
        for (s = 0; s < 32; s += 8) {
            const unsigned full = s == 24 ? 255 : (color >> s) & 255;
            is |= ((full * a + ((was >> s) & 255) * (255 - a) + 127) / 255) << s;
        }
        px[i] = is;
    }
    return true;
}

/* The phone's own picture of `state` (74x84, premultiplied) where it was read; Megler's own drawing (72x72) otherwise. */
bool player_capsule_picture(int state, uint32_t *px, int *w, int *h)
{
    const bool locked = state == PLAYER_CAPSULE_SHIFT_LOCKED || state == PLAYER_CAPSULE_ALT_LOCKED, alt = state == PLAYER_CAPSULE_ALT || state == PLAYER_CAPSULE_ALT_LOCKED;
    static unsigned char png[sizeof(g_phone_png[0])];
    int n = 0;
    bool have = false;
    if (state <= PLAYER_CAPSULE_NONE || state > PLAYER_CAPSULE_ALT_LOCKED) return false;
    pthread_mutex_lock(&g_phone_lock);
    if (g_phone_ready && g_phone_n[state - 1] > 0) {
        n = g_phone_n[state - 1];
        memcpy(png, g_phone_png[state - 1], (size_t)n);
        have = true;
    }
    pthread_mutex_unlock(&g_phone_lock);
    if (have && player_png_decode(png, (size_t)n, px, PLAYER_CAPSULE_PHONE_W, PLAYER_CAPSULE_PHONE_H, PLAYER_CAPSULE_PHONE_W * 4)) {
        if (w) *w = PLAYER_CAPSULE_PHONE_W;
        if (h) *h = PLAYER_CAPSULE_PHONE_H;
        return true;
    }
#define SHAPE(p) (p), sizeof(p) / sizeof((p)[0])
    memset(px, 0, PLAYER_CAPSULE_SIDE * PLAYER_CAPSULE_SIDE * sizeof(*px));
    if (!over(px, SHAPE(k_ground), locked ? 0xE0007FB8u : 0xD0101010u)) return false;
    if (w) *w = PLAYER_CAPSULE_SIDE;
    if (h) *h = PLAYER_CAPSULE_SIDE;
    if (alt) return over(px, SHAPE(k_alt), 0xFFFFFFFFu);
    return over(px, SHAPE(k_arrow), 0xFFFFFFFFu) && (!locked || over(px, SHAPE(k_bar), 0xFFFFFFFFu));
#undef SHAPE
}
