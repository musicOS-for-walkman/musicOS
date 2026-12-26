/* power_test.c - host unit test for the power state machine.
 *
 *   make power-test && ./power_test
 *
 * Uses a fake platform/hooks: no sysfs, no LVGL, no audio.  The clock is
 * supplied by each power_tick()/power_power_key() call, so timing is exact.
 */
#include "shared/power.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
            g_failures++;                                                    \
        }                                                                    \
    } while (0)

static struct {
    int backlight;
    int bl_max;
    int bl_sets;
    int last_bl;
    PowerCpuPolicy cpu;
    int cpu_applied;
    int cpu_restores;
    int wake_locked;
    int wake_unlocks;
    int power_lock_held;
    int power_locks;
    int power_unlocks;
    int autosleep_calls;
    int autosleep_value;
    int autosleep_rc;
    int on_requests;
    int shutdowns;
    int last_reboot;
    int batt_valid;
    PowerBattery batt;
    int alarms;
    int alarm_cancels;
    int alarm_rc;
    long long last_alarm;
} fake;

static struct {
    int refresh;
    int refresh_calls;
    int redraws;
    int panel_offs;
    int panel_ons;
    int panel_off_bl;
    int dialog_open;
    int dialog_calls;
    int prepares;
    int prepares_suspend;
    int resume_displays;
    int resume_pending;
    int usb_recovers;
    int busy;
    int keep_screen;
    int playing;
    int paused;
    unsigned xruns;
    int warn_calls;
    int last_warn_pct;
    int last_warn_delay;
    int cancel_calls;
} fh;

static void reset_fakes(void) {
    memset(&fake, 0, sizeof(fake));
    memset(&fh, 0, sizeof(fh));
    fake.bl_max = 255;
    fake.backlight = 255;
    fake.batt.capacity = -1;
    fake.batt.voltage_uv = -1;
    fh.refresh = POWER_UI_REFRESH_AUTO;
}

static int plat_bl_get(int *value, int *max_value) {
    *value = fake.backlight;
    *max_value = fake.bl_max;
    return 0;
}
static int plat_bl_set(int value) {
    fake.backlight = value;
    fake.last_bl = value;
    fake.bl_sets++;
    return 0;
}
static int plat_cpu_apply(const PowerCpuPolicy *policy) {
    fake.cpu = *policy;
    fake.cpu_applied++;
    return 0;
}
static void plat_cpu_restore(void) { fake.cpu_restores++; }
static int plat_wake_lock(const char *name) {
    if (!strcmp(name, "musicos_power")) {
        fake.power_lock_held = 1;
        fake.power_locks++;
    } else {
        fake.wake_locked = 1;
    }
    return 0;
}
static int plat_wake_unlock(const char *name) {
    if (!strcmp(name, "musicos_power")) {
        fake.power_lock_held = 0;
        fake.power_unlocks++;
    } else {
        fake.wake_locked = 0;
        fake.wake_unlocks++;
    }
    return 0;
}
static int plat_autosleep_set(int enable) {
    fake.autosleep_calls++;
    fake.autosleep_value = enable ? 1 : 0;
    return fake.autosleep_rc;
}
static int plat_request_on(void) { fake.on_requests++; return 0; }
static int plat_alarm_arm(int64_t epoch_s) {
    fake.alarms++;
    fake.last_alarm = (long long)epoch_s;
    return fake.alarm_rc;
}
static int plat_alarm_cancel(void) {
    fake.alarm_cancels++;
    return 0;
}
static int plat_battery_read(PowerBattery *out) {
    if (!fake.batt_valid) return -1;
    *out = fake.batt;
    return 0;
}
static int plat_shutdown(int reboot) {
    fake.shutdowns++;
    fake.last_reboot = reboot;
    return -1; /* keep the test process alive; power.c must recover */
}

static const PowerPlatform PLATFORM = {
    .backlight_get = plat_bl_get,
    .backlight_set = plat_bl_set,
    .cpu_apply = plat_cpu_apply,
    .cpu_restore = plat_cpu_restore,
    .wake_lock = plat_wake_lock,
    .wake_unlock = plat_wake_unlock,
    .autosleep_set = plat_autosleep_set,
    .request_on = plat_request_on,
    .alarm_arm = plat_alarm_arm,
    .alarm_cancel = plat_alarm_cancel,
    .battery_read = plat_battery_read,
    .shutdown = plat_shutdown,
    .name = "test-fake",
};

static void hook_refresh(void *ctx, int ms) {
    (void)ctx;
    fh.refresh = ms;
    fh.refresh_calls++;
}
static void hook_redraw(void *ctx) {
    (void)ctx;
    fh.redraws++;
}
static int hook_playing(void *ctx) {
    (void)ctx;
    return fh.playing;
}
static int hook_paused(void *ctx) {
    (void)ctx;
    return fh.paused;
}
static unsigned hook_xruns(void *ctx) {
    (void)ctx;
    return fh.xruns;
}
static void hook_show(void *ctx) {
    (void)ctx;
    fh.dialog_open = 1;
    fh.dialog_calls++;
}
static void hook_hide(void *ctx) {
    (void)ctx;
    fh.dialog_open = 0;
}
static void hook_prepare(void *ctx, int reboot) {
    (void)ctx;
    (void)reboot;
    fh.prepares++;
}
static int hook_prepare_suspend(void *ctx) {
    (void)ctx;
    fh.prepares_suspend++;
    return 0;
}
static void hook_screen_off(void *ctx) {
    (void)ctx;
    fh.panel_offs++;
    fh.panel_off_bl = fake.backlight;
}
static int hook_screen_on(void *ctx) {
    (void)ctx;
    fh.panel_ons++;
    return 0;
}
static int hook_resume_display(void *ctx) {
    (void)ctx;
    fh.resume_displays++;
    return fh.resume_pending;
}
static void hook_recover_usb(void *ctx) {
    (void)ctx;
    fh.usb_recovers++;
}
static int hook_busy(void *ctx) {
    (void)ctx;
    return fh.busy;
}
static int hook_keep_screen(void *ctx) {
    (void)ctx;
    return fh.keep_screen;
}
static void hook_warn(void *ctx, const PowerBattery *b, int delay) {
    (void)ctx;
    fh.warn_calls++;
    fh.last_warn_pct = b ? b->capacity : -1;
    fh.last_warn_delay = delay;
}
static void hook_cancel(void *ctx) {
    (void)ctx;
    fh.cancel_calls++;
}
static void hook_state(void *ctx, PowerState state, const char *reason) {
    (void)ctx;
    (void)state;
    (void)reason;
}

