/* QSA's calls app/bb10/audio.c and mic.c make, for tools/test-audio.c and tools/test-mic.c. */
#ifndef PC_ASOUNDLIB_H
#define PC_ASOUNDLIB_H
#include <stdint.h>
#include <sys/types.h>
typedef struct snd_pcm snd_pcm_t;
enum { SND_PCM_OPEN_PLAYBACK = 1, SND_PCM_OPEN_CAPTURE = 2, SND_PCM_CHANNEL_PLAYBACK = 0, SND_PCM_CHANNEL_CAPTURE = 1, SND_PCM_START_DATA = 1, SND_PCM_MODE_BLOCK = 2, SND_PCM_START_GO = 3, SND_PCM_STOP_ROLLOVER = 4, SND_PCM_SFMT_S16_LE = 2, SND_PCM_PARAMS_NO_CHANNEL = 10 };
typedef struct snd_pcm_channel_params_t {
    int channel, mode, start_mode, stop_mode;
    struct { int interleave, format, rate, voices; } format;
    struct { struct { int frag_size, frags_min, frags_max; } block; } buf;
    uint32_t why_failed;
} snd_pcm_channel_params_t;
typedef struct snd_pcm_channel_setup_t {
    int channel;
    struct { struct { int frag_size, frags; } block; } buf;
} snd_pcm_channel_setup_t;
typedef struct snd_pcm_channel_status_t { int channel, status; uint32_t scount; int underrun; } snd_pcm_channel_status_t;
int snd_pcm_open_preferred(snd_pcm_t **pcm, int *card, int *device, int mode);
int snd_pcm_open_name(snd_pcm_t **pcm, const char *name, int mode);
int snd_pcm_plugin_params(snd_pcm_t *pcm, snd_pcm_channel_params_t *p);
int snd_pcm_plugin_setup(snd_pcm_t *pcm, snd_pcm_channel_setup_t *s);
int snd_pcm_plugin_prepare(snd_pcm_t *pcm, int channel);
int snd_pcm_plugin_flush(snd_pcm_t *pcm, int channel);
int snd_pcm_plugin_status(snd_pcm_t *pcm, snd_pcm_channel_status_t *s);
int snd_pcm_playback_go(snd_pcm_t *pcm);
int snd_pcm_close(snd_pcm_t *pcm);
int snd_pcm_get_audioman_handle(snd_pcm_t *pcm, unsigned *handle);
int snd_pcm_set_audioman_handle(snd_pcm_t *pcm, unsigned handle);
const char *snd_strerror(int e);
#endif
