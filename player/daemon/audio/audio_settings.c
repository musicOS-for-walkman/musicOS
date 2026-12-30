/* audio_settings.c - see audio_settings.h.
 *
 * audio.conf is a key=value file written as a whole.  Unknown keys are
 * ignored on read, so a newer build's extra targets do not break an older
 * one, and a missing key keeps its compiled-in default.
 */
#define _GNU_SOURCE
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/audio.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/pathcfg.h"

#include <math.h>
#include <pthread.h>
#include <time.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* AUD-05: the PCM worker threads read these while the UI thread writes them.
 * Everything cross-thread is _Atomic, and each route's Q20 trim is precomputed
 * at settings-change time, so the audio path is a plain atomic load - no
 * pow()/lround() per buffer.  g_mu serialises load + persist; the getters
 * never block on it. */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static atomic_int g_loaded;
static atomic_int g_high_gain;
static atomic_int g_loudness = 1;
static atomic_int g_target[AUDIO_LOUDNESS_ROUTE_COUNT] = {
    -16,                            /* PLAYBACK: ADR-0085 behaviour */
    AUDIO_LOUDNESS_TARGET_OFF,      /* USBDAC: external stream, opt-in */
    AUDIO_LOUDNESS_TARGET_OFF,      /* SINK: external stream, opt-in */
};
/* Published snapshots of trim_q20_from(); written under g_mu, read lock-free
 * from the USB DAC / BT sink output threads. */
static atomic_int g_trim_q20[AUDIO_LOUDNESS_ROUTE_COUNT];

/* ADR-0091 D2/D3: mix-mode switch and the fixed output parameters.  The
 * switch is the opt-in (default off = exclusive behaviour); the parameters
 * pick the session spec the mix thread opens the device with. */
static atomic_int g_mix_enabled;                 /* default 0: exclusive */
static atomic_int g_mix_rate = 96000;            /* 48 / 96 / 192 kHz */
static atomic_int g_mix_bits = 32;               /* 16 / 24 / 32 */
static atomic_int g_balance;                     /* -10..+10, 0 = center */
static atomic_int g_mono;                        /* 0 = stereo, 1 = mono */
static atomic_int g_ui_sfx;                      /* RFC-0001: default 0 (off) */
static atomic_int g_ui_sfx_routes = (1 << AUDIO_SFX_ROUTE_WIRED);
static atomic_int g_ui_sfx_gain_db = -12;        /* -24..0 dB */
static atomic_int g_ui_sfx_gain_q15 = 8231;      /* round(10^(-12/20) * 32768) */
static const struct { const char *key; int min, max; } k_fx[AUDIO_FX_KEYS] = {
    [AUDIO_FX_BYPASS] = { "fx_bypass", 0, 1 },
    [AUDIO_FX_VINYL] = { "fx_vinyl", 0, 1 },
    [AUDIO_FX_VINYL_TYPE] = { "fx_vinyl_type", 1, 4 },
    [AUDIO_FX_DSEE] = { "fx_dsee", 0, 1 },
    [AUDIO_FX_DSEE_MODE] = { "fx_dsee_mode", 0, 4 },
};
static atomic_int g_fx[AUDIO_FX_KEYS] = { [AUDIO_FX_VINYL_TYPE] = 1 };
/* D4 source faders as Q20 multipliers (default unity/2 = the -6.02 dB
 * never-clip position); persisted so they survive a restart (review P2). */
static atomic_int g_fader_q20[2] = {
    AUDIO_GAIN_UNITY_Q20 / 2, AUDIO_GAIN_UNITY_Q20 / 2
};
/* A slider drag calls the writer once per pixel and each write is an atomic
 * replace + two fsync() calls.  The in-memory value is published immediately
 * (the audio path reads the atomic), the file catches up at most once per
 * second (2026-11-24 review AUD-06).  audio_settings_flush() forces it out at
 * shutdown. */
static atomic_int g_fader_dirty;
static double g_fader_last_write_ms;

static double now_ms_mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* audio.conf keys, indexed like AudioLoudnessRoute.  Keep this array last so
 * the compiler catches a forgotten route. */
static const char *const k_target_key[AUDIO_LOUDNESS_ROUTE_COUNT] = {
    "loudness_target_playback",
    "loudness_target_usbdac",
    "loudness_target_sink",
};

static void settings_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/audio.conf", music_config_dir());
}

int audio_settings_target_valid(int lufs) {
    return lufs == AUDIO_LOUDNESS_TARGET_OFF || lufs == -16 || lufs == -14 ||
           lufs == -12;
}