static PowerHooks make_hooks(void) {
    PowerHooks h;
    memset(&h, 0, sizeof(h));
    h.set_ui_refresh_ms = hook_refresh;
    h.force_redraw = hook_redraw;
    h.audio_playing = hook_playing;
    h.audio_paused = hook_paused;
    h.audio_xruns = hook_xruns;
    h.show_shutdown_dialog = hook_show;
    h.hide_shutdown_dialog = hook_hide;
    h.prepare_shutdown = hook_prepare;
    h.prepare_suspend = hook_prepare_suspend;
    h.screen_off = hook_screen_off;
    h.screen_on = hook_screen_on;
    h.resume_display = hook_resume_display;
    h.recover_usb = hook_recover_usb;
    h.busy = hook_busy;
    h.keep_screen_on = hook_keep_screen;
    h.low_battery_warn = hook_warn;
    h.low_battery_cancel = hook_cancel;
    h.on_state = hook_state;
    h.ctx = NULL;
    return h;
}

static PowerConfig cfg_with(int dim, int off, int shutdown, int activity) {
    PowerConfig c;
    power_config_defaults(&c);
    c.dim_after_s = dim;
    c.screen_off_after_s = off;
    c.auto_shutdown_s = shutdown;
    c.playback_counts_as_activity = activity;
    power_config_clamp(&c);
    return c;
}

static PowerConfig cfg_susp(int shutdown) {
    PowerConfig c = cfg_with(0, 0, shutdown, 0);
    c.auto_suspend = 1;
    power_config_clamp(&c);
    return c;
}

static void test_config(void) {
    PowerConfig c;
    power_config_defaults(&c);
    CHECK(c.dim_after_s == 10);
    CHECK(c.screen_off_after_s == 30);
    CHECK(c.screen_off_on_power_s == 0);
    CHECK(c.auto_shutdown_s == 43200);
    CHECK(c.auto_suspend == 0);
    CHECK(c.low_battery_warn_pct == 10);
    CHECK(c.low_battery_off_pct == 3);
    CHECK(c.low_battery_off_mv == 3400);
    CHECK(c.low_battery_off_delay_s == 10);
    CHECK(c.backlight_pct == 100);
    CHECK(c.vis_high_fps == 0);
    CHECK(c.vis_keep_awake == 1);
    CHECK(c.perf_mode == POWER_PERF_SCREEN_ON);

    c.dim_after_s = 30;
    c.screen_off_on_power_s = 15;
    c.auto_suspend = 1;
    c.long_press_ms = 50;
    c.perf_mode = 99;
    power_config_clamp(&c);
    CHECK(c.perf_mode == POWER_PERF_OFF);
    CHECK(c.screen_off_after_s == 30); /* raised to the dim time */
    CHECK(c.screen_off_on_power_s == 30); /* same invariant on external power */
    CHECK(c.auto_suspend == 1);        /* configurable since ADR-0034 */
    CHECK(c.long_press_ms == 800);

    c.dim_after_s = 45;
    c.screen_off_after_s = 0;
    c.auto_shutdown_s = 5000;
    power_config_clamp(&c);
    CHECK(c.dim_after_s == 30);
    CHECK(c.auto_shutdown_s == 3600); /* 5000 snaps to the nearest option */
    CHECK(c.screen_off_after_s == 0);

    PowerConfig parsed;
    power_config_defaults(&parsed);
    CHECK(power_config_parse(&parsed, "dim", 15) == 0);
    CHECK(power_config_parse(&parsed, "off_on_power", 60) == 0);
    CHECK(parsed.screen_off_on_power_s == 60);
    CHECK(parsed.dim_after_s == 15);
    CHECK(power_config_parse(&parsed, "auto_shutdown_s", 3600) == 0);
    CHECK(power_config_parse(&parsed, "low_battery_off", 5) == 0);
    CHECK(parsed.low_battery_off_pct == 5);
    CHECK(power_config_parse(&parsed, "low_battery_mv", 3350) == 0);
    CHECK(parsed.low_battery_off_mv == 3350);
    CHECK(power_config_parse(&parsed, "brightness", 25) == 0);
    CHECK(parsed.backlight_pct == 25);
    CHECK(power_config_parse(&parsed, "visualizer_fps", 1) == 0);
    CHECK(parsed.vis_high_fps == 1);
    CHECK(power_config_parse(&parsed, "visualizer_keep_awake", 0) == 0);
    CHECK(parsed.vis_keep_awake == 0);
    CHECK(power_config_parse(&parsed, "perf_mode", POWER_PERF_TOUCH) == 0);
    CHECK(parsed.perf_mode == POWER_PERF_TOUCH);
    CHECK(power_config_parse(&parsed, "nonsense", 1) == -1);

    char path[128];
    snprintf(path, sizeof(path), "/tmp/musicos-power-test-%ld.conf", (long)getpid());
    PowerConfig saved = cfg_with(15, 60, 7200, 1);
    saved.screen_off_on_power_s = 120;
    saved.low_battery_warn_pct = 12;
    saved.low_battery_off_pct = 5;
    saved.low_battery_off_mv = 3350;
    saved.low_battery_off_delay_s = 5;
    saved.auto_suspend = 1;
    saved.backlight_pct = 50;
    saved.vis_high_fps = 1;
    saved.vis_keep_awake = 0;
    saved.perf_mode = POWER_PERF_TOUCH;
    CHECK(power_config_save(path, &saved) == 0);
    PowerConfig loaded;
    CHECK(power_config_load(path, &loaded) == 0);
    CHECK(loaded.dim_after_s == 15);
    CHECK(loaded.screen_off_after_s == 60);
    CHECK(loaded.screen_off_on_power_s == 120);
    CHECK(loaded.auto_shutdown_s == 7200);
    CHECK(loaded.playback_counts_as_activity == 1);
    CHECK(loaded.auto_suspend == 1);   /* explicit opt-in persists (ADR-0099) */
    CHECK(loaded.low_battery_warn_pct == 12);
    CHECK(loaded.low_battery_off_pct == 5);
    CHECK(loaded.low_battery_off_mv == 3350);
    CHECK(loaded.low_battery_off_delay_s == 5);
    CHECK(loaded.backlight_pct == 50);
    CHECK(loaded.vis_high_fps == 1);
    CHECK(loaded.vis_keep_awake == 0);
    CHECK(loaded.perf_mode == POWER_PERF_TOUCH);
    unlink(path);
    CHECK(power_config_load(path, &loaded) == -1);

    /* A pre-v2 file is rebuilt atomically at startup (R07). */
    FILE *old = fopen(path, "w");
    if (old) {
        fprintf(old, "auto_suspend=1\ndim_after_s=10\n");
        fclose(old);
        CHECK(power_config_load_or_default(path, &loaded) == 0);
        CHECK(loaded.auto_suspend == 0);
        CHECK(power_config_load(path, &loaded) == 0);
        CHECK(loaded.auto_suspend == 0);
        unlink(path);
    }

    /* No schema_version means no migration: the caller keeps defaults
     * (schema v2, spec R07). */
    FILE *f = fopen(path, "w");
    if (f) {
        fprintf(f, "auto_suspend=1\ndim_after_s=10\n");
        fclose(f);
        CHECK(power_config_load(path, &loaded) == -2);
        power_config_defaults(&loaded);
        CHECK(loaded.auto_suspend == 0);
        unlink(path);
    }
}


