/*
 * The phone's microphone for an app (megler_microphone_host), with BlackBerry 10's QSA.
 *
 * It is read a fragment at a time. The fragments are the hardware's, 21 ms or so whatever is asked for, and a read comes back once all of it is there: read 4096 bytes at a time,
 * as it was, 43 ms of a voice note's sound came at once and then nothing for 43 ms, 128 of a call's at 16 kHz, 256 at 8 kHz. An app of calls takes ten or twenty at a time, and makes out the
 * echo of its own sound by when it comes back.
 *
 * What the phone does besides (probe/miclook.c, probe/miccall.c, a BlackBerry Leap): it has one stream to give, and refuses another while that is open; and as the app's own sound becomes a
 * call's, or a media app's again, one read is refused, and the stream goes on once it is made ready again.
 */
#include "player.h"
#include "qsa.h"

#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef MIC_AGAIN_MS
#define MIC_AGAIN_MS 200
#endif

static snd_pcm_t *g_pcm;                     /* the thread's while it runs */
static pthread_t g_thread;
static volatile int g_on;
static int g_rate, g_channels, g_frag;       /* as the app asked for it, and the bytes of a fragment */

static bool stream_open(bool say)
{
    snd_pcm_channel_params_t p;
    snd_pcm_channel_setup_t setup;
    snd_pcm_t *pcm = NULL;
    int card = 0, device = 0, r;
    if ((r = snd_pcm_open_preferred(&pcm, &card, &device, SND_PCM_OPEN_CAPTURE)) < 0) {
        if (say) player_log("microphone: none (%s)", snd_strerror(r));
        return false;
    }
    memset(&p, 0, sizeof(p));
    p.channel = SND_PCM_CHANNEL_CAPTURE;
    p.mode = SND_PCM_MODE_BLOCK;
    p.start_mode = SND_PCM_START_DATA;
    p.stop_mode = SND_PCM_STOP_ROLLOVER;
    p.format.interleave = 1;
    p.format.format = SND_PCM_SFMT_S16_LE;
    p.format.rate = g_rate;
    p.format.voices = g_channels;
    p.buf.block.frag_size = g_rate / 50 * 2 * g_channels;
    p.buf.block.frags_min = 1;
    p.buf.block.frags_max = 8;
    if ((r = snd_pcm_plugin_params(pcm, &p)) < 0) {
        if (say) player_log("microphone: refused (%s, why %u)", snd_strerror(r), p.why_failed);
        snd_pcm_close(pcm);
        return false;
    }
    memset(&setup, 0, sizeof(setup));
    setup.channel = SND_PCM_CHANNEL_CAPTURE;
    snd_pcm_plugin_setup(pcm, &setup);
    g_frag = setup.buf.block.frag_size > 0 ? (int)setup.buf.block.frag_size : g_rate / 50 * 2 * g_channels;
    g_frag -= g_frag % (2 * g_channels);
    snd_pcm_plugin_prepare(pcm, SND_PCM_CHANNEL_CAPTURE);
    if (say) player_log("microphone: QSA card %d device %d, %d Hz, %d channels, a fragment of %d bytes at a time (%d ms)", card, device, g_rate, g_channels, g_frag, g_frag * 1000 / (g_rate * 2 * g_channels));
    g_pcm = pcm;
    return true;
}

static void *mic_main(void *arg)
{
    struct sched_param sp;
    int16_t *buf = NULL;
    int room = 0, bad = 0, refused = 0;
    (void)arg;
    /* (Above the app's threads, as the output's own: audio.c, out_main. What it is late for is lost.) */
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 19;
    pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
    while (g_on) {
        ssize_t r = -1;
        if (g_pcm) {
            if (room < g_frag) {
                free(buf);
                buf = (int16_t *)malloc((size_t)(room = g_frag));
                if (!buf) break;
            }
            r = qsa_read(g_pcm, buf, (size_t)g_frag);
        }
        if (r > 0) {
            megler_microphone_push(buf, (int)(r / (2 * g_channels)));
            bad = 0;
            continue;
        }
        refused++;
        /* (Once or twice as the sound's way changes. Again and again, the stream is of a device that is gone: another is asked for, now and then, for it is a thread that nothing of the app's gets past.) */
        if (g_pcm && ++bad <= 3) {
            snd_pcm_plugin_prepare(g_pcm, SND_PCM_CHANNEL_CAPTURE);
            continue;
        }
        if (g_pcm) {
            player_log("microphone: it gives nothing any more: its stream is made anew");
            snd_pcm_close(g_pcm);
            g_pcm = NULL;
        }
        if (stream_open(false)) {
            player_log("microphone: there again");
            bad = 0;
        } else usleep(MIC_AGAIN_MS * 1000);
    }
    if (refused) player_log("microphone: %d reads refused while it was open", refused);
    free(buf);
    return NULL;
}

static void MEGLER_CB m_stop(void *user)
{
    (void)user;
    if (!g_on) return;
    g_on = 0;
    pthread_join(g_thread, NULL);
    if (g_pcm) snd_pcm_close(g_pcm);
    g_pcm = NULL;
}

/* (Never two at once: mg_mic.c holds a lock of its own over both.) */
static bool MEGLER_CB m_start(void *user, int rate, int channels)
{
    int r;
    if (g_on && rate == g_rate && channels == g_channels) return true;
    /* (Another recording of the app's has it from now on, and may want it in another form: what the one before was given would be too high or too low, too fast or too slow.) */
    m_stop(user);
    if (!player_permitted("microphone")) return false;
    g_rate = rate;
    g_channels = channels;
    if (!stream_open(true)) return false;
    g_on = 1;
    if ((r = pthread_create(&g_thread, NULL, mic_main, NULL)) != 0) {
        player_log("microphone: no thread for it (%s)", strerror(r));
        g_on = 0;
        snd_pcm_close(g_pcm);
        g_pcm = NULL;
        return false;
    }
    return true;
}

megler_microphone_host player_microphone_host(void)
{
    megler_microphone_host h;
    memset(&h, 0, sizeof(h));
    h.start = m_start;
    h.stop = m_stop;
    return h;
}