static int route_valid(AudioLoudnessRoute route) {
    return route >= 0 && route < AUDIO_LOUDNESS_ROUTE_COUNT;
}

/* The ADR-0087 fixed external trim: attenuation only, relative to
 * AUDIO_EXTERNAL_REF_LUFS.  Called at settings change, never per buffer. */
static int trim_q20_from(int loudness_on, int target) {
    if (!loudness_on) return AUDIO_GAIN_UNITY_Q20;
    if (target >= AUDIO_LOUDNESS_TARGET_OFF) return AUDIO_GAIN_UNITY_Q20;
    double db = (double)target - AUDIO_EXTERNAL_REF_LUFS;
    if (db >= 0.0) return AUDIO_GAIN_UNITY_Q20;
    if (db < -60.0) db = -60.0;
    int q = (int)lround(pow(10.0, db / 20.0) * (double)AUDIO_GAIN_UNITY_Q20);
    if (q < 1) q = 1;
    if (q > AUDIO_GAIN_UNITY_Q20) q = AUDIO_GAIN_UNITY_Q20;
    return q;
}

static int sfx_gain_q15_from_db(int db) {
    if (db > 0) db = 0;
    if (db < -24) db = -24;
    if (db == 0) return 32768;
    int q = (int)lround(pow(10.0, (double)db / 20.0) * 32768.0);
    if (q < 1) q = 1;
    if (q > 32768) q = 32768;
    return q;
}

/* Recompute every published trim.  Caller holds g_mu. */
static void recompute_trims(void) {
    int loudness = atomic_load(&g_loudness);
    for (int r = 0; r < AUDIO_LOUDNESS_ROUTE_COUNT; r++) {
        int v = AUDIO_GAIN_UNITY_Q20;
        if (r == AUDIO_LOUDNESS_ROUTE_USBDAC || r == AUDIO_LOUDNESS_ROUTE_SINK)
            v = trim_q20_from(loudness, atomic_load(&g_target[r]));
        atomic_store(&g_trim_q20[r], v);
    }
    atomic_store(&g_ui_sfx_gain_q15,
                 sfx_gain_q15_from_db(atomic_load(&g_ui_sfx_gain_db)));
}

static void load_once(void) {
    if (atomic_load(&g_loaded)) return;
    pthread_mutex_lock(&g_mu);
    if (atomic_load(&g_loaded)) { pthread_mutex_unlock(&g_mu); return; }
    char path[512];
    settings_path(path, sizeof(path));
    FILE *f = fopen(path, "re");
    if (f) {
        char line[160];
        while (fgets(line, sizeof(line), f)) {
            char *key = NULL, *value = NULL;
            if (fsutil_split_kv(line, &key, &value) != 0) continue;
            if (!strcmp(key, "loudness")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && (v == 0 || v == 1))
                    atomic_store(&g_loudness, (int)v);
                continue;
            }
            if (!strcmp(key, "high_gain")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && (v == 0 || v == 1))
                    atomic_store(&g_high_gain, (int)v);
                continue;
            }
            if (!strcmp(key, "mix_enabled")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && (v == 0 || v == 1))
                    atomic_store(&g_mix_enabled, (int)v);
                continue;
            }
            if (!strcmp(key, "mix_rate")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && audio_settings_mix_rate_valid((int)v))
                    atomic_store(&g_mix_rate, (int)v);
                continue;
            }
            if (!strcmp(key, "mix_bits")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && audio_settings_mix_bits_valid((int)v))
                    atomic_store(&g_mix_bits, (int)v);
                continue;
            }
            if (!strcmp(key, "balance")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && v >= -10 && v <= 10)
                    atomic_store(&g_balance, (int)v);
                continue;
            }
            if (!strcmp(key, "mono")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && (v == 0 || v == 1))
                    atomic_store(&g_mono, (int)v);
                continue;
            }
            if (!strcmp(key, "ui_sfx")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && (v == 0 || v == 1))
                    atomic_store(&g_ui_sfx, (int)v);
                continue;
            }
            if (!strcmp(key, "ui_sfx_wired") || !strcmp(key, "ui_sfx_bt") ||
                !strcmp(key, "ui_sfx_airplay")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && (v == 0 || v == 1)) {
                    int bit = !strcmp(key, "ui_sfx_wired") ? (1 << AUDIO_SFX_ROUTE_WIRED)
                            : !strcmp(key, "ui_sfx_bt")    ? (1 << AUDIO_SFX_ROUTE_BT)
                                                           : (1 << AUDIO_SFX_ROUTE_AIRPLAY);
                    int mask = atomic_load(&g_ui_sfx_routes);
                    mask = v ? (mask | bit) : (mask & ~bit);
                    atomic_store(&g_ui_sfx_routes, mask);
                }
                continue;
            }
            if (!strcmp(key, "ui_sfx_gain_db")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && v >= -24 && v <= 0)
                    atomic_store(&g_ui_sfx_gain_db, (int)v);
                continue;
            }
            if (!strcmp(key, "mix_fader_local") ||
                !strcmp(key, "mix_fader_external")) {
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && v >= 1 && v <= AUDIO_GAIN_UNITY_Q20)
                    atomic_store(&g_fader_q20[strcmp(key, "mix_fader_local")
                                                  ? 1 : 0], (int)v);
                continue;
            }
            for (int i = 0; i < AUDIO_FX_KEYS; i++) {
                if (strcmp(key, k_fx[i].key) != 0) continue;
                char *end = NULL;
                long v = strtol(value, &end, 10);
                if (end != value && v >= k_fx[i].min && v <= k_fx[i].max)
                    atomic_store(&g_fx[i], (int)v);
                break;
            }
            for (int r = 0; r < AUDIO_LOUDNESS_ROUTE_COUNT; r++) {
                if (strcmp(key, k_target_key[r]) != 0) continue;
                char *end = NULL;
                long v = strtol(value, &end, 10);
                /* Only the three supported levels; a value from another build
                 * must not silently become a target the UI cannot show. */
                if (end != value && audio_settings_target_valid((int)v))
                    atomic_store(&g_target[r], (int)v);
                break;
            }
        }
        fclose(f);
    }
    recompute_trims();
    atomic_store(&g_loaded, 1);
    pthread_mutex_unlock(&g_mu);
}