static void test_backlight_config(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 0, 0);
    c.backlight_pct = 25;
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(p != NULL);
    power_apply_display_config(p);
    CHECK(fake.backlight == 63); /* 25% of 255 */

    PowerConfig next = *power_get_config(p);
    next.backlight_pct = 50;
    power_set_config(p, &next);
    CHECK(fake.backlight == 127);
    power_destroy(p);
}
static void test_keep_screen_on(void) {
    reset_fakes();
    PowerConfig c = cfg_with(10, 30, 0, 0);
    PowerHooks h = make_hooks();
    fh.keep_screen = 1;
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(p != NULL);
    power_tick(p, 1000);
    power_tick(p, 60000);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.bl_sets == 0);

    fh.keep_screen = 0;
    power_tick(p, 61000);
    CHECK(power_state(p) == POWER_ACTIVE);
    power_tick(p, 72000);
    CHECK(power_state(p) == POWER_DIM);
    power_destroy(p);
}

static void test_dim_and_off(void) {
    reset_fakes();
    PowerConfig c = cfg_with(10, 30, 0, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(p != NULL);

    power_tick(p, 1000); /* first tick: idle origin */
    power_tick(p, 10999);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.bl_sets == 0);

    power_tick(p, 11000);
    CHECK(power_state(p) == POWER_DIM);
    CHECK(fake.last_bl == 63); /* 25% of 255 */
    CHECK(fh.refresh == 1000);
    CHECK(fake.bl_sets == 1);

    power_tick(p, 30999);
    CHECK(power_state(p) == POWER_DIM);

    power_tick(p, 31000);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    /* The 180 ms fade-out must run before MTKFB_POWEROFF cuts the panel. */
    CHECK(fh.panel_offs == 0);
    CHECK(fake.last_bl > 0);

    power_tick(p, 31090); /* mid-fade: still no panel power-down */
    CHECK(fh.panel_offs == 0);
    CHECK(fake.last_bl > 0 && fake.last_bl < 63);

    power_tick(p, 31200); /* finish the 180 ms fade-out */
    CHECK(fake.last_bl == 0);
    CHECK(fh.panel_offs == 1);
    CHECK(fh.panel_off_bl == 0); /* panel down only after backlight is 0 */
    CHECK(fh.refresh == 0);

    /* Screen-off touch is inert: no wake, no backlight, no timer reset. */
    power_note_input(p, POWER_INPUT_TOUCH, 31500);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    CHECK(fake.last_bl == 0);
    CHECK(fh.refresh == 0);
    CHECK(fake.on_requests == 0);

    /* Only the power key wakes from SCREEN_OFF. */
    power_power_key(p, 1, 32000);
    power_power_key(p, 0, 32100);
    power_tick(p, 32200); /* finish the fade-in */
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.last_bl == 255);
    CHECK(fh.panel_offs == 1);
    CHECK(fh.panel_ons == 1);
    CHECK(fh.refresh == POWER_UI_REFRESH_AUTO);
    CHECK(fh.redraws > 0);

    power_destroy(p);
}

