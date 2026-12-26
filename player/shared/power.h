/* power.h - power state machine for the musicOS player.
 *
 * The design lives in docs/power-management.md, ADR-0034 and ADR-0069.  This
 * module owns the ACTIVE -> DIM -> SCREEN_OFF state machine, the power-key
 * short/long press, the idle shutdown timer, the screen-on max-frequency lock
 * and the screen-off playback CPU policy.
 *
 * Scope (2026-10-28, ADR-0034; 2026-11-05, ADR-0069):
 *   - Sony-style autosleep: while the player wants to stay awake it holds the
 *     `musicos_power` wake lock; after screen off + paused + local output +
 *     battery + no blocker for 10 s it arms /dev/alarm and releases the lock,
 *     letting the kernel enter mem only when its wakeup sources are clean;
 *   - the player never writes `mem` itself; Android's early-suspend abort path
 *     (which breaks USB/panel) is avoided;
 *   - `auto_suspend` defaults to 0 and the settings UI stays locked until
 *     PWR-18 proves the recovery path on hardware;
 *   - all kernel/sysfs access goes through PowerPlatform so the state machine
 *     runs unchanged in host unit tests (power_test);
 *   - UI/audio feedback goes through PowerHooks; power.c never touches LVGL.
 */
#ifndef PLAYER_POWER_H
#define PLAYER_POWER_H

#include <stddef.h>
#include <stdint.h>

/* Hook value for "restore the normal dynamic refresh policy" (the host decides
 * 16/33 ms from the current page). */
#define POWER_UI_REFRESH_AUTO (-1)
/* Screen-off playback CPU ladder: 747.5 MHz, 1040 MHz, 1300 MHz, 1300+cpu1. */
#define POWER_CPU_STAGES 4
/* Touch performance mode: keep the top OPP for this long after the finger
 * lifts, so the tap's own repaint/animation is not downclocked mid-flight. */
#define POWER_PERF_TOUCH_HOLD_MS 600u

typedef enum {
    POWER_ACTIVE = 0,
    POWER_DIM,
    POWER_SCREEN_OFF,
    POWER_DIALOG,
    POWER_SHUTTING_DOWN
} PowerState;

/* Screen-on CPU policy (power.conf perf_mode).  SCREEN_ON is the pre-2026-11-06
 * behaviour and stays the default. */
typedef enum {
    POWER_PERF_SCREEN_ON = 0,  /* pin 1300 MHz while the panel is on */
    POWER_PERF_TOUCH = 1,      /* pin 1300 MHz only during a touch gesture */
    POWER_PERF_OFF = 2         /* leave the governor alone */
} PowerPerfMode;

typedef enum {
    POWER_INPUT_TOUCH = 0,
    POWER_INPUT_KEY,
    POWER_INPUT_POWER_KEY
} PowerInputKind;

typedef enum {
    POWER_MODE_LOCAL = 0,
    POWER_MODE_USBDAC,
    POWER_MODE_BT_SOURCE,
    POWER_MODE_BT_SINK
} PowerMode;