int audio_high_gain(void) {
    load_once();
    return g_high_gain;
}

static int write_settings(void) {
    char path[512];
    settings_path(path, sizeof(path));
    (void)fsutil_mkdir_p(music_config_dir());
    if (fsutil_write_atomic_fmt(path,
            "high_gain=%d\nloudness=%d\n"
            "loudness_target_playback=%d\n"
            "loudness_target_usbdac=%d\n"
            "loudness_target_sink=%d\n"
            "mix_enabled=%d\nmix_rate=%d\nmix_bits=%d\n"
            "mix_fader_local=%d\nmix_fader_external=%d\n"
            "balance=%d\nmono=%d\n"
            "ui_sfx=%d\nui_sfx_wired=%d\nui_sfx_bt=%d\nui_sfx_airplay=%d\n"
            "ui_sfx_gain_db=%d\n"
            "fx_bypass=%d\nfx_vinyl=%d\nfx_vinyl_type=%d\n"
            "fx_dsee=%d\nfx_dsee_mode=%d\n",
            g_high_gain, g_loudness,
            g_target[AUDIO_LOUDNESS_ROUTE_PLAYBACK],
            g_target[AUDIO_LOUDNESS_ROUTE_USBDAC],
            g_target[AUDIO_LOUDNESS_ROUTE_SINK],
            atomic_load(&g_mix_enabled), atomic_load(&g_mix_rate),
            atomic_load(&g_mix_bits),
            atomic_load(&g_fader_q20[0]), atomic_load(&g_fader_q20[1]),
            atomic_load(&g_balance), atomic_load(&g_mono),
            atomic_load(&g_ui_sfx),
            (atomic_load(&g_ui_sfx_routes) >> AUDIO_SFX_ROUTE_WIRED) & 1,
            (atomic_load(&g_ui_sfx_routes) >> AUDIO_SFX_ROUTE_BT) & 1,
            (atomic_load(&g_ui_sfx_routes) >> AUDIO_SFX_ROUTE_AIRPLAY) & 1,
            atomic_load(&g_ui_sfx_gain_db),
            atomic_load(&g_fx[AUDIO_FX_BYPASS]), atomic_load(&g_fx[AUDIO_FX_VINYL]),
            atomic_load(&g_fx[AUDIO_FX_VINYL_TYPE]), atomic_load(&g_fx[AUDIO_FX_DSEE]),
            atomic_load(&g_fx[AUDIO_FX_DSEE_MODE])) != 0) {
        LOG_I("audio", "cannot persist audio.conf\n");
        return -1;
    }
    return 0;
}

int audio_high_gain_set(int on) {
    load_once();
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_high_gain);
    atomic_store(&g_high_gain, on ? 1 : 0);
    int rc = write_settings();
    if (rc != 0) atomic_store(&g_high_gain, old);
    pthread_mutex_unlock(&g_mu);
    if (rc != 0) return -1;
    audio_refresh_output();
    return 0;
}

