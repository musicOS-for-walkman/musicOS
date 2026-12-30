/* daemon/audio/fx_stage.c - where the sound effects sit in the audio path.
 *
 * DSEE HX runs in the decoder thread, before the FIFO, because it raises the
 * sample rate and the output has to be opened at the new one.  Vinyl runs in
 * the writer thread, after the FIFO, so its switch is heard at once.
 *
 * Headroom: DSEE HX pushed loud tracks up to 1.5 dB past full scale in trials,
 * so its input is lowered by 2 dB; Vinyl adds about 0.1 dB and gets 0.5 dB
 * (fx.c).  Anything still above full scale is clamped.
 */
#include "daemon/audio/fx.h"
#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/engine.h"
#include "shared/log.h"
#include "shared/wire/fx_proto.h"

#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>

#include <stdatomic.h>
#include <string.h>

#define DSEE_START_WAIT_MS 1500     /* a track may start while the helper loads */

/* Why the last stream is or is not processed; FX_ST_ACTIVE when it is. */
static atomic_int g_state[FX_COUNT];

static int wanted(FxKind k) {
    if (audio_settings_fx(AUDIO_FX_BYPASS)) return 0;
    return audio_settings_fx(k == FX_VINYL ? AUDIO_FX_VINYL : AUDIO_FX_DSEE);
}

void audio_fx_apply(void) {
    for (int k = 0; k < FX_COUNT; k++) fx_client_want((FxKind)k, wanted((FxKind)k));
}

void audio_fx_dsee_changed(void) {
    char path[sizeof(g_eng.path)];
    audio_fx_apply();
    if (!audio_active() || audio_cal_active() || audio_output_is_remote() ||
        audio_mix_active()) return;
    if (audio_current_path(path, sizeof(path)) != 0) return;
    double at = audio_position_seconds();
    int rc = audio_paused() ? audio_start_at_paused(path, at) : audio_start_at(path, at);
    if (rc != 0) LOG_I("fx", "reopen at %.1f s failed\n", at);
}

FxStatus audio_fx_status(FxKind kind) {
    if (!wanted(kind)) return FX_ST_OFF;
    if (fx_client_failed(kind)) return FX_ST_FAILED;
    if (!audio_active()) return FX_ST_IDLE;
    return (FxStatus)atomic_load(&g_state[kind]);
}

/* ---- DSEE HX (decoder thread) ----------------------------------------- */

static struct {
    int ratio;              /* output frames per source frame */
    int rate, block;
    int lost;               /* helper gone: plain resampling keeps the rate */
    struct SwrContext *swr;
    size_t have;
    int32_t in[512 * 2];
    int32_t out[FX_MAX_FRAMES * 2];
} g_dsee = { .ratio = 1 };

static int same_rate_family(int rate) { return rate == 44100 || rate == 48000; }

int dsee_stage_open(int rate, int channels, int local) {
    if (g_dsee.swr) swr_free(&g_dsee.swr);
    g_dsee.ratio = 1;
    g_dsee.lost = 0;
    g_dsee.have = 0;
    if (!wanted(FX_DSEE)) return 1;
    if (!local) { atomic_store(&g_state[FX_DSEE], FX_ST_OUTPUT); return 1; }
    if (!same_rate_family(rate) || channels != 2) {
        atomic_store(&g_state[FX_DSEE], FX_ST_FORMAT);
        return 1;
    }
    if (!fx_client_ready(FX_DSEE, DSEE_START_WAIT_MS) ||
        fx_client_config(FX_DSEE, audio_settings_fx(AUDIO_FX_DSEE_MODE), rate) != 0) {
        atomic_store(&g_state[FX_DSEE], FX_ST_FAILED);
        return 1;
    }
    atomic_store(&g_state[FX_DSEE], FX_ST_ACTIVE);
    g_dsee.rate = rate;
    g_dsee.block = fx_block_frames(rate);
    g_dsee.ratio = 4;
    return g_dsee.ratio;
}

/* The output is already open at four times the source rate, so without the
 * helper the stream still has to be brought there. */
