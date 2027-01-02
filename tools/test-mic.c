/*
 * The phone's microphone (app/bb10/mic.c) tried on a PC, with a stand-in for BlackBerry 10's sound service that hears a ramp by the clock: how much of it comes at once, and what becomes of it as
 * a read is refused, as the device is gone for a while, and as another recording wants it in another form.
 *
 *     gcc -std=gnu11 -Wall -g -fsanitize=address,undefined -Itools/pc -Iapp/bb10 -Icore/include -o /tmp/test-mic tools/test-mic.c -lpthread && /tmp/test-mic
 */
#define _GNU_SOURCE
#define PLAYER_QSA_H                         /* (its registers are ARM's) */
#define MIC_AGAIN_MS 50
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/asoundlib.h>
ssize_t snd_pcm_plugin_read(snd_pcm_t *pcm, void *data, size_t bytes);
#define qsa_read snd_pcm_plugin_read
#include "../app/bb10/mic.c"

static int g_checks, g_failed;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); } } while (0)
static long long us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000000 + t.tv_nsec / 1000; }
static char g_said[8192];
void player_log(const char *fmt, ...) { va_list ap; const size_t n = strlen(g_said); va_start(ap, fmt); vsnprintf(g_said + n, sizeof(g_said) - n - 2, fmt, ap); va_end(ap); strcat(g_said, "\n"); }
static bool g_allowed = true;
bool player_permitted(const char *group) { return g_allowed && !strcmp(group, "microphone"); }
const char *snd_strerror(int e) { return strerror(-e); }

/* The phone. */
struct snd_pcm { int rate, channels, frag; long long begun, read; bool broken; };
static volatile int g_open, g_opens, g_refuse, g_away, g_closed;
int snd_pcm_open_preferred(snd_pcm_t **pcm, int *card, int *device, int mode)
{
    if (mode != SND_PCM_OPEN_CAPTURE || g_away) return -ENODEV;
    *card = *device = 0;
    *pcm = calloc(1, sizeof(**pcm));
    g_opens++;
    return 0;
}
int snd_pcm_plugin_params(snd_pcm_t *pcm, snd_pcm_channel_params_t *p)
{
    if (g_open) { p->why_failed = 10; return -EINVAL; }
    g_open++;
    pcm->rate = p->format.rate;
    pcm->channels = p->format.voices;
    pcm->frag = (int)((long long)pcm->rate * 1024 / 48000) * 2 * pcm->channels;
    pcm->begun = us();
    return 0;
}
int snd_pcm_plugin_setup(snd_pcm_t *pcm, snd_pcm_channel_setup_t *s) { s->buf.block.frag_size = pcm->frag; s->buf.block.frags = 9; return 0; }
int snd_pcm_plugin_prepare(snd_pcm_t *pcm, int channel) { (void)channel; pcm->broken = false; pcm->begun = us(); pcm->read = 0; return 0; }
int snd_pcm_close(snd_pcm_t *pcm) { if (pcm->rate) g_open--; g_closed++; free(pcm); return 0; }
ssize_t snd_pcm_plugin_read(snd_pcm_t *pcm, void *data, size_t bytes)
{
    const long long frames = (long long)bytes / (2 * pcm->channels), whole = (pcm->read + frames + pcm->frag / (2 * pcm->channels) - 1) / (pcm->frag / (2 * pcm->channels)) * (pcm->frag / (2 * pcm->channels));
    const long long due = pcm->begun + whole * 1000000 / pcm->rate;
    int i;
    if (g_refuse > 0) { g_refuse--; pcm->broken = true; }
    if (g_away || pcm->broken) return -EIO;
    while (us() < due) usleep(500);
    for (i = 0; i < frames * pcm->channels; i++) ((int16_t *)data)[i] = (int16_t)(pcm->read + i / pcm->channels);
    pcm->read += frames;
    return (ssize_t)bytes;
}

/* The app. */
static volatile long long g_frames, g_last, g_longest;
static volatile int g_most, g_breaks, g_form = 1;
static int16_t g_next;
void megler_microphone_push(const int16_t *s, int frames)
{
    const long long now = us();
    int i;
    if (g_last && now - g_last > g_longest) g_longest = now - g_last;
    g_last = now;
    if (frames > g_most) g_most = frames;
    for (i = 0; i < frames; i++, g_next++) if (s[i * g_form] != g_next) g_breaks++, g_next = s[i * g_form];
    g_frames += frames;
}
static void again(int form) { g_frames = g_last = g_longest = 0; g_most = g_breaks = 0; g_form = form; g_next = 0; g_said[0] = 0; }
static bool said(const char *what) { return strstr(g_said, what) != NULL; }

int main(void)
{
    static const struct { int rate, channels; } k[] = { { 8000, 1 }, { 16000, 1 }, { 44100, 1 }, { 48000, 1 }, { 48000, 2 }, { 11025, 2 } };
    megler_microphone_host h = player_microphone_host();
    int i;
    for (i = 0; i < 6; i++) {
        again(k[i].channels);
        CHECK(h.start(h.user, k[i].rate, k[i].channels));
        usleep(400000);
        h.stop(h.user);
        printf("%5d Hz, %d: %lld frames in 400 ms, %d at once (%.1f ms), the longest wait %.1f ms, %d breaks\n", k[i].rate, k[i].channels, g_frames, g_most, g_most * 1000.0 / k[i].rate, g_longest / 1000.0, g_breaks);
        CHECK(g_most * 1000.0 / k[i].rate < 22 && g_breaks == 0 && g_frames > k[i].rate * 34 / 100 && g_frames <= k[i].rate * 42 / 100);
        CHECK(g_open == 0 && g_opens == g_closed);
    }
    /* A second recording of the same form goes on with the stream there is; one of another form has one of its own. */
    again(1);
    CHECK(h.start(h.user, 16000, 1));
    i = g_opens;
    CHECK(h.start(h.user, 16000, 1) && g_opens == i);
    usleep(100000);
    CHECK(h.start(h.user, 48000, 1) && g_opens == i + 1 && g_open == 1);
    again(1);
    usleep(300000);
    CHECK(g_frames > 48000 * 24 / 100 && g_frames < 48000 * 33 / 100 && g_most == 1024);
    /* A read refused, twice: it goes on by the same stream. */
    i = g_opens;
    g_refuse = 2;
    usleep(200000);
    CHECK(g_opens == i && g_refuse == 0 && !said("anew"));
    again(1);
    usleep(100000);
    CHECK(g_frames > 48000 * 5 / 100);
    /* The device gone for a while. */
    g_away = 1;
    usleep(300000);
    CHECK(said("made anew") && !said("there again"));
    again(1);
    g_away = 0;
    usleep(300000);
    CHECK(said("there again") && g_frames > 48000 * 10 / 100 && g_open == 1);
    h.stop(h.user);
    CHECK(g_open == 0 && g_opens == g_closed && said("reads refused"));
    h.stop(h.user);
    /* The user says no; the phone has none. */
    again(1);
    g_allowed = false;
    CHECK(!h.start(h.user, 16000, 1) && !g_on);
    g_allowed = true;
    g_away = 1;
    CHECK(!h.start(h.user, 16000, 1) && said("none") && !g_on);
    g_away = 0;
    CHECK(h.start(h.user, 16000, 1));
    h.stop(h.user);
    CHECK(g_open == 0 && g_opens == g_closed);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
