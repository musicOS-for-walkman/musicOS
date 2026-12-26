/* power_config.c - PowerConfig defaults, clamping and persistence.
 *
 * Split out of power.c (ADR-0092 D4-2): these functions only touch the
 * PowerConfig struct, fsutil and the log, never the Power state machine or the
 * platform layer, so power_test can keep exercising them without a platform.
 */
#define _GNU_SOURCE
#include "power.h"
#include "fsutil.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Accepted values: config files and the settings UI snap to these. */
static const int DIM_VALUES[] = {0, 10, 15, 30, 60, 120, 300};
static const int OFF_VALUES[] = {0, 15, 30, 60, 120, 300, 600};
static const int SHUTDOWN_VALUES[] = {0, 3600, 7200, 14400, 28800, 43200, 86400};
static const int BACKLIGHT_VALUES[] = {10, 25, 50, 75, 100};

void power_config_defaults(PowerConfig *cfg) {
    if (!cfg) return;
    cfg->dim_after_s = 10;
    cfg->screen_off_after_s = 30;
    cfg->screen_off_on_power_s = 0;
    cfg->auto_shutdown_s = 43200;
    cfg->playback_counts_as_activity = 0; /* strict 12 h: playback keeps counting */
    cfg->idle_scale = 100;
    /* ADR-0034: autosleep code path exists, but the product stays off until
     * PWR-18 proves the recovery path; testers opt in with --power-config. */
    cfg->auto_suspend = 0;
    cfg->long_press_ms = 1500;
    cfg->perf_mode = POWER_PERF_SCREEN_ON;
    cfg->backlight_pct = 100;
    cfg->vis_high_fps = 0;
    cfg->vis_keep_awake = 1;
    cfg->low_battery_warn_pct = 10;
    cfg->low_battery_off_pct = 3;
    cfg->low_battery_off_mv = 3400;
    cfg->low_battery_off_delay_s = 10;
}

static int snap_value(int v, const int *values, int count) {
    if (v <= 0) return 0;
    int best = values[0];
    int best_d = abs(v - best);
    for (int i = 1; i < count; i++) {
        int d = abs(v - values[i]);
        if (d < best_d) {
            best = values[i];
            best_d = d;
        }
    }
    return best;
}