int audio_settings_loudness(void) {
    load_once();
    return g_loudness;
}

int audio_settings_loudness_write(int on) {
    load_once();
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_loudness);
    atomic_store(&g_loudness, on ? 1 : 0);
    recompute_trims();
    if (write_settings() != 0) {
        atomic_store(&g_loudness, old);
        recompute_trims();
        pthread_mutex_unlock(&g_mu);
        return -1;
    }
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int audio_settings_loudness_target(AudioLoudnessRoute route) {
    load_once();
    if (!route_valid(route)) return AUDIO_LOUDNESS_TARGET_OFF;
    return g_target[route];
}

int audio_settings_loudness_target_write(AudioLoudnessRoute route, int lufs) {
    load_once();
    if (!route_valid(route) || !audio_settings_target_valid(lufs)) return -1;
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_target[route]);
    atomic_store(&g_target[route], lufs);
    recompute_trims();
    if (write_settings() != 0) {
        atomic_store(&g_target[route], old);
        recompute_trims();
        pthread_mutex_unlock(&g_mu);
        return -1;
    }
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int audio_external_trim_q20(AudioLoudnessRoute route) {
    if (!route_valid(route)) return AUDIO_GAIN_UNITY_Q20;
    load_once();
    /* Hot path (USB DAC / BT sink output loops): one atomic load.  The pow()
     * math happens in recompute_trims() at settings change (AUD-05). */
    return atomic_load(&g_trim_q20[route]);
}

/* ---- ADR-0091 mix mode: opt-in switch + fixed output parameters ---- */

int audio_settings_mix_rate_valid(int rate) {
    return rate == 48000 || rate == 96000 || rate == 192000;
}

int audio_settings_mix_bits_valid(int bits) {
    return bits == 16 || bits == 24 || bits == 32;
}

int audio_settings_mix(void) {
    load_once();
    return atomic_load(&g_mix_enabled);
}

int audio_settings_mix_write(int on) {
    load_once();
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_mix_enabled);
    atomic_store(&g_mix_enabled, on ? 1 : 0);
    int rc = write_settings();
    if (rc != 0) atomic_store(&g_mix_enabled, old);
    pthread_mutex_unlock(&g_mu);
    return rc != 0 ? -1 : 0;
}

int audio_settings_mix_rate(void) {
    load_once();
    return atomic_load(&g_mix_rate);
}

int audio_settings_mix_rate_write(int rate) {
    load_once();
    if (!audio_settings_mix_rate_valid(rate)) return -1;
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_mix_rate);
    atomic_store(&g_mix_rate, rate);
    int rc = write_settings();
    if (rc != 0) atomic_store(&g_mix_rate, old);
    pthread_mutex_unlock(&g_mu);
    return rc != 0 ? -1 : 0;
}

int audio_settings_mix_bits(void) {
    load_once();
    return atomic_load(&g_mix_bits);
}

int audio_settings_mix_bits_write(int bits) {
    load_once();
    if (!audio_settings_mix_bits_valid(bits)) return -1;
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_mix_bits);
    atomic_store(&g_mix_bits, bits);
    int rc = write_settings();
    if (rc != 0) atomic_store(&g_mix_bits, old);
    pthread_mutex_unlock(&g_mu);
    return rc != 0 ? -1 : 0;
}

int audio_settings_mix_fader(int source) {
    if (source < 0 || source > 1) return AUDIO_GAIN_UNITY_Q20;
    load_once();
    return atomic_load(&g_fader_q20[source]);
}

int audio_settings_mix_fader_write(int source, int q20) {
    if (source < 0 || source > 1) return -1;
    if (q20 < 1) q20 = 1;
    if (q20 > AUDIO_GAIN_UNITY_Q20) q20 = AUDIO_GAIN_UNITY_Q20;
    load_once();
    pthread_mutex_lock(&g_mu);
    atomic_store(&g_fader_q20[source], q20);
    int rc = 0;
    double now = now_ms_mono();
    if (g_fader_last_write_ms <= 0.0 || now - g_fader_last_write_ms >= 1000.0) {
        /* First move of a drag (or a deliberate nudge): persist at once so a
         * crash mid-gesture keeps the new position. */
        if (write_settings() == 0) {
            g_fader_last_write_ms = now;
            atomic_store(&g_fader_dirty, 0);
        } else {
            rc = -1;
        }
    } else {
        /* Still inside the debounce window: the atomic is already published,
         * tick() writes the file when the window closes. */
        atomic_store(&g_fader_dirty, 1);
    }
    pthread_mutex_unlock(&g_mu);
    return rc;
}

/* Called from the UI tick: write at most once per second while a drag keeps
 * marking the fader dirty. */
