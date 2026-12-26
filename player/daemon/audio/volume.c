/* audio_volume.c - volume policy and the external-output (USB DAC) gate.
 *
 * Split out of audio.c: nothing here touches the FIFO, the threads or the
 * seek state machine.  The hardware part is delegated to the output backend
 * (a DAC volume table and amixer on the device, sample scaling on the
 * desktop), so this file has no host conditional either.
 */
#include "daemon/audio/audio.h"
#include "daemon/audio/audio_policy.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/jack.h"
#include "daemon/audio/loudness.h"
#include "daemon/audio/mix.h"
#include "daemon/audio/volume_cal.h"
#include "shared/log.h"
#include "daemon/audio/engine.h"
#include "daemon/audio/internal.h"

#include <math.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


/* UI, decoder and the USB-DAC bridge all read/change the route policy.  The
 * mutex makes each transition a complete snapshot; the decoder reads a copy
 * through audio_volume_snapshot() instead of touching g_volume directly. */
static pthread_mutex_t g_vol_mu = PTHREAD_MUTEX_INITIALIZER;

int g_volume = 42;
int g_hw_volume;
int g_mixer_ready;
int g_volume_table_state = -1;
int g_external;
/* audio/internal.h declares the same objects, so a type/signature drift is a
 * compile error instead of silent UB in the reader. */

/* Raw DAC-table override used only by the volume-step calibration page.  -1
 * means "normal user volume"; a value means "write this table index directly".
 * The saved user volume is untouched. */
static int g_cal_raw = -1;

/* Receiver (A2DP sink) mode: the incoming stream is full scale and gets no EQ
 * or loudness normalisation, so folding the local trims into the DAC table
 * would make the same UI volume sound different from local playback.  While
 * this is set, apply_volume() writes the bare user volume and keeps the stored
 * trims for the next local stream. */
static int g_sink_mode;

/* Loudness normalization: attenuation only, target per output route since
 * ADR-0087.  The local DAC path removes calibrated raw steps; the BT/software
 * path uses a Q20 PCM trim in the writer.  g_track_trim_steps is the
 * DAC-table part; the writer uses g_eng.track_gain_q20.  The USB DAC and A2DP
 * sink routes are applied by their own PCM loops (audio_external_trim_q20). */
static int g_track_trim_steps;
static double g_track_gain_db;
static double g_track_lufs;
static int g_track_lufs_valid;

static VolumeCalRoute current_cal_route(void);
static void apply_lufs_locked(double lufs);
/* Defined with the mix helpers below; read by the policy input builder. */
static AudioLoudnessRoute g_ext_route;

/* EQ loudness compensation.  The DAC volume table is 0..120 and changes by
 * about 0.5 dB per raw step; this is the one calibration constant to tune if
 * listening tests say the compensation is too strong/weak.  The trim is added
 * only to the hardware table, not to the user's saved volume. */
#define AUDIO_EQ_TRIM_DB_PER_RAW_STEP 0.5
static double g_eq_trim_db;

/* While USB DAC is active it may bridge the PC's PCM to BlueALSA instead of
 * the internal DAC.  That route has no CXD3778GF mixer/volume: BlueALSA's
 * --a2dp-volume forwards the UI level over AVRCP.  Keeping this separate from
 * g_eng.bt_output is important: the local engine is stopped in USB DAC mode,
 * so its stale route must not decide which mixer gets initialised. */
static int g_external_bt;

int audio_clamp_volume(int v) {
    if (v < 0) return 0;
    if (v > 120) return 120;
    return v;
}

static int eq_trim_steps(void) {
    if (g_eq_trim_db == 0.0) return 0;
    return (int)lround(g_eq_trim_db / AUDIO_EQ_TRIM_DB_PER_RAW_STEP);
}

/* Volume and mixer policy is the backend's business: the device has a DAC
 * volume table and amixer, the desktop scales PCM samples (g_hw_volume == 0).
 * The trim is a separate hardware-table offset so the user-visible volume
 * stays stable while EQ preamp headroom is compensated. */
