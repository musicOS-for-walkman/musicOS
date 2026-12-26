/* core/settings_defaults.c - the device's plain settings, declared once.
 *
 * Every row points at the same setter the native settings page used before
 * ADR-0098, so a second frontend gets the identical behaviour for free.  The
 * only rows registered here are the ones that are a single scalar; structured
 * configs (PowerConfig / DisplayConfig / EQ profiles) stay typed methods.
 *
 * Context: `PlayerCore *`, because two rows act on the player itself
 * (persist-on-exit saves the session, high gain halves the volume).
 */
#define _GNU_SOURCE
#include "daemon/core/settings.h"

#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/core/route.h"
#include "daemon/core/session.h"
#include "shared/log.h"
#include "daemon/storage/storage.h"
#include "daemon/audio/volume_state.h"

/* --- playback.persist ------------------------------------------------ */

static int get_persist(void *ctx) {
    (void)ctx;
    return session_enabled_get();
}

static int set_persist(void *ctx, int on) {
    PlayerCore *core = (PlayerCore *)ctx;
    if (session_enabled_set(on) != 0) return -1;
    if (on && core) session_save(core);
    return 1;
}

/* --- sound.volume_step ------------------------------------------------ */

static int get_volume_step(void *ctx) {
    (void)ctx;
    return volume_state_step();
}

static int set_volume_step(void *ctx, int step) {
    (void)ctx;
    return volume_state_set_step(step) == 0 ? 1 : -1;
}

/* --- sound.high_gain -------------------------------------------------- */

static int get_high_gain(void *ctx) {
    (void)ctx;
    return audio_high_gain();
}

/* The amplifier step doubles when high gain is enabled, so the volume has to
 * come down - and it must come down *before* audio_high_gain_set() refreshes
 * the mixer, otherwise the new gain is audible at the old raw.  Only do it
 * when the switch really changes the hardware gain for the route in use:
 * WM1A's 3.5 mm is TYPE_A fixed high gain, so halving there would just lose a
 * volume step. */
static int set_high_gain(void *ctx, int on) {
    PlayerCore *core = (PlayerCore *)ctx;
    int was = audio_high_gain();
    int halve = on && !was && audio_high_gain_changes_level();
    int before = core ? core->volume : 0;
    if (halve && core) core_halve_volume(core);
    if (audio_high_gain_set(on) != 0) {
        /* audio.conf could not be written, so the switch did not move either;
         * give the step back instead of losing it for nothing. */
        if (halve && core) core_set_volume(core, before);
        return -1;
    }
    return 1;
}

/* --- sound.loudness --------------------------------------------------- */

static int get_loudness(void *ctx) {
    (void)ctx;
    return audio_loudness_enabled();
}

static int set_loudness(void *ctx, int on) {
    (void)ctx;
    return audio_set_loudness_enabled(on) == 0 ? 1 : -1;
}

/* --- sound.loudness_target.<route> ------------------------------------ */

static const int k_loudness_targets[] = {
    AUDIO_LOUDNESS_TARGET_OFF, -16, -14, -12,
};
static const char *const k_loudness_labels[] = {
    "@i18n:SET_LBL_OFF", "-16 LUFS", "-14 LUFS", "-12 LUFS",
};

/* Per-route context objects: a pointer to a static object is a valid static
 * initializer, an integer cast to `void *` is not (C11 6.6p7). */
static const int k_route_playback = AUDIO_LOUDNESS_ROUTE_PLAYBACK;
static const int k_route_usbdac = AUDIO_LOUDNESS_ROUTE_USBDAC;
static const int k_route_sink = AUDIO_LOUDNESS_ROUTE_SINK;

static int get_loudness_target(void *ctx) {
    return audio_loudness_target((AudioLoudnessRoute)*(const int *)ctx);
}

static int set_loudness_target(void *ctx, int lufs) {
    return audio_set_loudness_target((AudioLoudnessRoute)*(const int *)ctx,
                                     lufs) == 0 ? 1 : -1;
}

/* --- storage.auto_mount ----------------------------------------------- */

static int get_auto_mount(void *ctx) {
    (void)ctx;
    return storage_auto_mount_get();
}

static int set_auto_mount(void *ctx, int on) {
    (void)ctx;
    return storage_auto_mount_set(on) == 0 ? 1 : -1;
}

/* --- sound.balance / sound.mono --------------------------------------- */

static int get_balance(void *ctx) {
    (void)ctx;
    return audio_settings_balance();
}

