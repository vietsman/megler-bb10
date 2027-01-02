/*
 * miccall: what the phone's microphone gives while the sound of the same app is made a call's, as Megler makes it (audio.c, route_apply): the preferred capture stream opened before the change, one opened
 * after it, one whose own handle is a call's, and the device "voice". Each half second's loudness and refused reads. Silence is played, nothing is kept.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <audio/audio_manager_routing.h>
#include <sys/asoundlib.h>
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1000 + (double)t.tv_nsec / 1e6; }
static snd_pcm_t *stream(const char *name, int mode, int rate, int channels, int *frag)
{
    snd_pcm_t *pcm = NULL;
    snd_pcm_channel_params_t p;
    snd_pcm_channel_setup_t setup;
    int card, device, r = name ? snd_pcm_open_name(&pcm, name, mode) : snd_pcm_open_preferred(&pcm, &card, &device, mode);
    const int dir = mode == SND_PCM_OPEN_CAPTURE ? SND_PCM_CHANNEL_CAPTURE : SND_PCM_CHANNEL_PLAYBACK;
    if (r < 0) { printf("  %s not opened: %s\n", name ? name : "preferred", snd_strerror(r)); return NULL; }
    memset(&p, 0, sizeof(p));
    p.channel = dir; p.mode = SND_PCM_MODE_BLOCK; p.start_mode = SND_PCM_START_DATA; p.stop_mode = SND_PCM_STOP_ROLLOVER;
    p.format.interleave = 1; p.format.format = SND_PCM_SFMT_S16_LE; p.format.rate = rate; p.format.voices = channels;
    p.buf.block.frag_size = rate / 50 * 2 * channels; p.buf.block.frags_min = 1; p.buf.block.frags_max = 8;
    if ((r = snd_pcm_plugin_params(pcm, &p)) < 0) { printf("  %s refused: %s, why %u\n", name ? name : "preferred", snd_strerror(r), p.why_failed); snd_pcm_close(pcm); return NULL; }
    memset(&setup, 0, sizeof(setup)); setup.channel = dir; snd_pcm_plugin_setup(pcm, &setup);
    *frag = setup.buf.block.frag_size;
    snd_pcm_plugin_prepare(pcm, dir);
    return pcm;
}
static void hear(const char *what, snd_pcm_t *mic, int frag, int halves)
{
    static short buf[48000];
    int h;
    if (!mic) return;
    for (h = 0; h < halves; h++) {
        const double t = now_ms();
        double sum = 0, longest = 0;
        long n = 0, zeros = 0;
        int bad = 0, max = 0, i;
        while (now_ms() - t < 500 && bad < 5) {
            const double a = now_ms();
            const int r = (int)snd_pcm_plugin_read(mic, buf, (size_t)frag);
            if (now_ms() - a > longest) longest = now_ms() - a;
            if (r <= 0) { bad++; snd_pcm_plugin_prepare(mic, SND_PCM_CHANNEL_CAPTURE); continue; }
            for (i = 0; i < r / 2; i++) { const int x = abs(buf[i]); sum += x; n++; zeros += !x; if (x > max) max = x; }
        }
        printf("  %-34s %5ld samples, average %6.1f, loudest %5d, %3ld%% zeros, %d refused, the longest read %.0f ms\n", what, n, n ? sum / n : 0, max, n ? zeros * 100 / n : 0, bad, longest);
    }
    fflush(stdout);
}
static volatile int g_play = 1;
static snd_pcm_t *g_out;
static int g_frag;
static void *play(void *arg)
{
    static char none[16384];
    (void)arg;
    while (g_play) if (snd_pcm_plugin_write(g_out, none, (size_t)g_frag) <= 0) { snd_pcm_plugin_prepare(g_out, SND_PCM_CHANNEL_PLAYBACK); usleep(20000); }
    return NULL;
}
int main(void)
{
    int fb, fa, fv, fc, r;
    unsigned h = 0, own = 0;
    snd_pcm_t *before = stream(NULL, SND_PCM_OPEN_CAPTURE, 16000, 1, &fb), *after, *voice, *call;
    pthread_t t;
    hear("by itself", before, fb, 2);
    g_out = stream(NULL, SND_PCM_OPEN_PLAYBACK, 44100, 2, &g_frag);
    if (!g_out) return 1;
    pthread_create(&t, NULL, play, NULL);
    hear("something is played", before, fb, 2);
    r = snd_pcm_get_audioman_handle(g_out, &h);
    printf("the output's handle %x (%d)\n", h, r);
    if (!h) { audio_manager_get_handle(AUDIO_TYPE_MULTIMEDIA, 0, false, &h); snd_pcm_set_audioman_handle(g_out, h); }
    r = audio_manager_set_handle_type(h, AUDIO_TYPE_VOICE, AUDIO_DEVICE_DEFAULT, AUDIO_DEVICE_UNCHANGED);
    printf("made a call's, to the earpiece (%d)\n", r);
    hear("opened before it", before, fb, 4);
    after = stream(NULL, SND_PCM_OPEN_CAPTURE, 16000, 1, &fa);
    hear("opened after it", after, fa, 2);
    hear("the one before again", before, fb, 1);
    r = audio_manager_set_handle_type(h, AUDIO_TYPE_VOICE, AUDIO_DEVICE_SPEAKER, AUDIO_DEVICE_UNCHANGED);
    printf("to the loudspeaker (%d)\n", r);
    hear("opened before it", before, fb, 2);
    hear("opened after the call began", after, fa, 1);
    if (before) snd_pcm_close(before);
    if (after) snd_pcm_close(after);
    r = audio_manager_snd_pcm_open_preferred(AUDIO_TYPE_VIDEO_CHAT, &call, &own, NULL, NULL, SND_PCM_OPEN_CAPTURE);
    printf("a capture stream of a video chat's: %d, its handle %x\n", r, own);
    if (r == EOK) {
        snd_pcm_channel_params_t p;
        memset(&p, 0, sizeof(p));
        p.channel = SND_PCM_CHANNEL_CAPTURE; p.mode = SND_PCM_MODE_BLOCK; p.start_mode = SND_PCM_START_DATA; p.stop_mode = SND_PCM_STOP_ROLLOVER;
        p.format.interleave = 1; p.format.format = SND_PCM_SFMT_S16_LE; p.format.rate = 16000; p.format.voices = 1;
        p.buf.block.frag_size = 640; p.buf.block.frags_min = 1; p.buf.block.frags_max = 8;
        if (snd_pcm_plugin_params(call, &p) >= 0) { snd_pcm_plugin_prepare(call, SND_PCM_CHANNEL_CAPTURE); fc = 684; hear("a video chat's", call, fc, 2); }
        snd_pcm_close(call); audio_manager_free_handle(own);
    }
    voice = stream("/dev/snd/voicec", SND_PCM_OPEN_CAPTURE, 16000, 1, &fv);
    hear("the device voice", voice, fv, 2);
    if (voice) snd_pcm_close(voice);
    audio_manager_set_handle_type(h, AUDIO_TYPE_MULTIMEDIA, AUDIO_DEVICE_DEFAULT, AUDIO_DEVICE_UNCHANGED);
    g_play = 0; pthread_join(t, NULL); snd_pcm_close(g_out);
    return 0;
}