/* Build the solver input from the current state.  Caller holds g_vol_mu. */
static void policy_input_locked(AudioPolicyInput *in) {
    memset(in, 0, sizeof(*in));
    in->volume = audio_clamp_volume(g_volume);
    in->eq_trim_steps = eq_trim_steps();
    in->track_gain_db = g_track_gain_db;
    in->cal_raw = g_cal_raw;
    in->local_fader_q20 = audio_settings_mix_fader(0);
    in->ext_fader_q20 = audio_settings_mix_fader(1);
    in->ext_trim_q20 = audio_external_trim_q20(g_ext_route);
    in->hw_volume = g_hw_volume;
    in->mix_open = mix_is_open();
    in->sink_mode = g_sink_mode;
    in->external = g_external;
    in->cal_steps = -1;
    if (in->hw_volume && !in->mix_open) {
        /* The calibration table is I/O-backed, so it stays here; the solver
         * only applies the clamp. */
        int raw = in->volume + in->eq_trim_steps;
        int steps = 0;
        if (volume_cal_trim_steps(current_cal_route(), raw, g_track_gain_db,
                                  &steps) == 0)
            in->cal_steps = steps;
    }
}

static int policy_plan_locked(AudioPolicyPlan *plan) {
    AudioPolicyInput in;
    policy_input_locked(&in);
    return audio_policy_resolve(&in, plan);
}

/* Everything except the DAC table: the writer-side PCM trim and the mixer's
 * two source gains.  Caller holds g_vol_mu. */
static void apply_gain_locked(void) {
    AudioPolicyPlan plan;
    if (policy_plan_locked(&plan) != 0) return;
    g_track_trim_steps = plan.dac_trim_steps;
    pthread_mutex_lock(&g_eng.mu);
    g_eng.track_gain_q20 = plan.track_gain_q20;
    pthread_mutex_unlock(&g_eng.mu);
    if (plan.mix) {
        mix_source_gain_set(MIX_SRC_LOCAL, plan.local_source_q20);
        mix_source_gain_set(MIX_SRC_EXTERNAL, plan.ext_source_q20);
    }
}

/* One place decides whether the DAC table follows the user volume, the
 * calibration override or nothing at all.  Caller holds g_vol_mu. */
static void apply_current(void) {
    AudioPolicyPlan plan;
    if (policy_plan_locked(&plan) != 0) return;
    if (plan.cal_override)
        audio_out_ops.hw_volume_raw_set(plan.dac_raw);
    else
        audio_out_ops.hw_volume_set(plan.dac_raw, plan.dac_trim_steps);
}

/* Re-solve the loudness trim for the current inputs and push the result.
 *
 * apply_gain_locked() clamps the trim to the raw step budget of the volume at
 * the moment it runs (`steps > raw -> steps = raw`).  Any input it reads -
 * user volume, EQ trim, sink mode, jack route, high gain - therefore needs a
 * recompute, not just apply_current(): otherwise a trim clamped at low volume
 * stays clamped after the volume is raised again, permanently under-
 * compensating (2026-11-24 review AUD-04).  Callers hold g_vol_mu. */
static void refresh_level_locked(void) {
    apply_gain_locked();
    if (g_cal_raw < 0 && g_hw_volume && (g_eng.started || g_external))
        apply_current();
}

/* Jack / high-gain transitions rewrite the codec mixer and must also honour an
 * active calibration override, so `Master` follows the new route. */
static void refresh_output_locked(void) {
    apply_gain_locked();
    if (g_hw_volume && (g_eng.started || g_external))
        apply_current();
}

/* Ask for a loudness-compensation offset in dB.  Returns the offset actually
 * applied after the 0..120 DAC-table limits are taken into account (a value
 * smaller than the request means the player was already near maximum volume). */