static void test_wake_during_fade_out(void) {
    reset_fakes();
    PowerConfig c = cfg_with(10, 30, 0, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(p != NULL);

    power_tick(p, 1000);
    power_tick(p, 11000); /* DIM at 25% */
    power_tick(p, 31000); /* screen-off starts the fade-out */
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    CHECK(fh.panel_offs == 0);

    /* Wake 50 ms into the 180 ms ramp: the panel was never powered down, so
     * the pending request must be dropped instead of firing after the wake. */
    power_tick(p, 31050);
    CHECK(fake.last_bl > 0);
    power_power_key(p, 1, 31060);
    power_power_key(p, 0, 31070);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fh.panel_ons == 1);

    power_tick(p, 31300); /* finish the fade-in */
    CHECK(fake.last_bl == 255);
    CHECK(fh.panel_offs == 0);
    CHECK(fh.redraws > 0);

    power_destroy(p);
}

static void test_dim_touch_wakes(void) {
    reset_fakes();
    PowerConfig c = cfg_with(10, 30, 0, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    power_tick(p, 1000);
    power_tick(p, 11000);
    CHECK(power_state(p) == POWER_DIM);
    CHECK(fake.last_bl == 63);
    CHECK(fake.cpu_applied == 1); /* DIM keeps the screen-on lock */

    power_note_input(p, POWER_INPUT_TOUCH, 11500);
    power_tick(p, 11700);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.last_bl == 255);
    CHECK(fh.refresh == POWER_UI_REFRESH_AUTO);
    CHECK(fake.cpu_applied == 1); /* DIM wake does not rewrite the lock */
    power_destroy(p);
}

static void test_off_touch_keeps_idle(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 3600, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    power_tick(p, 2500);
    char line[1024];
    power_status_line(p, line, sizeof(line));
    CHECK(strstr(line, "idle=1s") != NULL);

    power_note_input(p, POWER_INPUT_TOUCH, 2500);
    power_tick(p, 3500);
    power_status_line(p, line, sizeof(line));
    CHECK(strstr(line, "idle=2s") != NULL);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    CHECK(fake.last_bl == 0);
    power_destroy(p);
}

static void test_power_key(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 0, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    /* Short press: awake -> screen off. */
    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1200);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    power_tick(p, 1400);
    CHECK(fake.last_bl == 0);

    /* Short press while off: wake, and the release must not turn it off again. */
    power_power_key(p, 1, 2000);
    power_tick(p, 2200);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.last_bl == 255);
    power_power_key(p, 0, 2200);
    CHECK(power_state(p) == POWER_ACTIVE);

    /* Long press opens the dialog at 1.5 s; release keeps it open. */
    power_power_key(p, 1, 10000);
    power_tick(p, 11000);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fh.dialog_open == 0);
    power_tick(p, 11500);
    CHECK(power_state(p) == POWER_DIALOG);
    CHECK(fh.dialog_open == 1);
    CHECK(fh.dialog_calls == 1);
    power_power_key(p, 0, 12000);
    CHECK(power_state(p) == POWER_DIALOG);
    CHECK(fh.dialog_open == 1);

    /* A new short press cancels the dialog (no shutdown). */
    power_power_key(p, 1, 13000);
    power_power_key(p, 0, 13200);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fh.dialog_open == 0);
    CHECK(fake.shutdowns == 0);

    /* Long press from DIM wakes the screen before showing the dialog. */
    fh.refresh = 1000;
    {
        PowerConfig dim_cfg = cfg_with(10, 0, 0, 0);
        PowerHooks dh = make_hooks();
        Power *dp = power_create(&dim_cfg, &dh, &PLATFORM);
        power_tick(dp, 1000);
        power_tick(dp, 11000);
        CHECK(power_state(dp) == POWER_DIM);
        power_power_key(dp, 1, 12000);
        power_tick(dp, 13600);
        CHECK(power_state(dp) == POWER_DIALOG);
        CHECK(fh.refresh == POWER_UI_REFRESH_AUTO);
        power_destroy(dp);
        fh.dialog_open = 0;
    }

    /* Dialog "关机" button path. */
    fh.dialog_open = 1;
    CHECK(power_request_shutdown(p, 0, "dialog_shutdown") == -1);
    CHECK(fake.shutdowns == 1);
    CHECK(fake.last_reboot == 0);
    CHECK(fh.prepares == 1);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fh.dialog_open == 0);

    /* Reboot button path. */
    CHECK(power_request_shutdown(p, 1, "dialog_reboot") == -1);
    CHECK(fake.shutdowns == 2);
    CHECK(fake.last_reboot == 1);

    power_destroy(p);
}

static void test_screen_on_cpu_lock(void) {
    reset_fakes();
    PowerConfig c = cfg_with(10, 30, 0, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    /* The player starts with the panel on: min == max == top OPP. */
    CHECK(fake.cpu_applied == 1);
    CHECK(fake.cpu.min_khz == 1300000);
    CHECK(fake.cpu.max_khz == 1300000);
    CHECK(fake.cpu.cpu1_online == -1);
    CHECK(power_cpu_policy_active(p) == 1);

    power_tick(p, 1000);
    CHECK(fake.cpu_applied == 1); /* already locked, no repeated writes */

    power_tick(p, 12000);
    CHECK(power_state(p) == POWER_DIM);
    CHECK(fake.cpu_applied == 1); /* DIM still counts as screen-on */

    power_tick(p, 45000);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    CHECK(fake.cpu_restores == 1); /* release the lock before downclocking */
    CHECK(power_cpu_policy_active(p) == 0);

    power_power_key(p, 1, 50000);
    power_power_key(p, 0, 50100);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.cpu_applied == 2);
    CHECK(fake.cpu.min_khz == 1300000);
    CHECK(fake.cpu.max_khz == 1300000);
    CHECK(power_cpu_policy_active(p) == 1);

    power_tick(p, 50200);
    CHECK(fake.cpu_applied == 2);
    power_destroy(p);
}

