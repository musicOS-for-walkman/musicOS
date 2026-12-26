/* audio_out_sdl.c - desktop output: SDL3 stream, software volume.
 *
 * See audio_output.h for why this is a separate file.  The device build links
 * audio_out_alsa.c instead; both implement audio_out_ops.
 */
#include "daemon/audio/engine.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/channel_dsp.h"
#include "shared/log.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>


/* Desktop build: SDL3 audio stream (PulseAudio/PipeWire/CoreAudio) and
 * software volume.  No ALSA mixer, no DAC volume table. */
static SDL_AudioStream *g_stream;
static SDL_AudioDeviceID g_dev;
static Uint32 g_dev_bytes_per_sec;

/* Output-session state (ADR-0091 stage 1): owned by whoever holds the
 * device, not by the engine. */
static struct {
    int run;
    OutputSpec spec;
    long xruns;
} g_sess;

static long out_xruns(void) {
    return g_sess.xruns;
}

static int out_open(OutputSpec *spec) {
    if (g_stream) return 0;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        LOG_I("audio", "SDL audio init: %s\n", SDL_GetError());
        return -1;
    }
    SDL_AudioSpec want;
    SDL_zero(want);
    want.freq = (int)spec->rate;
    want.format = SDL_AUDIO_S32; /* full-scale int32, same as the engine */
    want.channels = (int)spec->channels;
    g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                         &want, NULL, NULL);
    if (!g_stream) {
        LOG_I("audio", "SDL_OpenAudioDeviceStream: %s\n", SDL_GetError());
        return -1;
    }
    g_dev = SDL_GetAudioStreamDevice(g_stream);

    /* The stream was opened with the source rate/channels; SDL converts to
     * the physical device.  Do NOT write the device format back into spec:
     * writer allocated `out` with the source channel count, and out_write()
     * sized SDL_PutAudioStreamData() from spec.channels.  A 5.1 device then
     * read past the stereo buffer. */
    SDL_AudioSpec have;
    int sample_frames = 0;
    unsigned dev_rate = spec->rate, dev_ch = (unsigned)spec->channels;
    if (SDL_GetAudioDeviceFormat(g_dev, &have, &sample_frames)) {
        dev_rate = (unsigned)have.freq;
        dev_ch = (unsigned)have.channels;
    }
    spec->bits = 32;
    g_dev_bytes_per_sec = (Uint32)spec->rate * (Uint32)spec->channels * 4u;
    SDL_ResumeAudioStreamDevice(g_stream);
    g_sess.spec = *spec;
    g_sess.run = 1;
    g_sess.xruns = 0;
    LOG_I("audio", "SDL stream %u Hz %u ch S32 -> device %u Hz %u ch\n",
            spec->rate, spec->channels, dev_rate, dev_ch);
    return 0;
}

static void out_close(int drain) {
    g_sess.run = 0;
    if (!g_stream) return;
    if (drain) {
        /* Let the queued tail reach the device before closing. */
        int waited = 0;
        while (SDL_GetAudioStreamQueued(g_stream) > 0 && waited < 2000) {
            usleep(2000);
            waited += 2;
        }
    }
    SDL_ClearAudioStream(g_stream);
    SDL_DestroyAudioStream(g_stream);
    g_stream = NULL;
    g_dev = 0;
    g_dev_bytes_per_sec = 0;
}

static int out_prepare(void) {
    if (!g_stream) return -1;
    SDL_ClearAudioStream(g_stream);
    SDL_ResumeAudioStreamDevice(g_stream);
    return 0;
}

static int out_start(void) {
    if (!g_stream) return -1;
    SDL_ResumeAudioStreamDevice(g_stream);
    return 0;
}

static int out_drop(void) {
    if (!g_stream) return -1;
    SDL_ClearAudioStream(g_stream);
    return 0;
}

static int out_pause(int enable) {
    if (!g_stream) return -1;
    if (enable)
        SDL_PauseAudioStreamDevice(g_stream);
    else
        SDL_ResumeAudioStreamDevice(g_stream);
    return 0;
}

static ssize_t out_write(const int32_t *buf, size_t frames) {
    if (!g_stream) return -1;
    int cap = (int)(g_dev_bytes_per_sec / 4); /* ~250 ms queued */
    while (g_stream && g_sess.run && SDL_GetAudioStreamQueued(g_stream) > cap)
        usleep(2000);
    if (!g_stream || !g_sess.run) return 0;
    int mono = audio_settings_mono();
    int balance = audio_settings_balance();
    if (mono || balance != 0) {
        int ch = g_sess.spec.channels;
        int32_t tmp[1024 * 2];
        size_t off = 0;
        while (off < frames) {
            size_t chunk = frames - off;
            if (ch == 2 && chunk > 1024) chunk = 1024;
            else if (ch > 2 && chunk * (size_t)ch > 2048) chunk = 2048 / (size_t)ch;
            if (chunk == 0) break;
            memcpy(tmp, buf + off * (size_t)ch, chunk * (size_t)ch * sizeof(int32_t));
            audio_channel_process_s32(tmp, chunk, ch, mono, balance);
            if (!SDL_PutAudioStreamData(g_stream, tmp,
                                        (int)(chunk * (size_t)ch * sizeof(int32_t))))
                return -1;
            off += chunk;
        }
        return (ssize_t)frames;
    }
    if (!SDL_PutAudioStreamData(g_stream, buf,
                                (int)(frames * (size_t)g_sess.spec.channels *
                                      sizeof(int32_t))))
        return -1;
    return (ssize_t)frames;
}

static long out_delay_frames_local(void) {
    if (!g_stream || g_dev_bytes_per_sec == 0) return 0;
    return (long)(SDL_GetAudioStreamQueued(g_stream) /
                  (Uint32)(g_sess.spec.channels * 4));
}

static int out_device_settable(void) {
    return g_stream == NULL;
}

/* Software volume: audio.c keeps g_hw_volume == 0 and scales samples. */
static int out_volume_table_ready(void) { return -1; }
static void out_hw_volume_set(int volume, int trim_steps) {
    (void)volume;
    (void)trim_steps;
}
static void out_hw_volume_raw_set(int raw) {
    static int warned;
    if (!warned && raw >= 0) {
        LOG_I("audio", "host: raw DAC step %d has no hardware table\n", raw);
        warned = 1;
    }
}
static void out_mixer_prepare(int is_bt) { (void)is_bt; }
static void out_refresh_mixer(void) {}

const AudioOutputOps audio_out_ops = {
    .open = out_open,
    .close = out_close,
    .prepare = out_prepare,
    .start = out_start,
    .drop = out_drop,
    .pause = out_pause,
    .write = out_write,
    .delay_frames = out_delay_frames_local,
    .device_settable = out_device_settable,
    .volume_table_ready = out_volume_table_ready,
    .hw_volume_set = out_hw_volume_set,
    .hw_volume_raw_set = out_hw_volume_raw_set,
    .mixer_prepare = out_mixer_prepare,
    .refresh_mixer = out_refresh_mixer,
    .xruns = out_xruns,
};