double audio_set_eq_trim_db(double db) {
    if (!isfinite(db)) return g_eq_trim_db;
    if (db < -24.0) db = -24.0;
    if (db > 24.0) db = 24.0;

    pthread_mutex_lock(&g_vol_mu);
    /* Store the *requested* trim.  It used to be clamped against the volume at
     * call time and written back, so +8 dB at volume 115 became +2.5 dB
     * forever and never recovered when the volume was lowered again (and the
     * boot order -- eq_service_init() before volume_state_load() -- meant the
     * clamp ran against the default volume 42).  The budget is applied by
     * audio_policy_resolve() on every level refresh instead (P2-01). */
    g_eq_trim_db = db;

    refresh_level_locked();
    double applied = audio_policy_eq_trim_applied(g_eq_trim_db,
                                                  audio_clamp_volume(g_volume));
    pthread_mutex_unlock(&g_vol_mu);
    LOG_I("volume", "eq trim %.1f dB requested, %.1f dB fits\n", db, applied);
    return applied;
}

double audio_eq_trim_db(void) {
    pthread_mutex_lock(&g_vol_mu);
    double db = g_eq_trim_db;
    pthread_mutex_unlock(&g_vol_mu);
    return db;
}

int audio_volume_snapshot(void) {
    pthread_mutex_lock(&g_vol_mu);
    int v = g_volume;
    pthread_mutex_unlock(&g_vol_mu);
    return v;
}

int audio_hw_volume_active(void) {
    pthread_mutex_lock(&g_vol_mu);
    int v = g_hw_volume;
    pthread_mutex_unlock(&g_vol_mu);
    return v;
}

/* A jack/gain change rewrites the codec mixer.  Re-apply the current DAC raw
 * step (user volume + EQ trim - loudness trim, or the calibration override)
 * so the refresh cannot leave the table at its initial index. */
void audio_reapply_volume(void) {
    pthread_mutex_lock(&g_vol_mu);
    refresh_output_locked();
    pthread_mutex_unlock(&g_vol_mu);
}


static int ensure_volume_table(void) {
    if (g_volume_table_state >= 0) return g_volume_table_state == 1 ? 0 : -1;
    g_volume_table_state = audio_out_ops.volume_table_ready() == 0 ? 1 : 0;
    return g_volume_table_state == 1 ? 0 : -1;
}

static void ensure_mixer(int is_bt) {
    if (g_mixer_ready) return;
    audio_out_ops.mixer_prepare(is_bt);
    g_mixer_ready = 1;
}

void audio_sink_mode_set(int on) {
    on = on ? 1 : 0;
    pthread_mutex_lock(&g_vol_mu);
    if (g_sink_mode == on) {
        pthread_mutex_unlock(&g_vol_mu);
        return;
    }
    g_sink_mode = on;
    refresh_level_locked();
    pthread_mutex_unlock(&g_vol_mu);
    LOG_I("volume", "sink mode=%d\n", on);
}

int audio_sink_mode(void) {
    pthread_mutex_lock(&g_vol_mu);
    int v = g_sink_mode;
    pthread_mutex_unlock(&g_vol_mu);
    return v;
}

int audio_set_volume(int volume) {
    pthread_mutex_lock(&g_vol_mu);
    g_volume = audio_clamp_volume(volume);
    /* While calibrating, the tool owns the DAC table index; the new user value
     * is kept so it is restored when calibration ends. */
    refresh_level_locked();
    pthread_mutex_unlock(&g_vol_mu);
    return 0;
}

/* The USB DAC bridge uses either the shared CXD3778GF route or BlueALSA,
 * depending on whether an A2DP peer is connected.  Local playback must already
 * be stopped.  The backend selects the route per stream with
 * audio_external_output_set_bt(); until then this starts on the local path. */