/* ADR-0074: the screen-on lock is now one of three policies.  Touch mode must
 * not pin the CPU at startup, must lock for the gesture, and must release after
 * the hold window; off mode must never write the cpufreq nodes. */
static void test_perf_modes(void) {
    reset_fakes();
    PowerConfig c = cfg_with(10, 30, 0, 0);
    c.perf_mode = POWER_PERF_TOUCH;
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(fake.cpu_applied == 0);            /* no screen-on lock */
    CHECK(power_cpu_policy_active(p) == 0);

    power_note_touch(p, 1, 1000);
    CHECK(fake.cpu_applied == 1);
    CHECK(fake.cpu.min_khz == 1300000);
    CHECK(fake.cpu.max_khz == 1300000);
    CHECK(power_cpu_policy_active(p) == 1);

    /* Holding still generates no further events; the lock must stay. */
    power_tick(p, 2000);
    power_note_touch(p, 0, 3000);
    CHECK(power_cpu_policy_active(p) == 1);
    power_tick(p, 3000 + POWER_PERF_TOUCH_HOLD_MS - 1);
    CHECK(power_cpu_policy_active(p) == 1);
    power_tick(p, 3000 + POWER_PERF_TOUCH_HOLD_MS);
    CHECK(power_cpu_policy_active(p) == 0);
    CHECK(fake.cpu_restores >= 1);

    /* Screen-off touches never lock (the caller swallows them). */
    power_power_key(p, 1, 5000);
    power_power_key(p, 0, 5100);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    int applied = fake.cpu_applied;
    power_note_touch(p, 1, 5200);
    CHECK(fake.cpu_applied == applied);
    CHECK(power_cpu_policy_active(p) == 0);
    power_destroy(p);

    /* Off mode: no lock at startup, on wake, or on touch. */
    reset_fakes();
    c = cfg_with(0, 0, 0, 0);
    c.perf_mode = POWER_PERF_OFF;
    h = make_hooks();
    p = power_create(&c, &h, &PLATFORM);
    CHECK(fake.cpu_applied == 0);
    power_note_touch(p, 1, 1000);
    CHECK(fake.cpu_applied == 0);
    power_note_touch(p, 0, 1100);
    power_power_key(p, 1, 2000);
    power_power_key(p, 0, 2100);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    power_power_key(p, 1, 3000);
    power_power_key(p, 0, 3100);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.cpu_applied == 0);
    CHECK(power_cpu_policy_active(p) == 0);
    power_destroy(p);

    /* Changing the policy at runtime takes effect immediately. */
    reset_fakes();
    c = cfg_with(0, 0, 0, 0);
    h = make_hooks();
    p = power_create(&c, &h, &PLATFORM);
    CHECK(fake.cpu_applied == 1);            /* default screen-on lock */
    PowerConfig next = *power_get_config(p);
    next.perf_mode = POWER_PERF_OFF;
    power_set_config(p, &next);
    CHECK(power_cpu_policy_active(p) == 0);
    CHECK(fake.cpu_restores >= 1);

    next.perf_mode = POWER_PERF_TOUCH;
    power_set_config(p, &next);
    CHECK(fake.cpu_applied == 1);            /* still no eager lock */
    power_note_touch(p, 1, 4000);
    CHECK(fake.cpu_applied == 2);
    CHECK(power_cpu_policy_active(p) == 1);

    next.perf_mode = POWER_PERF_SCREEN_ON;
    power_set_config(p, &next);
    CHECK(fake.cpu_applied == 3);            /* immediately pinned again */
    CHECK(power_cpu_policy_active(p) == 1);
    power_destroy(p);
}

static void test_screen_off_playback(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 0, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(fake.cpu_applied == 1); /* screen-on lock */
    fh.playing = 1;

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    CHECK(fake.cpu_restores == 1); /* screen-off releases the lock */

    power_tick(p, 3000); /* 1.9 s after screen off */
    CHECK(fake.cpu_applied == 1);

    power_tick(p, 3200); /* > 2 s */
    CHECK(fake.cpu_applied == 2);
    CHECK(fake.cpu.min_khz == 0); /* 0 = original 598 MHz floor */
    CHECK(fake.cpu.max_khz == 747500);
    CHECK(fake.cpu.cpu1_online == 0);
    CHECK(fake.wake_locked == 1);

    /* No xrun increase: stay at stage 0. */
    power_tick(p, 20000);
    CHECK(fake.cpu_applied == 2);

    /* Xruns escalate one stage per 30 s hold. */
    fh.xruns = 1;
    power_tick(p, 21000);
    power_tick(p, 33300);
    CHECK(fake.cpu_applied == 3);
    CHECK(fake.cpu.max_khz == 1040000);

    fh.xruns = 2;
    power_tick(p, 34400);
    power_tick(p, 63400);
    CHECK(fake.cpu_applied == 4);
    CHECK(fake.cpu.max_khz == 1300000);
    CHECK(fake.cpu.cpu1_online == 0);

    fh.xruns = 3;
    power_tick(p, 64500);
    power_tick(p, 93500);
    CHECK(fake.cpu_applied == 5);
    CHECK(fake.cpu.max_khz == 1300000);
    CHECK(fake.cpu.cpu1_online == 1);

    /* Pause while screen off: CPU is restored, wake lock released. */
    fh.playing = 0;
    fh.paused = 1;
    power_tick(p, 100000);
    CHECK(fake.cpu_restores == 2);
    CHECK(fake.wake_locked == 0);
    CHECK(power_state(p) == POWER_SCREEN_OFF);

    /* Wake restores the backlight/refresh and re-applies the screen-on lock. */
    power_power_key(p, 1, 101000);
    power_power_key(p, 0, 101100);
    power_tick(p, 101200);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.last_bl == 255);
    CHECK(fake.cpu_restores == 2);
    CHECK(fake.cpu_applied == 6);
    CHECK(fake.cpu.min_khz == 1300000);
    CHECK(fake.cpu.max_khz == 1300000);

    power_destroy(p);
}

