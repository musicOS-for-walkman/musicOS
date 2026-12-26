/* display_config.c - see display_config.h. */
#include "display_config.h"
#include "fsutil.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void display_config_defaults(DisplayConfig *cfg) {
    if (!cfg) return;
    cfg->hw_accel = 1;
    cfg->home = 1;
    cfg->browser = 1;
    cfg->playlist = 1;
    cfg->settings = 1;
    cfg->visualizer = 1;
}

static int bit(int v) { return v ? 1 : 0; }

void display_config_clamp(DisplayConfig *cfg) {
    if (!cfg) return;
    cfg->hw_accel = bit(cfg->hw_accel);
    cfg->home = bit(cfg->home);
    cfg->browser = bit(cfg->browser);
    cfg->playlist = bit(cfg->playlist);
    cfg->settings = bit(cfg->settings);
    cfg->visualizer = bit(cfg->visualizer);
}

int display_config_get_field(const DisplayConfig *cfg, int field) {
    if (!cfg) return 0;
    switch (field) {
    case DISPLAY_GPU_MASTER: return cfg->hw_accel;
    case DISPLAY_GPU_HOME: return cfg->home;
    case DISPLAY_GPU_BROWSER: return cfg->browser;
    case DISPLAY_GPU_PLAYLIST: return cfg->playlist;
    case DISPLAY_GPU_SETTINGS: return cfg->settings;
    case DISPLAY_GPU_VISUALIZER: return cfg->visualizer;
    default: return 0;
    }
}

void display_config_set_field(DisplayConfig *cfg, int field, int value) {
    if (!cfg) return;
    int v = value ? 1 : 0;
    switch (field) {
    case DISPLAY_GPU_MASTER: cfg->hw_accel = v; break;
    case DISPLAY_GPU_HOME: cfg->home = v; break;
    case DISPLAY_GPU_BROWSER: cfg->browser = v; break;
    case DISPLAY_GPU_PLAYLIST: cfg->playlist = v; break;
    case DISPLAY_GPU_SETTINGS: cfg->settings = v; break;
    case DISPLAY_GPU_VISUALIZER: cfg->visualizer = v; break;
    default: break;
    }
}

int display_config_parse(DisplayConfig *cfg, const char *key, int value) {
    if (!cfg || !key) return -1;
    if (!strcmp(key, "hw_accel") || !strcmp(key, "hardware_accel")) {
        cfg->hw_accel = value;
    } else if (!strcmp(key, "gpu_home")) {
        cfg->home = value;
    } else if (!strcmp(key, "gpu_browser") || !strcmp(key, "gpu_library")) {
        cfg->browser = value;
    } else if (!strcmp(key, "gpu_playlist") || !strcmp(key, "gpu_queue")) {
        cfg->playlist = value;
    } else if (!strcmp(key, "gpu_settings")) {
        cfg->settings = value;
    } else if (!strcmp(key, "gpu_visualizer") || !strcmp(key, "gpu_fft")) {
        cfg->visualizer = value;
    } else {
        return -1;
    }
    return 0;
}

int display_config_load(const char *path, DisplayConfig *cfg) {
    if (!path || !cfg) return -1;
    FILE *f = fopen(path, "re");
    if (!f) return -1;
    char line[192];
    while (fgets(line, sizeof(line), f)) {
        char *key = NULL, *value = NULL;
        if (fsutil_split_kv(line, &key, &value) != 0) continue;
        display_config_parse(cfg, key, atoi(value));
    }
    fclose(f);
    display_config_clamp(cfg);
    return 0;
}

int display_config_save(const char *path, const DisplayConfig *cfg) {
    if (!path || !cfg) return -1;
    DisplayConfig c = *cfg;
    display_config_clamp(&c);
    int rc = fsutil_write_atomic_fmt(
        path,
        "hw_accel=%d\n"
        "gpu_home=%d\n"
        "gpu_browser=%d\n"
        "gpu_playlist=%d\n"
        "gpu_settings=%d\n"
        "gpu_visualizer=%d\n",
        c.hw_accel, c.home, c.browser, c.playlist, c.settings, c.visualizer);
    if (rc != 0) LOG_I("display", "save %s failed\n", path);
    return rc;
}

/* ---- active snapshot ------------------------------------------------- */

static DisplayConfig g_active = {
    .hw_accel = 1, .home = 1, .browser = 1,
    .playlist = 1, .settings = 1, .visualizer = 1,
};
static int g_active_set;

void display_config_set_active(const DisplayConfig *cfg) {
    if (!cfg) return;
    g_active = *cfg;
    display_config_clamp(&g_active);
    g_active_set = 1;
}

int display_config_gpu_master(void) {
    /* MUSICOS_NO_GPU=1 is the documented escape hatch (and the only way to get
     * a pure-LVGL screenshot on a machine whose GL driver misbehaves); modules
     * that build a surface without a PlayerUI consult this, so the override has
     * to live here too (2026-11-26 review P2-04). */
    const char *nogpu = getenv("MUSICOS_NO_GPU");
    if (nogpu && nogpu[0] == '1') return 0;
    if (!g_active_set) return 1;
    return g_active.hw_accel ? 1 : 0;
}