typedef struct {
    int dim_after_s;                /* 0 = never; default 10 */
    int screen_off_after_s;         /* 0 = never; default 30; >= dim if both */
    int screen_off_on_power_s;      /* 0 = never while on USB/DC; default 0 */
    int auto_shutdown_s;            /* 0 = off; default 43200 (12 h) */
    int playback_counts_as_activity;/* 1 = playing counts as activity; default 0 */
    /* Accelerate the dim/screen-off countdown by this factor.  100 = real
     * time; the regression harness sets 1000 so a 10 s policy step elapses in
     * 10 ms.  Clamped to 1..1000. */
    int idle_scale;
    int auto_suspend;               /* 1 = allow autosleep(mem) after 10 s;
                                     * default 0 until PWR-18 (ADR-0034) */
    int long_press_ms;              /* power-key dialog threshold; default 1500 */
    int perf_mode;                  /* PowerPerfMode; default SCREEN_ON */

    /* Display / visualizer.  These live in power.conf because the display
     * page already owns that file and they share the same save path. */
    int backlight_pct;              /* active backlight 10..100, default 100 */
    int vis_high_fps;               /* 1 = no 30 fps cap in the visualizer */
    int vis_keep_awake;             /* 1 = visualizer suppresses dim/off */

    /* Low-battery policy.  The player warns once at warn_pct and then powers
     * off after off_delay_s when capacity <= off_pct OR voltage <= off_mv.
     * Either cutoff can be disabled with 0.  Charging/external power always
     * cancels the countdown; this mirrors Sony's "AC offline" condition. */
    int low_battery_warn_pct;       /* default 10; 0 = no warning */
    int low_battery_off_pct;        /* default 3; 0 = no percent cutoff */
    int low_battery_off_mv;         /* default 3400 mV; 0 = no voltage cutoff */
    int low_battery_off_delay_s;    /* default 10; countdown before poweroff */
} PowerConfig;

void power_config_defaults(PowerConfig *cfg);
/* Snap every field to the supported set and enforce the invariants above. */
void power_config_clamp(PowerConfig *cfg);
/* Parse one key=value pair.  Returns 0 on success, -1 for an unknown key. */
int power_config_parse(PowerConfig *cfg, const char *key, int value);
/* Load/save /opt3/musicOS/data/power.conf.  load returns 0 when the file was read,
 * -1 when it is missing (defaults stay in effect). */
int power_config_load(const char *path, PowerConfig *cfg);
int power_config_load_or_default(const char *path, PowerConfig *cfg);
int power_config_save(const char *path, const PowerConfig *cfg);

typedef struct {
    int cpu1_online;  /* -1 = leave as-is, 0 = force offline, 1 = force online */
    /* 0 = use the saved original scaling_min_freq; >0 = explicit floor.  The
     * screen-on lock uses min_khz == max_khz to pin the frequency. */
    int min_khz;
    int max_khz;      /* 0 = use the saved original scaling_max_freq */
} PowerCpuPolicy;

/* Last battery snapshot read from /sys/class/power_supply/battery.  A field
 * may be -1 when the kernel/sysfs does not provide it. */
typedef struct {
    int present;
    int capacity;       /* percent 0..100, -1 = unknown */
    int voltage_uv;     /* microvolts, -1 = unknown */
    int charging;       /* 1 = Charging/Full */
    int external_power; /* 1 = USB/DC online (may be data-only USB) */
} PowerBattery;

/* Thin platform layer.  power.c never reads or writes a sysfs path itself.
 * Any op may be NULL; failures are logged and the state machine continues. */
typedef struct {
    int (*backlight_get)(int *value, int *max_value);
    int (*backlight_set)(int value);            /* 0 must really turn it off */
    int (*cpu_apply)(const PowerCpuPolicy *policy);
    void (*cpu_restore)(void);
    int (*wake_lock)(const char *name);
    int (*wake_unlock)(const char *name);
    /* Arm/disarm /sys/power/autosleep ("mem"/"off").  The player acquires a
     * wake lock before arming and releases it only when it wants the kernel to
     * enter mem; the kernel still decides based on wakeup sources. */
    int (*autosleep_set)(int enable);
    /* Write "on" to /sys/power/state after a resume from autosleep so the
     * kernel runs the late_resume handlers (panel/backlight/codec). */
    int (*request_on)(void);
    /* Arm/cancel the Android RTC_WAKEUP alarm (/dev/alarm).  epoch_s is UTC. */
    int (*alarm_arm)(int64_t epoch_s);
    int (*alarm_cancel)(void);
    /* Fill in the current battery state.  Return 0 when at least capacity or
     * voltage was read; -1 when the platform has no battery information. */
    int (*battery_read)(PowerBattery *out);
    int (*shutdown)(int reboot);                /* does not return on success */
    const char *name;
} PowerPlatform;