static int plain_upsample(int frames) {
    if (!g_dsee.swr) {
        AVChannelLayout st = AV_CHANNEL_LAYOUT_STEREO;
        if (swr_alloc_set_opts2(&g_dsee.swr, &st, AV_SAMPLE_FMT_S32,
                                g_dsee.rate * g_dsee.ratio, &st, AV_SAMPLE_FMT_S32,
                                g_dsee.rate, 0, NULL) < 0 || swr_init(g_dsee.swr) < 0) {
            if (g_dsee.swr) swr_free(&g_dsee.swr);
            memset(g_dsee.out, 0, sizeof(g_dsee.out));
            return frames * g_dsee.ratio;
        }
    }
    uint8_t *out = (uint8_t *)g_dsee.out;
    const uint8_t *in = (const uint8_t *)g_dsee.in;
    int got = swr_convert(g_dsee.swr, &out, FX_MAX_FRAMES, &in, frames);
    return got < 0 ? 0 : got;
}

static int run_block(int hw, size_t keep) {
    int got = g_dsee.lost ? -1 : fx_client_process(FX_DSEE, g_dsee.in, g_dsee.out);
    if (got < 0) {
        if (!g_dsee.lost) atomic_store(&g_state[FX_DSEE], FX_ST_FAILED);
        g_dsee.lost = 1;
        got = plain_upsample(g_dsee.block);
    }
    g_dsee.have = 0;
    size_t n = (size_t)got;
    if (n > keep) n = keep;
    return fifo_push(g_dsee.out, n, 2, hw);
}

int dsee_stage_push(const int32_t *pcm, size_t frames, int hw) {
    if (g_dsee.ratio == 1) return fifo_push(pcm, frames, g_eng.channels, hw);
    while (frames > 0) {
        size_t n = (size_t)g_dsee.block - g_dsee.have;
        if (n > frames) n = frames;
        memcpy(g_dsee.in + g_dsee.have * 2, pcm, n * 2 * sizeof(int32_t));
        g_dsee.have += n;
        pcm += n * 2;
        frames -= n;
        if (g_dsee.have == (size_t)g_dsee.block &&
            run_block(hw, FX_MAX_FRAMES) < 0) return -1;
    }
    return 0;
}

size_t dsee_stage_pending(void) { return g_dsee.have * (size_t)g_dsee.ratio; }

void dsee_stage_seek(void) {
    g_dsee.have = 0;
    if (g_dsee.ratio > 1 && !g_dsee.lost && fx_client_reset(FX_DSEE) != 0) {
        g_dsee.lost = 1;
        atomic_store(&g_state[FX_DSEE], FX_ST_FAILED);
    }
}

void dsee_stage_finish(int hw) {
    if (g_dsee.ratio > 1 && g_dsee.have > 0) {
        size_t real = dsee_stage_pending();
        memset(g_dsee.in + g_dsee.have * 2, 0,
               ((size_t)g_dsee.block - g_dsee.have) * 2 * sizeof(int32_t));
        (void)run_block(hw, real);
    }
}

/* ---- Vinyl Processor (writer thread) ---------------------------------- */

int vinyl_stage_block(int rate, int channels, int local) {
    static int cfg_type, cfg_rate;
    int why = FX_ST_ACTIVE, block = fx_block_frames(rate);
    if (!wanted(FX_VINYL)) { cfg_type = 0; return 0; }
    if (!local) why = FX_ST_OUTPUT;
    else if (!block || channels != 2) why = FX_ST_FORMAT;
    else if (!fx_client_ready(FX_VINYL, 0)) {
        /* Still loading is not a failure; it joins in when ready. */
        why = fx_client_failed(FX_VINYL) ? FX_ST_FAILED : FX_ST_IDLE;
        cfg_type = 0;
    } else {
        int type = audio_settings_fx(AUDIO_FX_VINYL_TYPE);
        if (type != cfg_type || rate != cfg_rate) {
            if (fx_client_config(FX_VINYL, type, rate) != 0) why = FX_ST_FAILED;
            else { cfg_type = type; cfg_rate = rate; }
        }
    }
    if (why == FX_ST_FAILED) cfg_type = 0;
    atomic_store(&g_state[FX_VINYL], why);
    return why == FX_ST_ACTIVE ? block : 0;
}

void vinyl_stage_run(int32_t *pcm, size_t frames, int block) {
    if (frames < (size_t)block)     /* end of the stream */
        memset(pcm + frames * 2, 0, ((size_t)block - frames) * 2 * sizeof(int32_t));
    if (fx_client_process(FX_VINYL, pcm, pcm) < 0)
        atomic_store(&g_state[FX_VINYL], FX_ST_FAILED);
}