int audio_external_output_begin(int volume) {
    pthread_mutex_lock(&g_vol_mu);
    g_volume = audio_clamp_volume(volume);
    g_external = 1;
    g_external_bt = 0;
    /* The local engine is stopped: drop the last track's loudness trim so the
     * DAC table starts from the bare user volume (the EQ trim stays - it
     * lives in the codec tone table).  apply_volume() ignores the track trim
     * while g_external is set as well, so a late measurement result cannot
     * bring it back; local playback recomputes it in audio_track_begin(). */
    g_track_trim_steps = 0;
    /* 2026-11-19 review P1-1: re-initialising the mixer runs `Master 100
     * unmute` before restoring the user volume.  The exclusive flow was safe
     * because the stream was stopped first; in mix mode audio is flowing, so
     * keep the existing mixer - the shared local route does not change. */
    if (!mix_is_open()) {
        g_mixer_ready = 0;
        g_volume_table_state = -1;
        ensure_mixer(0);
    } else {
        g_volume_table_state = -1;
    }
    g_hw_volume = (ensure_volume_table() == 0);
    if (g_hw_volume) apply_current();
    int hw = g_hw_volume;
    pthread_mutex_unlock(&g_vol_mu);
    return hw;
}

void audio_external_output_end(void) {
    pthread_mutex_lock(&g_vol_mu);
    g_external = 0;
    g_external_bt = 0;
    pthread_mutex_unlock(&g_vol_mu);
}

/* Select the USB DAC bridge's live output route.  Switching to BT must not
 * touch the local DAC; switching back has to (re)apply the local mixer because
 * an earlier call may have skipped it for the BT route. */
void audio_external_output_set_bt(int is_bt) {
    is_bt = is_bt ? 1 : 0;
    pthread_mutex_lock(&g_vol_mu);
    if (g_external_bt == is_bt) {
        pthread_mutex_unlock(&g_vol_mu);
        return;
    }
    g_external_bt = is_bt;
    g_mixer_ready = 0;
    if (is_bt) {
        g_hw_volume = 0;
        pthread_mutex_unlock(&g_vol_mu);
        return;
    }
    g_volume_table_state = -1;
    g_hw_volume = (ensure_volume_table() == 0);
    ensure_mixer(0);
    if (g_hw_volume) apply_current();
    pthread_mutex_unlock(&g_vol_mu);
}

int audio_external_output_volume(void) {
    return audio_volume_snapshot();
}

/* The bridge treats 1 as "do not scale samples": the local DAC table or
 * BlueALSA/AVRCP owns the level.  Only a local route without the hardware
 * table falls back to software gain. */
int audio_external_output_hw_volume(void) {
    pthread_mutex_lock(&g_vol_mu);
    int v = g_external_bt ? 1 : g_hw_volume;
    pthread_mutex_unlock(&g_vol_mu);
    return v;
}

int audio_external_output_is_bt(void) {
    pthread_mutex_lock(&g_vol_mu);
    int v = g_external_bt;
    pthread_mutex_unlock(&g_vol_mu);
    return v;
}

int audio_external_output_active(void) {
    pthread_mutex_lock(&g_vol_mu);
    int v = g_external;
    pthread_mutex_unlock(&g_vol_mu);
    return v;
}

/* Called when a stream starts: pick hardware or software volume once. */
void audio_hw_volume_prepare(int is_bt) {
    pthread_mutex_lock(&g_vol_mu);
    g_hw_volume = is_bt ? 0 : (ensure_volume_table() == 0);
    if (!is_bt) {
        ensure_mixer(0);
        if (g_hw_volume) apply_current();
    }
    pthread_mutex_unlock(&g_vol_mu);
}

/* Called by the calibration page.  raw < 0 restores the user volume.  The
 * override is remembered even before the PCM/mixer is ready, so the page can
 * arm a safe step (40) before starting the tone. */
/* Preflight for the calibration page: load the DAC volume table before the
 * tone starts.  Without this, a missing ovt.bin would let the tone play at
 * full scale until audio_cal_hw_available() is checked after start. */