static void test_external_mode(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 0, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(fake.cpu_applied == 1); /* screen-on lock */
    fh.playing = 1;
    power_note_mode(p, POWER_MODE_USBDAC);

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    power_tick(p, 10000);
    CHECK(fake.cpu_applied == 1); /* no downclock in USB DAC mode */
    CHECK(fake.cpu_restores == 1); /* only the screen-off unlock */
    CHECK(fake.wake_locked == 0);
    power_destroy(p);
}

static void test_idle_shutdown(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 3600, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    power_tick(p, 1000);
    power_tick(p, 1000 + 3599 * 1000);
    CHECK(fake.shutdowns == 0);
    power_tick(p, 1000 + 3600 * 1000 + 100);
    CHECK(fake.shutdowns == 1);
    CHECK(fake.last_reboot == 0);
    CHECK(power_state(p) == POWER_ACTIVE); /* platform refused */
    power_destroy(p);

    /* Playback counts as activity: no shutdown while playing, then the timer
     * restarts at the pause. */
    reset_fakes();
    c = cfg_with(0, 0, 3600, 1);
    h = make_hooks();
    p = power_create(&c, &h, &PLATFORM);
    fh.playing = 1;
    uint64_t t = 1000;
    for (; t <= 10u * 3600u * 1000u; t += 60000) power_tick(p, t);
    CHECK(fake.shutdowns == 0);
    fh.playing = 0;
    fh.paused = 1;
    power_tick(p, t);
    power_tick(p, t + 3599 * 1000);
    CHECK(fake.shutdowns == 0);
    power_tick(p, t + 3600 * 1000 + 100);
    CHECK(fake.shutdowns == 1);
    power_destroy(p);

    /* External modes never idle-shutdown. */
    reset_fakes();
    c = cfg_with(0, 0, 3600, 0);
    h = make_hooks();
    p = power_create(&c, &h, &PLATFORM);
    power_note_mode(p, POWER_MODE_BT_SINK);
    power_tick(p, 1000);
    power_tick(p, 1000 + 7200 * 1000);
    CHECK(fake.shutdowns == 0);
    power_destroy(p);
}

static void test_autosleep_grace(void) {
    reset_fakes();
    PowerConfig c = cfg_susp(0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(fake.autosleep_calls >= 1);
    CHECK(fake.autosleep_value == 0);   /* start disarmed */
    CHECK(fake.power_lock_held == 1);   /* but the player lock is held */

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    CHECK(power_state(p) == POWER_SCREEN_OFF);

    power_tick(p, 6000);      /* eligible, 10 s grace starts */
    CHECK(fake.autosleep_value == 0);
    CHECK(fake.power_lock_held == 1);
    CHECK(fh.prepares_suspend == 0);
    power_tick(p, 15000);     /* 9 s */
    CHECK(fake.autosleep_value == 0);
    power_tick(p, 16000);     /* 10 s: arm autosleep, release the lock */
    CHECK(fake.autosleep_value == 1);
    CHECK(fake.power_lock_held == 0);
    CHECK(fh.prepares_suspend == 1);
    CHECK(power_state(p) == POWER_SCREEN_OFF);

    /* Simulate the kernel waking: reclaim the lock and disarm autosleep
     * before touching panel/UI. */
    power_notify_resume(p, 30000, 14000);
    power_tick(p, 30200);
    CHECK(fake.power_lock_held == 1);
    CHECK(fake.autosleep_value == 0);
    CHECK(fake.on_requests == 1);
    CHECK(fh.resume_displays >= 1);
    CHECK(fh.usb_recovers == 1);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.last_bl == 255);
    CHECK(fh.refresh == POWER_UI_REFRESH_AUTO);
    CHECK(fh.redraws > 0);
    CHECK(power_resume_input_guard(p, 30500) == 1);
    power_power_key(p, 1, 30500);
    power_power_key(p, 0, 30600);
    CHECK(power_resume_input_guard(p, 30600) == 0);
    CHECK(power_state(p) == POWER_ACTIVE);
    power_destroy(p);
}

static void test_resume_backlight_masked_until_ack(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 0, 0);
    c.backlight_pct = 25;          /* user setting: 63 of 255 */
    c.auto_suspend = 1;
    fh.resume_pending = 1;         /* the frontend must rebuild the presenter */
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(p != NULL);
    power_apply_display_config(p);
    CHECK(fake.backlight == 63);

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    power_tick(p, 6000);
    power_tick(p, 16000);
    CHECK(fake.autosleep_value == 1);
    CHECK(fake.backlight == 0);

    power_notify_resume(p, 30000, 14000);
    power_tick(p, 30200);
    CHECK(fh.resume_displays >= 1);
    /* The wake path re-applies bl_saved, but the presenter is not ready yet:
     * the backlight must stay masked instead of lighting a dead EGL frame. */
    CHECK(fake.last_bl == 0);
    CHECK(fake.backlight == 0);

    fh.resume_pending = 0;
    power_resume_display_done(p);
    /* Restore the user's level, not a hard-coded 255. */
    CHECK(fake.backlight == 63);
    CHECK(fake.last_bl == 63);
    power_destroy(p);
}