/* Device implementation (player/power_sysfs.c).  On the desktop host it is a
 * stub with the same shape: backlight/CPU/wake-lock calls fail, shutdown
 * refuses, so a host run can never power the machine off. */
const PowerPlatform *power_platform_device(void);

/* One-line sysfs snapshot for --power-status: backlight, CPU, wake lock and
 * battery on the device; a short "unavailable" note on the host. */
void power_platform_describe(char *buf, size_t cap);

typedef struct {
    /* POWER_UI_REFRESH_AUTO = normal, 0 = paused, >0 = fixed period in ms. */
    void (*set_ui_refresh_ms)(void *ctx, int ms);
    void (*force_redraw)(void *ctx);
    int (*audio_playing)(void *ctx);
    int (*audio_paused)(void *ctx);
    unsigned (*audio_xruns)(void *ctx);
    void (*show_shutdown_dialog)(void *ctx);
    void (*hide_shutdown_dialog)(void *ctx);
    /* Stop audio and release the presenter/EGL right before the sleep gate is
     * released.  Called only when autosleep is about to be armed.  Return
     * non-zero to veto this arm (the app has a reason to stay awake, e.g. a
     * Bluetooth peer that would lose its link); power.c then keeps the wake
     * lock and retries after a short backoff. */
    int (*prepare_suspend)(void *ctx);
    /* Screen-off panel/DSI power without releasing EGL.  Called after the
     * backlight reaches 0; returns are best-effort. */
    void (*screen_off)(void *ctx);
    /* Restore panel/DSI before the backlight and redraw.  Return 0 on
     * success; failures are logged but do not block wake. */
    int (*screen_on)(void *ctx);
    /* Reopen the presenter/EGL after resume, or when a blocker/input cancels
     * a pending sleep.  Idempotent.  Return 0 on success. */
    int (*resume_display)(void *ctx);
    /* Best-effort USB gadget/controller recovery after a resume (PWR-20/27).
     * The app should spawn it asynchronously; don't block the UI. */
    void (*recover_usb)(void *ctx);
    /* Non-zero while a background job (library scan/rebuild) must keep the
     * device awake. */
    int (*busy)(void *ctx);
    /* Non-zero while the visualizer's "keep screen on" option should suppress
     * the dim/screen-off timers (manual power-key off still works). */
    int (*keep_screen_on)(void *ctx);
    /* Stop audio, close the library and sync() before poweroff/reboot.  Called
     * once, from power_request_shutdown(), before the platform hook. */
    void (*prepare_shutdown)(void *ctx, int reboot);
    /* Low-battery UX.  warn is called once when the warning threshold is
     * crossed; cancel when charging/above-threshold clears it.  shutdown_in_s
     * is the configured countdown, or 0 when the cutoff is immediate. */
    void (*low_battery_warn)(void *ctx, const PowerBattery *battery,
                             int shutdown_in_s);
    void (*low_battery_cancel)(void *ctx);
    void (*on_state)(void *ctx, PowerState state, const char *reason);
    void *ctx;
} PowerHooks;

typedef struct Power Power;

Power *power_create(const PowerConfig *cfg, const PowerHooks *hooks,
                    const PowerPlatform *platform);
void power_destroy(Power *p);

void power_set_config(Power *p, const PowerConfig *cfg);
/* Read the current panel brightness and apply cfg->backlight_pct.  Call once
 * after power_set_config() at startup; power_print_status() deliberately does
 * not call it because that command must stay read-only. */
void power_apply_display_config(Power *p);
const PowerConfig *power_get_config(const Power *p);
PowerState power_state(const Power *p);
/* 1 when this wake can be attributed to a prepared/armed mem transition
 * (autosleep released or the RTC alarm armed).  Used to reject clock steps
 * that are not a resume (2026-12-03 review P1-10). */