int audio_cal_ready(void) {
    pthread_mutex_lock(&g_vol_mu);
    int ok = ensure_volume_table() == 0;
    pthread_mutex_unlock(&g_vol_mu);
    return ok;
}

/* Which calibration/amp table a (gain preference, jack route) pair selects.
 * The high-gain switch only changes the hardware when these two differ.
 *
 * Both jacks have two gain tables on every supported device: 4.4 mm is
 * btl_50/btl_100 and 3.5 mm is se_lg/se_hg, so the switch changes the level
 * on all of them.  A missing jack is resolved as 3.5 mm, which also answers
 * "yes" - the safety step must be consistent whether or not something is
 * plugged in. */
static VolumeCalRoute cal_route_for(int high, int btl) {
    if (btl) return high ? VOLUME_CAL_ROUTE_BTL_100 : VOLUME_CAL_ROUTE_BTL_50;
    return high ? VOLUME_CAL_ROUTE_SE_HG : VOLUME_CAL_ROUTE_SE_LG;
}

static VolumeCalRoute current_cal_route(void) {
    return cal_route_for(audio_high_gain(), jack_route_read() == JACK_ROUTE_BTL);
}

int audio_high_gain_changes_level(void) {
    /* Derived from the same mapping the loudness trim uses, so the answer
     * follows any future route change.  Today: 4.4 mm switches
     * btl_50/btl_100, 3.5 mm switches se_lg/se_hg, no jack follows 3.5 mm -
     * all of them change the level, so the safety step always applies. */
    int btl = jack_route_read() == JACK_ROUTE_BTL;
    return cal_route_for(0, btl) != cal_route_for(1, btl);
}

/* ---- ADR-0091 D4/D5: source gains = user fader x loudness trim ---------- */
/* The faders live in audio_settings (persisted, review P2). */

static AudioLoudnessRoute g_ext_route = AUDIO_LOUDNESS_ROUTE_SINK;

static int compose_q20(int trim_q20, int fader_q20) {
    int64_t v = ((int64_t)trim_q20 * fader_q20 + (1 << 19)) >> 20;
    if (v < 1) v = 1;
    if (v > AUDIO_CAL_UNITY_Q20) v = AUDIO_CAL_UNITY_Q20;
    return (int)v;
}

/* Push the composed external gain to the session.  Caller holds g_vol_mu
 * (review round 2 P3: runtime setting changes must refresh the live gain,
 * not just the config/labels). */
static void refresh_external_gain_locked(void) {
    if (!mix_is_open()) return;
    int q = compose_q20(audio_external_trim_q20(g_ext_route),
                        audio_settings_mix_fader(MIX_SRC_EXTERNAL));
    mix_source_gain_set(MIX_SRC_EXTERNAL, q);
}

int audio_mix_fader(int source) {
    if (source < 0 || source >= MIX_SRC_COUNT) return AUDIO_CAL_UNITY_Q20;
    return audio_settings_mix_fader(source);
}

void audio_mix_fader_set(int source, int gain_q20) {
    if (source < 0 || source >= MIX_SRC_COUNT) return;
    /* A slider re-sync (e.g. the AVRCP readback pushing the value the UI
     * already shows) must not redo the persistence and the gain math. */
    if (audio_settings_mix_fader(source) == gain_q20) return;
    if (audio_settings_mix_fader_write(source, gain_q20) != 0) return;
    pthread_mutex_lock(&g_vol_mu);
    if (source == MIX_SRC_LOCAL) {
        /* Straight to the mixer's convergence point: the local trim is
         * already in track_gain_q20, the fader is not. */
        mix_source_gain_set(MIX_SRC_LOCAL, gain_q20);
    } else {
        mix_source_gain_set(MIX_SRC_EXTERNAL,
            compose_q20(audio_external_trim_q20(g_ext_route),
                        audio_settings_mix_fader(MIX_SRC_EXTERNAL)));
    }
    pthread_mutex_unlock(&g_vol_mu);
}

