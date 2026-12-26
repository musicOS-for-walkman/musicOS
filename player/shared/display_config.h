/* display_config.h - persisted hardware-acceleration switches.
 *
 * The GPU scenes (home, browser rows, queue, settings panel, visualizer FFT)
 * were always on for every device except --dump/host.  They now have one
 * master switch plus one flag per scene, stored in
 * /opt3/musicOS/data/display.conf.  The flags are read by the display settings
 * page and applied by player_ui_apply_display_config(); each scene still
 * falls back to the LVGL path when EGL/scene setup fails.
 *
 * Defaults are all on, which is the pre-2026-11-06 behaviour.  A missing
 * display.conf therefore keeps the old rendering path.  The
 * MUSICOS_NO_GPU=1 environment override in ui.c is intentionally not part
 * of this file: it is a debug kill-switch for A/B runs.
 */
#ifndef PLAYER_DISPLAY_CONFIG_H
#define PLAYER_DISPLAY_CONFIG_H

/* Scene order is also the order in the settings sub-page and in
 * display_config_get_field()/display_config_set_field(). */
typedef enum {
    DISPLAY_GPU_MASTER = 0,
    DISPLAY_GPU_HOME,
    DISPLAY_GPU_BROWSER,
    DISPLAY_GPU_PLAYLIST,
    DISPLAY_GPU_SETTINGS,
    DISPLAY_GPU_VISUALIZER,
    DISPLAY_GPU_FIELD_COUNT
} DisplayGpuField;

typedef struct {
    int hw_accel;       /* master switch; 0 = no GPU scene at all */
    int home;           /* home (three breakpoints) */
    int browser;        /* library/files/m3u row lists */
    int playlist;       /* full-screen queue */
    int settings;       /* settings row snapshots */
    int visualizer;     /* FFT spectrum (scope/tape stay software) */
} DisplayConfig;

void display_config_defaults(DisplayConfig *cfg);
/* Clamp every field to 0/1. */
void display_config_clamp(DisplayConfig *cfg);

int display_config_get_field(const DisplayConfig *cfg, int field);

/* Process-wide snapshot of the config the player is running with, published by
 * player_ui_apply_display_config().  Modules that build their own GPU surface
 * without a PlayerUI in reach (the song-info sheet, the picker sheet) read the
 * master switch from here instead of hard-coding "GPU always available"
 * (2026-11-24 review GPU-02). */
void display_config_set_active(const DisplayConfig *cfg);
/* 1 when the master hardware-acceleration switch is on.  Defaults to 1 so a
 * player that never publishes a config keeps the pre-existing behaviour. */
int display_config_gpu_master(void);
void display_config_set_field(DisplayConfig *cfg, int field, int value);

/* Parse one key=value pair.  Returns 0 on success, -1 for an unknown key. */
int display_config_parse(DisplayConfig *cfg, const char *key, int value);
/* Load/save /opt3/musicOS/data/display.conf.  load returns 0 when the file was
 * read, -1 when it is missing (defaults stay in effect). */
int display_config_load(const char *path, DisplayConfig *cfg);
int display_config_save(const char *path, const DisplayConfig *cfg);

#endif /* PLAYER_DISPLAY_CONFIG_H */