int power_suspend_armed(const Power *p);
int power_display_prepared(const Power *p);

/* Non-zero while the backlight is mid-fade (the daemon then ticks at 16 ms). */
int power_fade_active(const Power *p);
/* Last battery snapshot (the frontend gets it through power.battery). */
int power_battery_read(const Power *p, PowerBattery *out);
const char *power_state_name(PowerState state);
PowerMode power_mode(const Power *p);

/* Optional diagnostics paths; pass NULL to disable.  log rotates at 128 KiB,
 * state is a single line for /run/musicos/power.state. */
void power_set_paths(Power *p, const char *log_path, const char *state_path);

/* Real user input: refreshes the idle/screen timers and, from DIM or
 * SCREEN_OFF, wakes the panel (KEY here means a wake-capable key).  Callers
 * that must stay silent while the panel is off -- media/volume keys and
 * control-plane activity (ADR-0030) -- use power_note_silent_input()
 * instead; the split-stack daemon picks between the two by state. */
void power_note_input(Power *p, PowerInputKind kind, uint64_t boot_ms);
/* Touch finger down/up.  In POWER_PERF_TOUCH this is the only thing that pins
 * the top OPP: down takes the lock, up releases it after
 * POWER_PERF_TOUCH_HOLD_MS so the tap's repaint is not downclocked.  It never
 * wakes the panel; SCREEN_OFF touches are ignored (the caller already swallows
 * them). */
void power_note_touch(Power *p, int down, uint64_t boot_ms);
/* 1 while the first touch/power-key press after a resume must be swallowed
 * (the input that woke the device must not also act twice). */
int power_resume_input_guard(const Power *p, uint64_t boot_ms);
/* Media key / control-plane activity in SCREEN_OFF: counts as user activity
 * (the idle window moves) but must not wake the panel, touch the backlight or
 * force a repaint (ADR-0030, and the frontend's 5 s power.battery poll). */
void power_note_silent_input(Power *p, uint64_t boot_ms);
/* Called after a detected suspend/resume gap: write `on`, reopen the
 * presenter, restore the screen/backlight/refresh, and force a redraw.  The
 * screen-off/idle origins are kept: a charger or RTC wake is not user input;
 * a real key/touch event resets them through power_note_input(). */
void power_notify_resume(Power *p, uint64_t boot_ms, uint64_t gap_ms);
/* The frontend confirmed its presenter/pane rebuild after a mem resume.
 * resume_display returning 1 means "waiting for this ack"; without it the
 * display_prepared flag would be cleared before the panel is usable. */
void power_resume_display_done(Power *p);
void power_note_mode(Power *p, PowerMode mode);
void power_power_key(Power *p, int pressed, uint64_t boot_ms);
/* Cancel path for the shutdown dialog (short power press / "取消"). */
void power_dialog_closed(Power *p, uint64_t boot_ms);
void power_tick(Power *p, uint64_t boot_ms);
/* Returns 0 when the shutdown hook took over, -1 when it failed. */
int power_request_shutdown(Power *p, int reboot, const char *reason);

/* Generic reference-counted mem-suspend inhibitors (ADR-0101).
 * Holding any inhibitor keeps autosleep from entering mem (screen-off still
 * works).  Used by Wi-Fi keep_awake today and reserved for future sync/web
 * transfer tasks.  Returns 0 on success, -1 if table full or not found. */
int power_inhibit_mem(Power *p, const char *tag);
int power_uninhibit_mem(Power *p, const char *tag);
int power_mem_inhibited(const Power *p);

/* Non-zero when the screen-on lock or a screen-off playback stage is applied. */
int power_cpu_policy_active(const Power *p);
const PowerCpuPolicy *power_cpu_policy(const Power *p);
/* Last battery sample (valid after the first poll); never NULL. */
const PowerBattery *power_battery(const Power *p);
void power_status_line(const Power *p, char *buf, size_t cap);

#endif /* PLAYER_POWER_H */