/* External routes hand their combined gain to the mix session instead of
 * multiplying PCM in their own loops - the trim is applied exactly once. */
void audio_mix_external_gain_apply(AudioLoudnessRoute route) {
    if (route < 0 || route >= AUDIO_LOUDNESS_ROUTE_COUNT) return;
    pthread_mutex_lock(&g_vol_mu);
    g_ext_route = route;
    refresh_external_gain_locked();
    pthread_mutex_unlock(&g_vol_mu);
}

/* Re-derive every source gain from the current loudness state and faders.
 * Called by the mix handover transactions and by settings changes that alter
 * a trim while audio is live (2026-11-19 review P1-7 / P2): entering mix must
 * move the track trim into the local source gain, leaving must put it back
 * into the DAC table. */
void audio_volume_gain_recompute(void) {
    pthread_mutex_lock(&g_vol_mu);
    apply_gain_locked();
    if (g_cal_raw < 0 && g_hw_volume && (g_eng.started || g_external))
        apply_current();
    AudioLoudnessRoute ext = g_ext_route;
    pthread_mutex_unlock(&g_vol_mu);
    if (mix_is_open()) audio_mix_external_gain_apply(ext);
}

static void apply_lufs_locked(double lufs) {
    g_track_lufs = lufs;
    g_track_lufs_valid = 1;
    double gain = 0.0;
    int target = audio_settings_loudness_target(AUDIO_LOUDNESS_ROUTE_PLAYBACK);
    if (audio_settings_loudness() && target < AUDIO_LOUDNESS_TARGET_OFF) {
        gain = (double)target - lufs;
        if (gain > 0.0) gain = 0.0;
        if (gain < -60.0) gain = -60.0;
    }
    g_track_gain_db = gain;
    apply_gain_locked();
    if (g_cal_raw < 0 && g_hw_volume && (g_eng.started || g_external))
        apply_current();
    LOG_I("audio", "loudness %.2f LUFS -> %.2f dB, raw trim %d, q20 %d\n",
          lufs, gain, g_track_trim_steps, g_eng.track_gain_q20);
}

int audio_track_trim_db_x100(void) {
    pthread_mutex_lock(&g_vol_mu);
    int v = (int)lround(g_track_gain_db * 100.0);
    pthread_mutex_unlock(&g_vol_mu);
    return v;
}

int audio_track_trim_in_dac(void) {
    /* 1 = the track trim lives in the DAC table, where the writer's tap
     * cannot see it and a meter must estimate it.  0 = it is already applied
     * in the PCM gain (software volume path / mix local source) - adding it
     * again would double-count (review r3 P2). */
    pthread_mutex_lock(&g_vol_mu);
    int v = g_hw_volume && !mix_is_open();
    pthread_mutex_unlock(&g_vol_mu);
    return v;
}

void audio_track_begin(const char *path) {
    if (!path || !*path) return;
    pthread_mutex_lock(&g_vol_mu);
    g_track_trim_steps = 0;
    g_track_gain_db = 0.0;
    g_track_lufs_valid = 0;
    /* Reset to the composed default (unity trim x fader), not plain unity. */
    apply_gain_locked();
    if (g_cal_raw < 0 && g_hw_volume && (g_eng.started || g_external))
        apply_current();
    pthread_mutex_unlock(&g_vol_mu);

    double lufs = 0.0;
    if (audio_settings_loudness() && loudness_lookup(path, &lufs) == 0) {
        pthread_mutex_lock(&g_vol_mu);
        apply_lufs_locked(lufs);
        pthread_mutex_unlock(&g_vol_mu);
    } else {
        loudness_request(path);
    }
}

void audio_loudness_ready(const char *path, double lufs) {
    if (!path || !audio_settings_loudness()) return;
    char current[512];
    pthread_mutex_lock(&g_eng.mu);
    snprintf(current, sizeof(current), "%s", g_eng.path);
    pthread_mutex_unlock(&g_eng.mu);
    if (strcmp(current, path) != 0) return;
    pthread_mutex_lock(&g_vol_mu);
    apply_lufs_locked(lufs);
    pthread_mutex_unlock(&g_vol_mu);
}