static int set_balance(void *ctx, int balance) {
    (void)ctx;
    return audio_settings_balance_write(balance) == 0 ? 1 : -1;
}

static int get_mono(void *ctx) {
    (void)ctx;
    return audio_settings_mono();
}

static int set_mono(void *ctx, int on) {
    (void)ctx;
    return audio_settings_mono_write(on) == 0 ? 1 : -1;
}

/* A row plus where its context comes from.  Keeping `core_ctx` next to the
 * descriptor (instead of inferring it from a NULL ctx) is what makes a second
 * registration safe: re-running with a new PlayerCore must re-bind the
 * PlayerCore-backed rows rather than keep a stale pointer from the first call
 * (review P2-02). */
typedef struct {
    CoreSetting desc;
    int core_ctx;             /* 1: desc.ctx = the PlayerCore passed in */
} SettingsRow;

#define ROW_CORE(group, key, title, type, min, max, get, set)                 \
    { { group, key, title, type, min, max, NULL, NULL, 0, get, set, NULL }, 1 }

#define ROW_STATIC(group, key, title, type, min, max, values, labels, n, get,  \
                   set, ctx)                                                   \
    { { group, key, title, type, min, max, values, labels, n, get, set, ctx }, 0 }

void core_settings_register_defaults(PlayerCore *core) {
    /* Static storage: the registry keeps the descriptor pointers. */
    static SettingsRow rows[] = {
        ROW_CORE("@i18n:SET_GRP_PLAYBACK", "playback.persist", "@i18n:SET_PERSIST",
                 SETTINGS_BOOL, 0, 1, get_persist, set_persist),
        ROW_CORE("@i18n:SET_GRP_SOUND", "sound.volume_step", "@i18n:SET_VOL_STEP", SETTINGS_INT, 1, 10,
                 get_volume_step, set_volume_step),
        ROW_CORE("@i18n:SET_GRP_SOUND", "sound.high_gain", "@i18n:SET_HIGH_GAIN", SETTINGS_BOOL, 0, 1,
                 get_high_gain, set_high_gain),
        ROW_CORE("@i18n:SET_GRP_SOUND", "sound.loudness", "@i18n:SET_LOUDNESS", SETTINGS_BOOL, 0, 1,
                 get_loudness, set_loudness),
        ROW_STATIC("@i18n:SET_GRP_SOUND", "sound.loudness_target.player", "@i18n:SET_LOUD_PLAYER",
                   SETTINGS_ENUM_INT, -16, 0, k_loudness_targets,
                   k_loudness_labels, 4, get_loudness_target, set_loudness_target,
                   (void *)&k_route_playback),
        ROW_STATIC("@i18n:SET_GRP_SOUND", "sound.loudness_target.usbdac", "@i18n:SET_LOUD_USBDAC",
                   SETTINGS_ENUM_INT, -16, 0, k_loudness_targets,
                   k_loudness_labels, 4, get_loudness_target, set_loudness_target,
                   (void *)&k_route_usbdac),
        ROW_STATIC("@i18n:SET_GRP_SOUND", "sound.loudness_target.sink", "@i18n:SET_LOUD_SINK",
                   SETTINGS_ENUM_INT, -16, 0, k_loudness_targets,
                   k_loudness_labels, 4, get_loudness_target, set_loudness_target,
                   (void *)&k_route_sink),
        ROW_CORE("@i18n:SET_GRP_SOUND", "sound.balance", "@i18n:SET_BALANCE", SETTINGS_INT, -10, 10,
                 get_balance, set_balance),
        ROW_CORE("@i18n:SET_GRP_SOUND", "sound.mono", "@i18n:SET_MONO", SETTINGS_BOOL, 0, 1,
                 get_mono, set_mono),
        ROW_CORE("@i18n:SET_GRP_STORAGE", "storage.auto_mount", "@i18n:SET_AUTO_MOUNT",
                 SETTINGS_BOOL, 0, 1, get_auto_mount, set_auto_mount),
    };

    core_settings_reset();
    int n = (int)(sizeof(rows) / sizeof(rows[0]));
    for (int i = 0; i < n; i++) {
        /* Unconditional re-bind: a second call with a different PlayerCore
         * must not leave the previous instance's pointer behind. */
        if (rows[i].core_ctx) rows[i].desc.ctx = core;
        if (!core_settings_add(&rows[i].desc))
            LOG_I("settings", "registry full or duplicate key: %s\n",
                  rows[i].desc.key);
    }
    LOG_I("settings", "registered %d setting(s)\n", core_settings_count());
}