void power_config_clamp(PowerConfig *cfg) {
    if (!cfg) return;
    cfg->dim_after_s = snap_value(cfg->dim_after_s, DIM_VALUES,
                                  (int)(sizeof(DIM_VALUES) / sizeof(DIM_VALUES[0])));
    cfg->screen_off_after_s = snap_value(cfg->screen_off_after_s, OFF_VALUES,
                                         (int)(sizeof(OFF_VALUES) / sizeof(OFF_VALUES[0])));
    cfg->screen_off_on_power_s = snap_value(cfg->screen_off_on_power_s, OFF_VALUES,
                                            (int)(sizeof(OFF_VALUES) / sizeof(OFF_VALUES[0])));
    cfg->auto_shutdown_s = snap_value(cfg->auto_shutdown_s, SHUTDOWN_VALUES,
                                      (int)(sizeof(SHUTDOWN_VALUES) / sizeof(SHUTDOWN_VALUES[0])));
    cfg->playback_counts_as_activity = cfg->playback_counts_as_activity ? 1 : 0;
    /* Not forced off anymore (ADR-0034); the default stays 0 until PWR-18. */
    cfg->auto_suspend = cfg->auto_suspend ? 1 : 0;
    if (cfg->long_press_ms <= 0) cfg->long_press_ms = 1500;
    if (cfg->long_press_ms < 800) cfg->long_press_ms = 800;
    if (cfg->long_press_ms > 5000) cfg->long_press_ms = 5000;
    if (cfg->idle_scale <= 0) cfg->idle_scale = 100;
    if (cfg->idle_scale > 1000) cfg->idle_scale = 1000;
    if (cfg->perf_mode < POWER_PERF_SCREEN_ON)
        cfg->perf_mode = POWER_PERF_SCREEN_ON;
    if (cfg->perf_mode > POWER_PERF_OFF) cfg->perf_mode = POWER_PERF_OFF;
    if (cfg->backlight_pct < 10) cfg->backlight_pct = 10;
    if (cfg->backlight_pct > 100) cfg->backlight_pct = 100;
    cfg->backlight_pct = snap_value(cfg->backlight_pct, BACKLIGHT_VALUES,
                                    (int)(sizeof(BACKLIGHT_VALUES) /
                                          sizeof(BACKLIGHT_VALUES[0])));
    cfg->vis_high_fps = cfg->vis_high_fps ? 1 : 0;
    cfg->vis_keep_awake = cfg->vis_keep_awake ? 1 : 0;

    if (cfg->low_battery_warn_pct < 0) cfg->low_battery_warn_pct = 0;
    if (cfg->low_battery_warn_pct > 50) cfg->low_battery_warn_pct = 50;
    if (cfg->low_battery_off_pct < 0) cfg->low_battery_off_pct = 0;
    if (cfg->low_battery_off_pct > 20) cfg->low_battery_off_pct = 20;
    if (cfg->low_battery_off_mv < 0) cfg->low_battery_off_mv = 0;
    if (cfg->low_battery_off_mv > 0 && cfg->low_battery_off_mv < 3000)
        cfg->low_battery_off_mv = 3000;
    if (cfg->low_battery_off_mv > 3800) cfg->low_battery_off_mv = 3800;
    if (cfg->low_battery_off_delay_s < 0) cfg->low_battery_off_delay_s = 0;
    if (cfg->low_battery_off_delay_s > 120) cfg->low_battery_off_delay_s = 120;
    if (cfg->low_battery_warn_pct > 0 && cfg->low_battery_off_pct > 0 &&
        cfg->low_battery_warn_pct < cfg->low_battery_off_pct)
        cfg->low_battery_warn_pct = cfg->low_battery_off_pct;

    if (cfg->screen_off_after_s > 0 && cfg->dim_after_s > 0 &&
        cfg->screen_off_after_s < cfg->dim_after_s)
        cfg->screen_off_after_s = cfg->dim_after_s;
    if (cfg->screen_off_on_power_s > 0 && cfg->dim_after_s > 0 &&
        cfg->screen_off_on_power_s < cfg->dim_after_s)
        cfg->screen_off_on_power_s = cfg->dim_after_s;
}

int power_config_parse(PowerConfig *cfg, const char *key, int value) {
    if (!cfg || !key) return -1;
    if (!strcmp(key, "dim_after_s") || !strcmp(key, "dim")) {
        cfg->dim_after_s = value;
    } else if (!strcmp(key, "screen_off_after_s") || !strcmp(key, "off")) {
        cfg->screen_off_after_s = value;
    } else if (!strcmp(key, "screen_off_on_power_s") ||
               !strcmp(key, "off_on_power")) {
        cfg->screen_off_on_power_s = value;
    } else if (!strcmp(key, "auto_shutdown_s") || !strcmp(key, "shutdown")) {
        cfg->auto_shutdown_s = value;
    } else if (!strcmp(key, "playback_counts_as_activity") ||
               !strcmp(key, "playback_activity")) {
        cfg->playback_counts_as_activity = value;
    } else if (!strcmp(key, "idle_scale")) {
        cfg->idle_scale = value;
    } else if (!strcmp(key, "auto_suspend")) {
        cfg->auto_suspend = value;
    } else if (!strcmp(key, "long_press_ms")) {
        cfg->long_press_ms = value;
    } else if (!strcmp(key, "perf_mode") || !strcmp(key, "performance_mode")) {
        cfg->perf_mode = value;
    } else if (!strcmp(key, "backlight_pct") || !strcmp(key, "brightness")) {
        cfg->backlight_pct = value;
    } else if (!strcmp(key, "vis_high_fps") || !strcmp(key, "visualizer_fps")) {
        cfg->vis_high_fps = value;
    } else if (!strcmp(key, "vis_keep_awake") ||
               !strcmp(key, "visualizer_keep_awake")) {
        cfg->vis_keep_awake = value;
    } else if (!strcmp(key, "low_battery_warn_pct") ||
               !strcmp(key, "low_battery_warn")) {
        cfg->low_battery_warn_pct = value;
    } else if (!strcmp(key, "low_battery_off_pct") ||
               !strcmp(key, "low_battery_off")) {
        cfg->low_battery_off_pct = value;
    } else if (!strcmp(key, "low_battery_off_mv") ||
               !strcmp(key, "low_battery_mv")) {
        cfg->low_battery_off_mv = value;
    } else if (!strcmp(key, "low_battery_off_delay_s") ||
               !strcmp(key, "low_battery_delay")) {
        cfg->low_battery_off_delay_s = value;
    } else {
        return -1;
    }
    return 0;
}