void audio_settings_tick(void) {
    if (!atomic_load(&g_fader_dirty)) return;
    double now = now_ms_mono();
    if (g_fader_last_write_ms > 0.0 && now - g_fader_last_write_ms < 1000.0)
        return;
    audio_settings_flush();
}

void audio_settings_flush(void) {
    if (!atomic_load(&g_fader_dirty)) return;
    load_once();
    pthread_mutex_lock(&g_mu);
    if (!atomic_load(&g_fader_dirty)) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    if (write_settings() == 0)
        atomic_store(&g_fader_dirty, 0);
    g_fader_last_write_ms = now_ms_mono();
    pthread_mutex_unlock(&g_mu);
}

int audio_settings_balance(void) {
    load_once();
    return atomic_load(&g_balance);
}

int audio_settings_balance_write(int balance) {
    if (balance < -10 || balance > 10) return -1;
    load_once();
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_balance);
    atomic_store(&g_balance, balance);
    int rc = write_settings();
    if (rc != 0) atomic_store(&g_balance, old);
    pthread_mutex_unlock(&g_mu);
    return rc != 0 ? -1 : 0;
}

int audio_settings_mono(void) {
    load_once();
    return atomic_load(&g_mono);
}

int audio_settings_mono_write(int on) {
    load_once();
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_mono);
    atomic_store(&g_mono, on ? 1 : 0);
    int rc = write_settings();
    if (rc != 0) atomic_store(&g_mono, old);
    pthread_mutex_unlock(&g_mu);
    return rc != 0 ? -1 : 0;
}

int audio_settings_ui_sfx(void) {
    load_once();
    return atomic_load(&g_ui_sfx);
}

int audio_settings_ui_sfx_write(int on) {
    load_once();
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_ui_sfx);
    atomic_store(&g_ui_sfx, on ? 1 : 0);
    int rc = write_settings();
    if (rc != 0) atomic_store(&g_ui_sfx, old);
    pthread_mutex_unlock(&g_mu);
    return rc != 0 ? -1 : 0;
}

int audio_settings_ui_sfx_route(AudioSfxRoute route) {
    if (route < 0 || route >= AUDIO_SFX_ROUTE_COUNT) return 0;
    load_once();
    return (atomic_load(&g_ui_sfx_routes) >> (int)route) & 1;
}

int audio_settings_ui_sfx_route_write(AudioSfxRoute route, int on) {
    if (route < 0 || route >= AUDIO_SFX_ROUTE_COUNT) return -1;
    load_once();
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_ui_sfx_routes);
    int bit = 1 << (int)route;
    int next = on ? (old | bit) : (old & ~bit);
    atomic_store(&g_ui_sfx_routes, next);
    int rc = write_settings();
    if (rc != 0) atomic_store(&g_ui_sfx_routes, old);
    pthread_mutex_unlock(&g_mu);
    return rc != 0 ? -1 : 0;
}

int audio_settings_ui_sfx_gain_db(void) {
    load_once();
    return atomic_load(&g_ui_sfx_gain_db);
}

int audio_settings_ui_sfx_gain_db_write(int db) {
    if (db < -24 || db > 0) return -1;
    load_once();
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_ui_sfx_gain_db);
    atomic_store(&g_ui_sfx_gain_db, db);
    atomic_store(&g_ui_sfx_gain_q15, sfx_gain_q15_from_db(db));
    int rc = write_settings();
    if (rc != 0) {
        atomic_store(&g_ui_sfx_gain_db, old);
        atomic_store(&g_ui_sfx_gain_q15, sfx_gain_q15_from_db(old));
    }
    pthread_mutex_unlock(&g_mu);
    return rc != 0 ? -1 : 0;
}

int audio_settings_ui_sfx_gain_q15(void) {
    load_once();
    return atomic_load(&g_ui_sfx_gain_q15);
}

int audio_settings_fx(AudioFxKey key) {
    if (key < 0 || key >= AUDIO_FX_KEYS) return 0;
    load_once();
    return atomic_load(&g_fx[key]);
}

int audio_settings_fx_write(AudioFxKey key, int value) {
    if (key < 0 || key >= AUDIO_FX_KEYS || value < k_fx[key].min ||
        value > k_fx[key].max) return -1;
    load_once();
    pthread_mutex_lock(&g_mu);
    int old = atomic_load(&g_fx[key]);
    atomic_store(&g_fx[key], value);
    int rc = write_settings();
    if (rc != 0) atomic_store(&g_fx[key], old);
    pthread_mutex_unlock(&g_mu);
    return rc != 0 ? -1 : 0;
}