static void test_autosleep_blockers(void) {
    reset_fakes();
    PowerConfig c = cfg_susp(0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    fake.batt_valid = 1;
    fake.batt.present = 1;
    fake.batt.capacity = 50;
    fake.batt.voltage_uv = 3800000;

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    CHECK(power_state(p) == POWER_SCREEN_OFF);

    fh.playing = 1;
    power_tick(p, 6000);
    power_tick(p, 30000);
    CHECK(fake.autosleep_value == 0);
    CHECK(fake.power_lock_held == 1);

    fh.playing = 0;
    fake.batt.capacity = 5;      /* <= warn threshold: battd is frozen in mem */
    power_tick(p, 40000);
    CHECK(fake.autosleep_value == 0);

    fake.batt.capacity = 50;
    fake.batt.external_power = 1; /* charger/USB: Sony does not sleep */
    power_tick(p, 50000);
    CHECK(fake.autosleep_value == 0);

    fake.batt.external_power = 0;
    power_note_mode(p, POWER_MODE_USBDAC);
    power_tick(p, 60000);
    CHECK(fake.autosleep_value == 0);

    power_note_mode(p, POWER_MODE_LOCAL);
    fh.busy = 1;
    power_tick(p, 70000);
    CHECK(fake.autosleep_value == 0);

    fh.busy = 0;
    power_tick(p, 80000);        /* eligible again; grace starts */
    CHECK(fake.autosleep_value == 0);
    power_tick(p, 90000);        /* 10 s */
    CHECK(fake.autosleep_value == 1);
    CHECK(fake.power_lock_held == 0);
    power_destroy(p);
}

static void test_autosleep_failure(void) {
    reset_fakes();
    fake.autosleep_rc = -1;
    PowerConfig c = cfg_susp(0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    CHECK(fake.power_lock_held == 1);
    CHECK(fake.autosleep_calls >= 1);
    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    power_tick(p, 6000);
    power_tick(p, 16000);
    CHECK(fake.autosleep_value == 0);
    CHECK(fake.power_lock_held == 1);
    CHECK(fh.prepares_suspend == 0);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    char line[1024];
    power_status_line(p, line, sizeof(line));
    CHECK(strstr(line, "autosleep=unavailable") != NULL);
    power_destroy(p);
}

static void test_autosleep_input_cancels(void) {
    reset_fakes();
    PowerConfig c = cfg_susp(0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    power_tick(p, 6000);
    power_tick(p, 16000);
    CHECK(fake.autosleep_value == 1);
    CHECK(fake.power_lock_held == 0);
    CHECK(power_state(p) == POWER_SCREEN_OFF);

    /* A screen-off touch must not close the gate or wake the panel. */
    power_note_input(p, POWER_INPUT_TOUCH, 17000);
    CHECK(fake.power_lock_held == 0);
    CHECK(fake.autosleep_value == 1);
    CHECK(power_state(p) == POWER_SCREEN_OFF);

    /* A real key still cancels the gate before entry. */
    power_note_input(p, POWER_INPUT_KEY, 17500);
    CHECK(fake.power_lock_held == 1);
    CHECK(fake.autosleep_value == 0);
    CHECK(fh.resume_displays >= 1);
    CHECK(power_state(p) == POWER_ACTIVE);
    power_destroy(p);
}

static void test_autosleep_off(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 0, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(fake.autosleep_calls >= 1);
    CHECK(fake.autosleep_value == 0);
    CHECK(fake.power_lock_held == 0);
    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    power_tick(p, 6000);
    power_tick(p, 16000);
    CHECK(fake.autosleep_value == 0);
    CHECK(fake.power_lock_held == 0);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    power_destroy(p);
}

static void test_idle_alarm(void) {
    reset_fakes();
    PowerConfig c = cfg_susp(3600);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    power_tick(p, 6000);
    power_tick(p, 16000);
    CHECK(fake.autosleep_value == 1);
    CHECK(fake.alarms == 1);
    CHECK(fake.last_alarm > 0);
    CHECK(fake.power_lock_held == 0);
    CHECK(power_state(p) == POWER_SCREEN_OFF);

    power_notify_resume(p, 30000, 14000);
    power_tick(p, 30200);
    CHECK(fake.power_lock_held == 1);
    CHECK(fake.autosleep_value == 0);
    CHECK(fake.alarm_cancels == 1);
    CHECK(power_state(p) == POWER_ACTIVE);
    power_destroy(p);

    /* Without a usable alarm the device must stay in screen-off, not arm
     * autosleep into a state where the 12 h deadline is lost. */
    reset_fakes();
    fake.alarm_rc = -1;
    h = make_hooks();
    p = power_create(&c, &h, &PLATFORM);
    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    power_tick(p, 6000);
    power_tick(p, 16000);
    CHECK(fake.autosleep_value == 0);
    CHECK(fake.power_lock_held == 1);
    CHECK(fh.prepares_suspend == 0);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    power_destroy(p);
}

static void test_resume_keeps_idle(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 3600, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1100);
    CHECK(power_state(p) == POWER_SCREEN_OFF);

    /* A charger/RTC wake is not user input: keep the 1 h deadline. */
    power_notify_resume(p, 3700000, 3699000);
    CHECK(power_state(p) == POWER_ACTIVE);
    power_tick(p, 3701000);      /* within the 2 s input guard */
    CHECK(fake.shutdowns == 0);
    power_tick(p, 3705000);      /* guard over, deadline already passed */
    CHECK(fake.shutdowns == 1);
    CHECK(fh.prepares == 1);
    power_destroy(p);
}

static void test_playback_activity_keeps_screen_timeout(void) {
    reset_fakes();
    PowerConfig c = cfg_with(10, 0, 0, 1);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    fh.playing = 1;
    power_tick(p, 1000);
    power_tick(p, 11000);
    CHECK(power_state(p) == POWER_DIM); /* playback is not a screen activity */
    power_destroy(p);
}

static void test_low_battery(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 0, 0);
    c.low_battery_warn_pct = 10;
    c.low_battery_off_pct = 3;
    c.low_battery_off_mv = 3400;
    c.low_battery_off_delay_s = 10;
    power_config_clamp(&c);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(p != NULL);

    fake.batt_valid = 1;
    fake.batt.present = 1;
    fake.batt.capacity = 15;
    fake.batt.voltage_uv = 3800000;

    power_tick(p, 1000);
    CHECK(fh.warn_calls == 0);
    CHECK(fake.shutdowns == 0);

    fake.batt.capacity = 10;
    power_tick(p, 6000);
    CHECK(fh.warn_calls == 1);
    CHECK(fh.last_warn_pct == 10);
    CHECK(fh.last_warn_delay == 10);
    CHECK(fake.shutdowns == 0);

    fake.batt.capacity = 3;
    power_tick(p, 11000);
    CHECK(fake.shutdowns == 0);       /* countdown starts at 11 s */
    power_tick(p, 16000);
    CHECK(fake.shutdowns == 0);       /* only 5 s elapsed */
    power_tick(p, 21000);
    CHECK(fake.shutdowns == 1);       /* 10 s elapsed */
    CHECK(fake.last_reboot == 0);
    CHECK(fh.prepares == 1);
    power_destroy(p);

    /* Charging/external power cancels both the countdown and the warning. */
    reset_fakes();
    h = make_hooks();
    p = power_create(&c, &h, &PLATFORM);
    fake.batt_valid = 1;
    fake.batt.present = 1;
    fake.batt.capacity = 10;
    fake.batt.voltage_uv = 3600000;
    power_tick(p, 1000);
    CHECK(fh.warn_calls == 1);
    fake.batt.capacity = 2;
    fake.batt.external_power = 1;
    power_tick(p, 6000);
    CHECK(fh.cancel_calls == 1);
    power_tick(p, 60000);
    CHECK(fake.shutdowns == 0);
    power_destroy(p);

    /* Voltage cutoff works even when percent is still high. */
    reset_fakes();
    h = make_hooks();
    p = power_create(&c, &h, &PLATFORM);
    fake.batt_valid = 1;
    fake.batt.present = 1;
    fake.batt.capacity = 50;
    fake.batt.voltage_uv = 3390000;
    power_tick(p, 1000);
    CHECK(fh.warn_calls == 1); /* warn even when the gauge still says 50% */
    power_tick(p, 6000);
    CHECK(fh.warn_calls == 1); /* not repeated while the countdown runs */
    CHECK(fake.shutdowns == 0);
    power_tick(p, 11000);
    CHECK(fake.shutdowns == 1);
    power_destroy(p);
}

static void test_silent_input(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 0, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1200);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    power_tick(p, 1400);
    int bl_sets = fake.bl_sets;

    /* ADR-0030: media key in SCREEN_OFF does not wake or touch backlight. */
    power_note_silent_input(p, 2000);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    CHECK(fake.last_bl == 0);
    CHECK(fake.bl_sets == bl_sets);

    power_note_input(p, POWER_INPUT_KEY, 3000);
    power_tick(p, 3200);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.last_bl == 255);

    power_destroy(p);
}