int power_config_load(const char *path, PowerConfig *cfg) {
    if (!path || !cfg) return -1;
    FILE *f = fopen(path, "re");
    if (!f) return -1;
    char line[192];
    int version = -1;
    while (fgets(line, sizeof(line), f)) {
        char *key = NULL, *value = NULL;
        if (fsutil_split_kv(line, &key, &value) != 0) continue;
        if (!strcmp(key, "schema_version")) {
            version = atoi(value);
            continue;
        }
        power_config_parse(cfg, key, atoi(value));
    }
    fclose(f);
    if (version != 2) {
        /* No migration: the caller keeps defaults and the next save writes a
         * complete v2 file (spec R07). */
        LOG_I("power", "config schema %d unsupported, using defaults\n",
              version);
        return -2;
    }
    power_config_clamp(cfg);
    /* auto_suspend defaults to 0; an explicit opt-in (settings switch or
     * --power-config) is persisted and must survive a reload. */
    return 0;
}

/* Startup load: a missing or pre-v2 file is rebuilt as a complete v2 file so
 * the device stops re-reporting "schema unsupported" on every boot (R07). */
int power_config_load_or_default(const char *path, PowerConfig *cfg) {
    if (!path || !cfg) return -1;
    int rc = power_config_load(path, cfg);
    if (rc == 0) return 0;
    power_config_defaults(cfg);
    if (power_config_save(path, cfg) != 0)
        LOG_I("power", "cannot rewrite %s as schema v2\n", path);
    else
        LOG_I("power", "rebuilt %s as schema v2\n", path);
    return 0;
}

int power_config_save(const char *path, const PowerConfig *cfg) {
    if (!path || !cfg) return -1;
    int rc = fsutil_write_atomic_fmt(
        path,
        "schema_version=2\n"
        "dim_after_s=%d\n"
        "screen_off_after_s=%d\n"
        "screen_off_on_power_s=%d\n"
        "auto_shutdown_s=%d\n"
        "playback_counts_as_activity=%d\n"
        "auto_suspend=%d\n"
        "long_press_ms=%d\n"
        "perf_mode=%d\n"
        "backlight_pct=%d\n"
        "vis_high_fps=%d\n"
        "vis_keep_awake=%d\n"
        "low_battery_warn_pct=%d\n"
        "low_battery_off_pct=%d\n"
        "low_battery_off_mv=%d\n"
        "low_battery_off_delay_s=%d\n",
        cfg->dim_after_s, cfg->screen_off_after_s,
        cfg->screen_off_on_power_s, cfg->auto_shutdown_s,
        cfg->playback_counts_as_activity, cfg->auto_suspend,
        cfg->long_press_ms, cfg->perf_mode, cfg->backlight_pct,
        cfg->vis_high_fps, cfg->vis_keep_awake,
        cfg->low_battery_warn_pct, cfg->low_battery_off_pct,
        cfg->low_battery_off_mv, cfg->low_battery_off_delay_s);
    if (rc != 0)
        LOG_I("power", "save %s failed\n", path);
    return rc;
}
