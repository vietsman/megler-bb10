/* miclook: for each rate, number of channels and size of a read: the fragments the phone's microphone gives, how many frames came in a second and a half by the clock, the longest read, reads refused. Loudness alone is looked at; nothing is kept. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/asoundlib.h>
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1000 + (double)t.tv_nsec / 1e6; }
static void one(const char *name, int rate, int channels, int size)
{
    static short buf[2 * 48000];
    snd_pcm_t *mic = NULL;
    snd_pcm_channel_params_t p;
    snd_pcm_channel_setup_t setup;
    snd_pcm_channel_status_t st;
    int card = -1, device = -1, r, max = 0, bad = 0, reads = 0, part = 0, zeros = 0, i, runs = 0;
    long long frames = 0;
    double t0 = now_ms(), t1, first = -1, longest = 0, sum = 0;
    r = name ? snd_pcm_open_name(&mic, name, SND_PCM_OPEN_CAPTURE) : snd_pcm_open_preferred(&mic, &card, &device, SND_PCM_OPEN_CAPTURE);
    if (r < 0) { printf("%-22s %5d %d: not opened: %s\n", name ? name : "preferred", rate, channels, snd_strerror(r)); return; }
    memset(&p, 0, sizeof(p));
    p.channel = SND_PCM_CHANNEL_CAPTURE; p.mode = SND_PCM_MODE_BLOCK; p.start_mode = SND_PCM_START_DATA; p.stop_mode = SND_PCM_STOP_ROLLOVER;
    p.format.interleave = 1; p.format.format = SND_PCM_SFMT_S16_LE; p.format.rate = rate; p.format.voices = channels;
    p.buf.block.frag_size = rate / 50 * 2 * channels; p.buf.block.frags_min = 1; p.buf.block.frags_max = 8;
    if ((r = snd_pcm_plugin_params(mic, &p)) < 0) { printf("%-22s %5d %d: refused: %s, why %u\n", name ? name : "preferred", rate, channels, snd_strerror(r), p.why_failed); snd_pcm_close(mic); return; }
    memset(&setup, 0, sizeof(setup)); setup.channel = SND_PCM_CHANNEL_CAPTURE; snd_pcm_plugin_setup(mic, &setup);
    snd_pcm_plugin_prepare(mic, SND_PCM_CHANNEL_CAPTURE);
    t1 = now_ms();
    while (now_ms() - t1 < 1500 && bad < 20) {
        const double t = now_ms();
        const int want = size ? size : setup.buf.block.frag_size;
        const int n = (int)snd_pcm_plugin_read(mic, buf, (size_t)want);
        if (now_ms() - t > longest) longest = now_ms() - t;
        if (n <= 0) { bad++; snd_pcm_plugin_prepare(mic, SND_PCM_CHANNEL_CAPTURE); continue; }
        if (first < 0) first = now_ms() - t1, frames = -(long long)(n / 2 / channels), t0 = now_ms();
        reads++;
        part += n != want;
        for (i = 0; i < n / 2; i++) { int x = abs(buf[i]); if (x > max) max = x; sum += x; if (!buf[i]) zeros++, runs++; }
        frames += n / 2 / channels;
    }
    memset(&st, 0, sizeof(st)); st.channel = SND_PCM_CHANNEL_CAPTURE; snd_pcm_plugin_status(mic, &st);
    printf("%-22s %5d %d read %5d: card %d device %d, %d fragments of %d; %d reads (%d of another size, %d refused), the first after %3.0f ms, the longest %3.0f; %6.0f frames a second; loudest %5d, average %5.1f, %d%% zeros; overruns %d\n", name ? name : "preferred", rate, channels, size,
           card, device, (int)setup.buf.block.frags, (int)setup.buf.block.frag_size, reads, part, bad, first, longest, frames * 1000.0 / (now_ms() - t0), max, sum / ((double)(reads ? reads : 1) * (size ? size : setup.buf.block.frag_size) / 2), (int)(100.0 * zeros / ((double)(reads ? reads : 1) * (size ? size : setup.buf.block.frag_size) / 2)), st.overrun);
    fflush(stdout);
    snd_pcm_close(mic);
}
int main(void)
{
    static const int rates[] = { 8000, 16000, 44100, 48000 };
    int i, c;
    for (i = 0; i < 4; i++) for (c = 1; c <= 2; c++) one(NULL, rates[i], c, 4096), one(NULL, rates[i], c, 0);
    one("/dev/snd/voicec", 16000, 1, 0), one("/dev/snd/voicec", 48000, 1, 0), one("/dev/snd/pcmPreferredc", 16000, 1, 0);
    return 0;
}