int audio_set_loudness_enabled(int on) {
    if (audio_settings_loudness_write(on ? 1 : 0) != 0) return -1;
    pthread_mutex_lock(&g_vol_mu);
    if (!on) {
        g_track_trim_steps = 0;
        g_track_gain_db = 0.0;
        /* Review P2: go through the composition path - in mix mode the local
         * source keeps its fader instead of being reset to unity. */
        apply_gain_locked();
        if (g_cal_raw < 0 && g_hw_volume && (g_eng.started || g_external))
            apply_current();
    } else if (g_track_lufs_valid) {
        apply_lufs_locked(g_track_lufs);
    } else {
        char current[512];
        pthread_mutex_lock(&g_eng.mu);
        snprintf(current, sizeof(current), "%s", g_eng.path);
        pthread_mutex_unlock(&g_eng.mu);
        double lufs = 0.0;
        if (current[0] && loudness_lookup(current, &lufs) == 0)
            apply_lufs_locked(lufs);
        else if (current[0])
            loudness_request(current);
    }
    /* Review round 2 P2: the toggle also changes the external trim - push
     * the recomposed gain to the live session. */
    refresh_external_gain_locked();
    pthread_mutex_unlock(&g_vol_mu);
    return 0;
}

int audio_loudness_enabled(void) {
    return audio_settings_loudness();
}

int audio_loudness_target(AudioLoudnessRoute route) {
    return audio_settings_loudness_target(route);
}

int audio_set_loudness_target(AudioLoudnessRoute route, int lufs) {
    if (audio_settings_loudness_target_write(route, lufs) != 0) return -1;
    /* Only the local route has state to re-apply; the external two read the
     * value from their PCM loop on the next buffer. */
    if (route != AUDIO_LOUDNESS_ROUTE_PLAYBACK) {
        /* Review P2: a running mix session holds the composed source gain,
         * so refresh it; exclusive backends re-read on their next buffer. */
        if (mix_is_open()) audio_mix_external_gain_apply(route);
        return 0;
    }
    pthread_mutex_lock(&g_vol_mu);
    if (g_track_lufs_valid) {
        apply_lufs_locked(g_track_lufs);
    } else {
        char current[512];
        pthread_mutex_lock(&g_eng.mu);
        snprintf(current, sizeof(current), "%s", g_eng.path);
        pthread_mutex_unlock(&g_eng.mu);
        double lufs_now = 0.0;
        if (current[0] && loudness_lookup(current, &lufs_now) == 0)
            apply_lufs_locked(lufs_now);
        else if (current[0])
            loudness_request(current);
    }
    pthread_mutex_unlock(&g_vol_mu);
    return 0;
}

void audio_request_next_loudness(void) {
    char path[512];
    pthread_mutex_lock(&g_eng.mu);
    snprintf(path, sizeof(path), "%s", g_eng.next_path);
    pthread_mutex_unlock(&g_eng.mu);
    if (path[0]) loudness_request(path);
}

int audio_cal_set_raw_step(int raw) {
    pthread_mutex_lock(&g_vol_mu);
    if (raw < 0) {
        g_cal_raw = -1;
        if (g_hw_volume && (g_eng.started || g_external)) apply_current();
        pthread_mutex_unlock(&g_vol_mu);
        return 0;
    }
    if (raw > 120) raw = 120;
    if (raw < 0) raw = 0;
    g_cal_raw = raw;
    if (g_hw_volume) audio_out_ops.hw_volume_raw_set(raw);
    pthread_mutex_unlock(&g_vol_mu);
    return 0;
}

int audio_cal_raw_step(void) {
    pthread_mutex_lock(&g_vol_mu);
    int raw = g_cal_raw;
    pthread_mutex_unlock(&g_vol_mu);
    return raw;
}