static void test_resume(void) {
    reset_fakes();
    PowerConfig c = cfg_with(0, 0, 0, 0);
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);

    power_power_key(p, 1, 1000);
    power_power_key(p, 0, 1200);
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    power_tick(p, 1400);
    int bl_sets = fake.bl_sets;

    power_notify_resume(p, 30000, 25000);
    power_tick(p, 30200);
    CHECK(fake.on_requests == 1);
    CHECK(power_state(p) == POWER_ACTIVE);
    CHECK(fake.last_bl > 0);
    CHECK(fake.bl_sets > bl_sets);
    CHECK(fh.refresh == POWER_UI_REFRESH_AUTO);
    CHECK(fh.redraws > 0);

    /* Resume while already active still writes on and repaints. */
    power_notify_resume(p, 40000, 5000);
    CHECK(fake.on_requests == 2);
    CHECK(power_state(p) == POWER_ACTIVE);

    power_destroy(p);
}

static void test_external_power_screen_off(void) {
    reset_fakes();
    PowerConfig c = cfg_with(10, 30, 0, 0);
    c.screen_off_on_power_s = 60;
    power_config_clamp(&c);
    fake.batt_valid = 1;
    fake.batt.external_power = 1;
    fake.batt.charging = 1;
    fake.batt.capacity = 80;
    fake.batt.voltage_uv = 4000000;
    PowerHooks h = make_hooks();
    Power *p = power_create(&c, &h, &PLATFORM);
    CHECK(p != NULL);

    power_tick(p, 1000);
    power_tick(p, 11000); /* dim at 10 s */
    CHECK(power_state(p) == POWER_DIM);
    power_tick(p, 31000); /* battery timeout would fire here */
    CHECK(power_state(p) == POWER_DIM);
    power_tick(p, 61000); /* external timeout is 60 s */
    CHECK(power_state(p) == POWER_SCREEN_OFF);
    power_destroy(p);
}

int main(void) {
    test_config();
    test_backlight_config();
    test_resume_backlight_masked_until_ack();
    test_keep_screen_on();
    test_dim_and_off();
    test_external_power_screen_off();
    test_wake_during_fade_out();
    test_dim_touch_wakes();
    test_off_touch_keeps_idle();
    test_power_key();
    test_silent_input();
    test_resume();
    test_screen_on_cpu_lock();
    test_perf_modes();
    test_screen_off_playback();
    test_external_mode();
    test_idle_shutdown();
    test_low_battery();
    test_autosleep_grace();
    test_autosleep_blockers();
    test_autosleep_failure();
    test_autosleep_input_cancels();
    test_autosleep_off();
    test_idle_alarm();
    test_resume_keeps_idle();
    test_playback_activity_keeps_screen_timeout();

    if (g_failures) {
        printf("RESULT=FAIL failures=%d\n", g_failures);
        return 1;
    }
    printf("RESULT=PASS\n");
    return 0;
}
