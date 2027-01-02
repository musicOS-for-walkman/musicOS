#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "shared/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* power settings (see docs/power-management.md §4.1)                  */
/* ------------------------------------------------------------------ */

static const int DIM_SECONDS[] = {0, 10, 15, 30, 60, 120, 300};
static const UiStrId DIM_LABEL_IDS[] = {
    STR_SET_OFF, STR_SET_DUR_10S, STR_SET_DUR_15S, STR_SET_DUR_30S,
    STR_SET_DUR_1M, STR_SET_DUR_2M, STR_SET_DUR_5M
};
static const int OFF_SECONDS[] = {0, 15, 30, 60, 120, 300, 600};
static const UiStrId OFF_LABEL_IDS[] = {
    STR_SET_OFF, STR_SET_DUR_15S, STR_SET_DUR_30S, STR_SET_DUR_1M,
    STR_SET_DUR_2M, STR_SET_DUR_5M, STR_SET_DUR_10M
};
static const int SHUTDOWN_SECONDS[] = {0, 3600, 7200, 14400, 28800, 43200, 86400};
static const UiStrId SHUTDOWN_LABEL_IDS[] = {
    STR_SET_OFF, STR_SET_DUR_1H, STR_SET_DUR_2H, STR_SET_DUR_4H,
    STR_SET_DUR_8H, STR_SET_DUR_12H, STR_SET_DUR_24H
};
static const int LOW_BATTERY_PCT[] = {0, 1, 3, 5, 10};
static const UiStrId LOW_BATTERY_LABEL_IDS[] = {
    STR_SET_OFF, STR_NONE, STR_NONE, STR_NONE, STR_NONE
};
static const char *const LOW_BATTERY_LABELS[] = {
    NULL, "1%", "3%", "5%", "10%"
};
static const int BRIGHTNESS_PCT[] = {10, 25, 50, 75, 100};
static const char *const BRIGHTNESS_LABELS[] = {
    "10%", "25%", "50%", "75%", "100%"
};
/* perf_mode: 0 = screen-on lock (old default), 1 = touch-only, 2 = off. */
static const int PERF_VALUES[] = {
    POWER_PERF_SCREEN_ON, POWER_PERF_TOUCH, POWER_PERF_OFF
};
static const UiStrId PERF_LABEL_IDS[] = {
    STR_SET_PERF_SCREEN_ON, STR_SET_PERF_TOUCH, STR_SET_PERF_OFF
};
/* ADR-0091 D3: the fixed mix-session output parameters. */
static const int MIX_RATE_VALUES[] = {48000, 96000, 192000};
static const char *const MIX_RATE_LABELS[] = {
    "48 kHz", "96 kHz", "192 kHz"
};
static const int MIX_BITS_VALUES[] = {16, 24, 32};
static const char *const MIX_BITS_LABELS[] = {
    "16 bit", "24 bit", "32 bit"
};

const PowerOptionTable OPTION_TABLES[9] = {
    {STR_SET_OPT_DIM, STR_SET_OPT_DIM_SUB,
     DIM_SECONDS, DIM_LABEL_IDS, NULL, 7},
    {STR_SET_OPT_SCREEN_OFF, STR_NONE,
     OFF_SECONDS, OFF_LABEL_IDS, NULL, 7},
    {STR_SET_OPT_IDLE_SHUTDOWN, STR_NONE,
     SHUTDOWN_SECONDS, SHUTDOWN_LABEL_IDS, NULL, 7},
    {STR_SET_OPT_LOW_BATT, STR_NONE,
     LOW_BATTERY_PCT, LOW_BATTERY_LABEL_IDS, LOW_BATTERY_LABELS, 5},
    {STR_SET_OPT_BRIGHTNESS, STR_NONE,
     BRIGHTNESS_PCT, NULL, BRIGHTNESS_LABELS, 5},
    {STR_SET_OPT_OFF_POWER, STR_SET_OPT_OFF_POWER_SUB,
     OFF_SECONDS, OFF_LABEL_IDS, NULL, 7},
    {STR_SET_OPT_PERF_MODE, STR_NONE,
     PERF_VALUES, PERF_LABEL_IDS, NULL, 3},
    {STR_SET_OPT_MIX_RATE, STR_SET_OPT_MIX_REENTER,
     MIX_RATE_VALUES, NULL, MIX_RATE_LABELS, 3},
    {STR_SET_OPT_MIX_BITS, STR_SET_OPT_MIX_REENTER,
     MIX_BITS_VALUES, NULL, MIX_BITS_LABELS, 3},
};

void load_display(SettingsUI *s) {
    if (!s) return;
    if (s->hooks.get_display) {
        s->hooks.get_display(s->hooks.ctx, &s->display);
    } else {
        display_config_defaults(&s->display);
    }
    display_config_clamp(&s->display);
}

static int apply_display(SettingsUI *s, DisplayConfig next) {
    if (!s) return -1;
    display_config_clamp(&next);
    if (!s->hooks.set_display) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return -1;
    }
    int rc = s->hooks.set_display(s->hooks.ctx, &next);
    if (rc < 0) {
        show_toast(s, TR(STR_SET_TOAST_GPU_SAVE_ERR));
        load_display(s);
        return -1;
    }
    load_display(s);
    return rc;
}

/* Per-scene copy for the hardware-acceleration page.  Index 0 is the master
 * switch; the remaining rows follow DisplayGpuField. */
static const struct {
    UiStrId title_id;
    UiStrId sub_id;
} GPU_ROWS[DISPLAY_GPU_FIELD_COUNT] = {
    { STR_SET_PAGE_GPU, STR_SET_GPU_MASTER_SUB },
    { STR_SET_GPU_HOME, STR_NONE },
    { STR_SET_GPU_LIST, STR_NONE },
    { STR_SET_GPU_QUEUE, STR_NONE },
    { STR_SET_GPU_SETTINGS, STR_NONE },
    { STR_SET_GPU_VIS, STR_SET_GPU_VIS_SUB },
};

/* "开启 · 3/5" or "关闭"; the summary sits on the display page's entry row. */
static void display_gpu_summary(const DisplayConfig *d, char *buf, size_t cap) {
    if (!d || !d->hw_accel) {
        snprintf(buf, cap, "%s", TR(STR_SET_OFF));
        return;
    }
    int on = 0;
    for (int i = 1; i < DISPLAY_GPU_FIELD_COUNT; i++)
        if (display_config_get_field(d, i)) on++;
    snprintf(buf, cap, TR(STR_SET_GPU_SUMMARY_FMT), on, DISPLAY_GPU_FIELD_COUNT - 1);
}

static void gpu_sync_switches(SettingsUI *s) {
    if (!s) return;
    s->pg.display.gpu_updating = 1;
    for (int i = 0; i < DISPLAY_GPU_FIELD_COUNT; i++) {
        lv_obj_t *sw = s->pg.display.gpu_switches[i];
        if (!sw) continue;
        lv_obj_set_state(sw, LV_STATE_CHECKED,
                         display_config_get_field(&s->display, i) ? 1 : 0);
    }
    s->pg.display.gpu_updating = 0;
}

static void gpu_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_current_target_obj(e);
    if (!s || !sw || s->pg.display.gpu_updating) return;
    int field = (int)(intptr_t)lv_obj_get_user_data(sw);
    if (field < 0 || field >= DISPLAY_GPU_FIELD_COUNT) return;
    DisplayConfig next = s->display;
    int on = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0;
    display_config_set_field(&next, field, on);
    /* Pause the GPU scenes *before* the renderer ownership flips: this switch
     * both starts a knob animation (~100 ms) and changes who owns the surface.
     * Without the pause the animation is sampled by the panel's 500 ms
     * snapshot and the user only sees one or two frames (2026-11-26 report). */
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 450.0);
    if (apply_display(s, next) < 0) {
        gpu_sync_switches(s);
        return;
    }
    gpu_sync_switches(s);
    if (field == DISPLAY_GPU_MASTER)
        show_toast(s, TR(on ? STR_SET_TOAST_GPU_ON : STR_SET_TOAST_GPU_OFF));
}

void build_gpu(SettingsUI *s) {
    load_display(s);
    int y = 0;
    SettingsRow r = add_row(s, &y, NULL,
                            TR(GPU_ROWS[0].title_id),
                            GPU_ROWS[0].sub_id != STR_NONE ? TR(GPU_ROWS[0].sub_id) : NULL,
                            NULL, 0, NULL, NULL);
    s->pg.display.gpu_master = settings_make_switch(
        s, &r, s->display.hw_accel ? 1 : 0, gpu_switch_cb);
    lv_obj_set_user_data(s->pg.display.gpu_master, (void *)(intptr_t)0);
    s->pg.display.gpu_switches[0] = s->pg.display.gpu_master;

    y += UI_GROUP_GAP;
    for (int i = 1; i < DISPLAY_GPU_FIELD_COUNT; i++) {
        const char *sub = GPU_ROWS[i].sub_id != STR_NONE ? TR(GPU_ROWS[i].sub_id) : NULL;
        r = add_row(s, &y, NULL, TR(GPU_ROWS[i].title_id),
                    sub, NULL, 0, NULL, NULL);
        lv_obj_t *sw = settings_make_switch(
            s, &r, display_config_get_field(&s->display, i) ? 1 : 0,
            gpu_switch_cb);
        lv_obj_set_user_data(sw, (void *)(intptr_t)i);
        s->pg.display.gpu_switches[i] = sw;
    }
}

void load_power(SettingsUI *s) {
    if (!s) return;
    if (s->hooks.get_power) {
        s->hooks.get_power(s->hooks.ctx, &s->power);
    } else {
        power_config_defaults(&s->power);
    }
    power_config_clamp(&s->power);
}

static int apply_power(SettingsUI *s, PowerConfig next) {
    if (!s) return -1;
    power_config_clamp(&next);
    if (!s->hooks.set_power) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return -1;
    }
    int rc = s->hooks.set_power(s->hooks.ctx, &next);
    if (rc < 0) {
        show_toast(s, TR(STR_SET_TOAST_PWR_SAVE_ERR));
        load_power(s);
        return -1;
    }
    show_toast(s, TR(rc > 0 ? STR_SET_TOAST_SAVED : STR_SET_TOAST_UNCHANGED));
    load_power(s);
    return rc;
}

static const char *option_item_label(const PowerOptionTable *t, int idx) {
    if (t->label_ids && t->label_ids[idx] != STR_NONE)
        return TR(t->label_ids[idx]);
    return (t->labels && t->labels[idx]) ? t->labels[idx] : "";
}

const char *option_label(const PowerOptionTable *t, int value) {
    for (int i = 0; i < t->count; i++) {
        if (t->values[i] == value) return option_item_label(t, i);
    }
    return option_item_label(t, 0);
}

static int option_value(const SettingsUI *s, int kind) {
    switch (kind) {
    case OPT_DIM: return s->power.dim_after_s;
    case OPT_SCREEN_OFF_TIME: return s->power.screen_off_after_s;
    case OPT_IDLE_SHUTDOWN: return s->power.auto_shutdown_s;
    case OPT_LOW_BATTERY: return s->power.low_battery_off_pct;
    case OPT_BRIGHTNESS: return s->power.backlight_pct;
    case OPT_SCREEN_OFF_ON_POWER: return s->power.screen_off_on_power_s;
    case OPT_PERF_MODE: return s->power.perf_mode;
    case OPT_MIX_RATE: return ui_audio_settings_mix_rate();
    case OPT_MIX_BITS: return ui_audio_settings_mix_bits();
    default: return 0;
    }
}

static void apply_option_value(PowerConfig *cfg, int kind, int value) {
    switch (kind) {
    case OPT_DIM: cfg->dim_after_s = value; break;
    case OPT_SCREEN_OFF_TIME: cfg->screen_off_after_s = value; break;
    case OPT_SCREEN_OFF_ON_POWER: cfg->screen_off_on_power_s = value; break;
    case OPT_IDLE_SHUTDOWN: cfg->auto_shutdown_s = value; break;
    case OPT_BRIGHTNESS: cfg->backlight_pct = value; break;
    case OPT_PERF_MODE: cfg->perf_mode = value; break;
    case OPT_LOW_BATTERY:
        cfg->low_battery_off_pct = value;
        if (value <= 0) {
            cfg->low_battery_off_mv = 0;
            cfg->low_battery_warn_pct = 0;
        } else {
            if (cfg->low_battery_off_mv <= 0) cfg->low_battery_off_mv = 3400;
            if (cfg->low_battery_warn_pct <= 0)
                cfg->low_battery_warn_pct = value + 5 > 50 ? 50 : value + 5;
        }
        break;
    default: break;
    }
}

void option_nav_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s || s->depth >= STACK_MAX) return;
    int kind = (int)(intptr_t)lv_obj_get_user_data(row);
    if (kind < 0 || kind > OPT_MIX_BITS) return;
    s->option_kind = kind;
    settings_push_current(s, PAGE_OPTION);
    LOG_I("settings", "option page kind=%d depth=%d\n", kind, s->depth);
    settings_build_page(s);
}

static void option_row_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s) return;
    int value = (int)(intptr_t)lv_obj_get_user_data(row);
    /* ADR-0091 D3: mix output parameters persist to audio.conf, not the
     * power config. */
    if (s->option_kind == OPT_MIX_RATE || s->option_kind == OPT_MIX_BITS) {
        int rc = s->option_kind == OPT_MIX_RATE
                     ? ui_audio_settings_mix_rate_write(value)
                     : ui_audio_settings_mix_bits_write(value);
        if (rc != 0) {
            show_toast(s, TR(STR_SET_TOAST_MIX_OUT_ERR));
            return;
        }
        show_toast(s, TR(s->option_kind == OPT_MIX_RATE ? STR_SET_TOAST_MIX_RATE_OK
                                                        : STR_SET_TOAST_MIX_BITS_OK));
        back_cb(e);
        return;
    }
    PowerConfig next = s->power;
    apply_option_value(&next, s->option_kind, value);
    apply_power(s, next);
    back_cb(e);
}

static void power_playback_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.power.playback_sw || s->pg.power.updating) return;
    int on = lv_obj_has_state(s->pg.power.playback_sw, LV_STATE_CHECKED);
    PowerConfig next = s->power;
    /* The switch means count playing as idle; playback_counts_as_activity is the
     * inverse: 1 keeps the timer paused while music plays. */
    next.playback_counts_as_activity = on ? 0 : 1;
    apply_power(s, next);
    s->pg.power.updating = 1;
    lv_obj_set_state(s->pg.power.playback_sw, LV_STATE_CHECKED,
                     s->power.playback_counts_as_activity ? 0 : 1);
    s->pg.power.updating = 0;
}

/* Suspend is implemented but still experimental until PWR-18.  The entry is
 * available so testers/users can opt in; it is never on by default and the
 * save path goes through power.conf like every other setting. */
static void power_autosuspend_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.power.autosuspend_sw || s->pg.power.updating) return;
    int on = lv_obj_has_state(s->pg.power.autosuspend_sw, LV_STATE_CHECKED);
    PowerConfig next = s->power;
    next.auto_suspend = on ? 1 : 0;
    apply_power(s, next);
    s->pg.power.updating = 1;
    lv_obj_set_state(s->pg.power.autosuspend_sw, LV_STATE_CHECKED,
                     s->power.auto_suspend ? 1 : 0);
    s->pg.power.updating = 0;
    if (on && s->power.auto_suspend)
        show_toast(s, TR(STR_SET_TOAST_SUSPEND_ON));
    else if (!on && !s->power.auto_suspend)
        show_toast(s, TR(STR_SET_TOAST_SUSPEND_OFF));
}

static void handle_hook_sw(SettingsUI *s, lv_obj_t *sw, int *updating,
                           int (*setter)(void *, int),
                           UiStrId err_id, UiStrId on_id, UiStrId off_id) {
    if (!s || !sw || *updating) return;
    int on = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0;
    int rc = setter ? setter(s->hooks.ctx, on) : -1;
    if (rc < 0) {
        *updating = 1;
        lv_obj_set_state(sw, LV_STATE_CHECKED, !on);
        *updating = 0;
        show_toast(s, TR(err_id));
        return;
    }
    if (rc > 0) show_toast(s, TR(on ? on_id : off_id));
}

static void power_battery_pct_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    handle_hook_sw(s, s->pg.power.battery_pct_sw, &s->pg.power.updating,
                   s->hooks.set_battery_pct, STR_SET_TOAST_BATT_PCT_ERR,
                   STR_SET_TOAST_BATT_PCT_ON, STR_SET_TOAST_BATT_PCT_OFF);
}

static void display_switch_apply(SettingsUI *s, int which, int on) {
    if (!s || s->pg.display.updating) return;
    PowerConfig next = s->power;
    if (which == 0) next.vis_high_fps = on ? 1 : 0;
    else next.vis_keep_awake = on ? 1 : 0;
    apply_power(s, next);
    s->pg.display.updating = 1;
    lv_obj_t *sw = which == 0 ? s->pg.display.vis_fps
                              : s->pg.display.vis_awake;
    if (sw) {
        int want = which == 0 ? s->power.vis_high_fps
                              : s->power.vis_keep_awake;
        lv_obj_set_state(sw, LV_STATE_CHECKED, want ? 1 : 0);
    }
    s->pg.display.updating = 0;
}

static void display_vis_fps_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.display.vis_fps) return;
    int on = lv_obj_has_state(s->pg.display.vis_fps, LV_STATE_CHECKED);
    display_switch_apply(s, 0, on);
}

static void display_vis_awake_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.display.vis_awake) return;
    int on = lv_obj_has_state(s->pg.display.vis_awake, LV_STATE_CHECKED);
    display_switch_apply(s, 1, on);
}

#ifndef MUSICOS_WASM
static void display_classic_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.switch_frontend) return;
    if (s->hooks.switch_frontend(s->hooks.ctx, "classic") == 0)
        show_toast(s, TR(STR_SET_TOAST_CLASSIC_SWITCH));
    else
        show_toast(s, TR(STR_SET_TOAST_CLASSIC_ERR));
}
#endif

static void display_theme_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    handle_hook_sw(s, s->pg.display.theme, &s->pg.display.updating,
                   s->hooks.set_theme, STR_SET_TOAST_THEME_ERR,
                   STR_SET_TOAST_THEME_LIGHT, STR_SET_TOAST_THEME_DARK);
}

static void display_font_oem_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    handle_hook_sw(s, s->pg.display.font, &s->pg.display.updating,
                   s->hooks.set_font_oem, STR_SET_TOAST_FONT_ERR,
                   STR_SET_TOAST_FONT_OEM, STR_SET_TOAST_FONT_DEF);
}

static void display_lockscreen_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    handle_hook_sw(s, s->pg.display.lockscreen, &s->pg.display.updating,
                   s->hooks.set_lockscreen, STR_SET_TOAST_LOCK_ERR,
                   STR_SET_TOAST_LOCK_ON, STR_SET_TOAST_LOCK_OFF);
}

static const char *opt_sub(const PowerOptionTable *t) {
    return t->sub_id != STR_NONE ? TR(t->sub_id) : NULL;
}

/* power.conf keeps five brightness levels, so the slider has five stops.  The
 * screen follows while the finger moves; no toast, the screen is the answer. */
#define BRIGHTNESS_STEPS ((int)(sizeof(BRIGHTNESS_PCT) / sizeof(BRIGHTNESS_PCT[0])))

static int brightness_step(int pct) {
    int i = BRIGHTNESS_STEPS - 1;
    while (i > 0 && BRIGHTNESS_PCT[i] > pct) i--;
    return i;
}

static void brightness_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sl = lv_event_get_current_target_obj(e);
    if (!s || !s->hooks.set_power) return;
    /* Whoever drags needs LVGL to draw, as with the switches. */
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 400.0);
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    PowerConfig next = s->power;
    next.backlight_pct = BRIGHTNESS_PCT[lv_slider_get_value(sl)];
    if (next.backlight_pct == s->power.backlight_pct) return;
    if (s->hooks.set_power(s->hooks.ctx, &next) < 0) {
        show_toast(s, TR(STR_SET_TOAST_PWR_SAVE_ERR));
        load_power(s);
    } else {
        s->power = next;
    }
    refresh_display(s);
}

static SettingsRow display_option_row(SettingsUI *s, int *y, int kind, int value) {
    const PowerOptionTable *t = &OPTION_TABLES[kind];
    SettingsRow r = add_row(s, y, NULL, TR(t->title_id), opt_sub(t),
                            option_label(t, value), 1, option_nav_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)kind);
    return r;
}

static lv_obj_t *switch_row(SettingsUI *s, int *y, UiStrId title, UiStrId sub,
                            int on, lv_event_cb_t cb) {
    SettingsRow r = add_row(s, y, NULL, TR(title), sub != STR_NONE ? TR(sub) : NULL,
                            NULL, 0, NULL, NULL);
    return settings_make_switch(s, &r, on ? 1 : 0, cb);
}

void build_display(SettingsUI *s) {
    load_power(s);
    load_display(s);
    SettingsDisplayRefs *g = &s->pg.display;

    int y = 0;
    g->brightness = ui_slider_row(
        s->host, y, s->fonts, TR(STR_SET_OPT_BRIGHTNESS),
        option_label(&OPTION_TABLES[OPT_BRIGHTNESS], s->power.backlight_pct), 0,
        0, BRIGHTNESS_STEPS - 1, brightness_step(s->power.backlight_pct),
        &g->bright_slider);
    lv_obj_add_event_cb(g->bright_slider, brightness_cb, LV_EVENT_PRESSED, s);
    lv_obj_add_event_cb(g->bright_slider, brightness_cb, LV_EVENT_VALUE_CHANGED, s);
    y += g->brightness.h;

    y = add_section(s, y, TR(STR_SET_SEC_IDLE));
    g->dim = display_option_row(s, &y, OPT_DIM, s->power.dim_after_s);
    g->off = display_option_row(s, &y, OPT_SCREEN_OFF_TIME, s->power.screen_off_after_s);
    g->off_power = display_option_row(s, &y, OPT_SCREEN_OFF_ON_POWER,
                                      s->power.screen_off_on_power_s);
    g->vis_awake = switch_row(s, &y, STR_SET_DISP_VIS_AWAKE, STR_NONE,
                              s->power.vis_keep_awake, display_vis_awake_cb);
    g->lockscreen = switch_row(
        s, &y, STR_SET_DISP_LOCKSCREEN, STR_NONE,
        s->hooks.get_lockscreen ? s->hooks.get_lockscreen(s->hooks.ctx) : 1,
        display_lockscreen_cb);

    y = add_section(s, y, TR(STR_SET_SEC_APPEARANCE));
#ifndef MUSICOS_WASM
    /* The web demo has no process to re-exec and its MEMFS is gone on
     * reload, so the toggle would only lie about persisting. */
    y = accent_add_row(s, y);
    g->theme = switch_row(s, &y, STR_SET_DISP_LIGHT_THEME, STR_SET_DISP_RESTART_SUB,
                          s->hooks.get_theme ? s->hooks.get_theme(s->hooks.ctx)
                                             : ui_theme_mode() == UI_THEME_LIGHT,
                          display_theme_cb);
    /* ADR-0089: prepend the stock Walkman faces (SST UI + DFHei + SSTJpPro)
     * to the font chain.  The faces are created once with the labels, so the
     * switch restarts the player like the theme one does. */
    g->font = switch_row(s, &y, STR_SET_DISP_OEM_FONT, STR_SET_DISP_RESTART_SUB,
                         s->hooks.get_font_oem ? s->hooks.get_font_oem(s->hooks.ctx) : 0,
                         display_font_oem_cb);
#endif
    y = home_tiles_add_row(s, y);
#ifndef MUSICOS_WASM
    if (s->hooks.switch_frontend &&
        access("/usr/bin/musicos-ui-classic", X_OK) == 0) {
        add_row(s, &y, NULL, TR(STR_SET_DISP_CLASSIC),
                TR(STR_SET_DISP_CLASSIC_SUB), TR(STR_SET_DISP_SWITCH), 1,
                display_classic_cb, s);
    }
#endif

    y = add_section(s, y, TR(STR_SET_SEC_GRAPHICS));
    g->vis_fps = switch_row(s, &y, STR_SET_DISP_VIS_FPS, STR_SET_DISP_VIS_FPS_SUB,
                            s->power.vis_high_fps, display_vis_fps_cb);
    char gpu_value[32];
    display_gpu_summary(&s->display, gpu_value, sizeof(gpu_value));
    g->gpu = add_row(s, &y, NULL, TR(STR_SET_PAGE_GPU), NULL, gpu_value, 1,
                     nav_row_cb, s);
    lv_obj_set_user_data(g->gpu.row, (void *)(intptr_t)PAGE_GPU);
}

void build_power(SettingsUI *s) {
    load_power(s);
    const PowerOptionTable *idle = &OPTION_TABLES[OPT_IDLE_SHUTDOWN];

    int y = 0;
    y = add_section(s, y, TR(STR_SET_SEC_POWER_OFF));
    s->pg.power.idle = add_row(s, &y, NULL, TR(STR_SET_OPT_IDLE_SHUTDOWN),
                            opt_sub(idle),
                            option_label(idle, s->power.auto_shutdown_s),
                            1, option_nav_cb, s);
    lv_obj_set_user_data(s->pg.power.idle.row, (void *)(intptr_t)OPT_IDLE_SHUTDOWN);

    const PowerOptionTable *low = &OPTION_TABLES[OPT_LOW_BATTERY];
    s->pg.power.low_battery = add_row(s, &y, NULL, TR(STR_SET_OPT_LOW_BATT),
                                   opt_sub(low),
                                   option_label(low, s->power.low_battery_off_pct),
                                   1, option_nav_cb, s);
    lv_obj_set_user_data(s->pg.power.low_battery.row, (void *)(intptr_t)OPT_LOW_BATTERY);

    SettingsRow r = add_row(s, &y, NULL, TR(STR_SET_PWR_COUNT_PLAYING),
                            TR(STR_SET_PWR_COUNT_PLAYING_SUB), NULL, 0,
                            NULL, NULL);
    s->pg.power.playback_sw = settings_make_switch(
        s, &r, s->power.playback_counts_as_activity ? 0 : 1,
        power_playback_switch_cb);

    r = add_row(s, &y, NULL, TR(STR_SET_PWR_AUTO_SUSPEND),
                TR(STR_SET_PWR_AUTO_SUSPEND_SUB), NULL, 0, NULL, NULL);
    s->pg.power.autosuspend_sw = settings_make_switch(
        s, &r, s->power.auto_suspend ? 1 : 0, power_autosuspend_switch_cb);

    y = add_section(s, y, TR(STR_SET_SEC_BATTERY));
    int pct_on = s->hooks.get_battery_pct ? s->hooks.get_battery_pct(s->hooks.ctx) : 1;
    r = add_row(s, &y, NULL, TR(STR_SET_PWR_BATT_PCT),
                NULL, NULL, 0, NULL, NULL);
    s->pg.power.battery_pct_sw = settings_make_switch(
        s, &r, pct_on ? 1 : 0, power_battery_pct_switch_cb);
}

void build_option(SettingsUI *s) {
    load_power(s);
    int kind = s->option_kind;
    if (kind < 0 || kind > OPT_MIX_BITS) kind = OPT_DIM;
    const PowerOptionTable *t = &OPTION_TABLES[kind];
    int current = option_value(s, kind);

    int y = 0;
    for (int i = 0; i < t->count; i++) {
        /* 关闭屏幕时间 must be >= 变暗时间; hide the impossible choices rather
         * than silently clamping the user's pick. */
        if ((kind == OPT_SCREEN_OFF_TIME || kind == OPT_SCREEN_OFF_ON_POWER) &&
            t->values[i] != 0 && t->values[i] < s->power.dim_after_s)
            continue;
        SettingsRow r = add_row(s, &y, NULL, option_item_label(t, i), NULL, NULL, 0,
                                option_row_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)t->values[i]);
        if (t->values[i] == current) ui_row_mark(&r);
    }
}

static void sync_disp_sw(SettingsUI *s, lv_obj_t *sw, int want) {
    if (!sw || s->pg.display.updating) return;
    int on = want ? 1 : 0;
    if (lv_obj_has_state(sw, LV_STATE_CHECKED) == on) return;
    s->pg.display.updating = 1;
    lv_obj_set_state(sw, LV_STATE_CHECKED, on);
    s->pg.display.updating = 0;
}

void refresh_display(SettingsUI *s) {
    if (s->pg.display.brightness.value)
        lv_label_set_text(s->pg.display.brightness.value,
                          option_label(&OPTION_TABLES[OPT_BRIGHTNESS],
                                       s->power.backlight_pct));
    if (s->pg.display.bright_slider && !lv_slider_is_dragged(s->pg.display.bright_slider))
        lv_slider_set_value(s->pg.display.bright_slider,
                            brightness_step(s->power.backlight_pct), LV_ANIM_OFF);
    if (s->pg.display.dim.value)
        lv_label_set_text(s->pg.display.dim.value,
                          option_label(&OPTION_TABLES[OPT_DIM],
                                       s->power.dim_after_s));
    if (s->pg.display.off.value)
        lv_label_set_text(s->pg.display.off.value,
                          option_label(&OPTION_TABLES[OPT_SCREEN_OFF_TIME],
                                       s->power.screen_off_after_s));
    if (s->pg.display.off_power.value)
        lv_label_set_text(s->pg.display.off_power.value,
                          option_label(&OPTION_TABLES[OPT_SCREEN_OFF_ON_POWER],
                                       s->power.screen_off_on_power_s));
    if (s->pg.display.gpu.value) {
        char buf[32];
        display_gpu_summary(&s->display, buf, sizeof(buf));
        lv_label_set_text(s->pg.display.gpu.value, buf);
    }
    sync_disp_sw(s, s->pg.display.vis_fps, s->power.vis_high_fps);
    sync_disp_sw(s, s->pg.display.vis_awake, s->power.vis_keep_awake);
    if (s->hooks.get_lockscreen)
        sync_disp_sw(s, s->pg.display.lockscreen,
                     s->hooks.get_lockscreen(s->hooks.ctx));
    if (s->hooks.get_font_oem)
        sync_disp_sw(s, s->pg.display.font,
                     s->hooks.get_font_oem(s->hooks.ctx));
}

static void sync_power_sw(SettingsUI *s, lv_obj_t *sw, int want) {
    if (!sw || s->pg.power.updating) return;
    int on = want ? 1 : 0;
    if (lv_obj_has_state(sw, LV_STATE_CHECKED) == on) return;
    s->pg.power.updating = 1;
    lv_obj_set_state(sw, LV_STATE_CHECKED, on);
    s->pg.power.updating = 0;
}

void refresh_power(SettingsUI *s) {
    if (s->pg.power.idle.value)
        lv_label_set_text(s->pg.power.idle.value,
                          option_label(&OPTION_TABLES[OPT_IDLE_SHUTDOWN],
                                       s->power.auto_shutdown_s));
    if (s->pg.power.low_battery.value)
        lv_label_set_text(s->pg.power.low_battery.value,
                          option_label(&OPTION_TABLES[OPT_LOW_BATTERY],
                                       s->power.low_battery_off_pct));
    sync_power_sw(s, s->pg.power.playback_sw, !s->power.playback_counts_as_activity);
    sync_power_sw(s, s->pg.power.autosuspend_sw, s->power.auto_suspend);
    if (s->hooks.get_battery_pct)
        sync_power_sw(s, s->pg.power.battery_pct_sw,
                      s->hooks.get_battery_pct(s->hooks.ctx));
}

/* ------------------------------------------------------------------ */
/* playback session                                                    */
/* ------------------------------------------------------------------ */

static void playback_persist_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    handle_hook_sw(s, s->pg.power.persist_sw, &s->pg.power.persist_updating,
                   s->hooks.set_persist_playback, STR_SET_TOAST_PERSIST_ERR,
                   STR_SET_TOAST_PERSIST_ON, STR_SET_TOAST_PERSIST_OFF);
}

void build_playback(SettingsUI *s) {
    int y = 0;
    SettingsRow r = add_row(s, &y, NULL, TR(STR_SET_PLAY_PERSIST),
                            TR(STR_SET_PLAY_PERSIST_SUB), NULL, 0,
                            NULL, NULL);
    int on = s->hooks.get_persist_playback &&
             s->hooks.get_persist_playback(s->hooks.ctx);
    s->pg.power.persist_sw = settings_make_switch(s, &r, on,
                                             playback_persist_switch_cb);
}

void refresh_playback(SettingsUI *s) {
    if (s->pg.power.persist_sw && !s->pg.power.persist_updating &&
        s->hooks.get_persist_playback) {
        int want = s->hooks.get_persist_playback(s->hooks.ctx) != 0;
        if (lv_obj_has_state(s->pg.power.persist_sw, LV_STATE_CHECKED) != want) {
            s->pg.power.persist_updating = 1;
            lv_obj_set_state(s->pg.power.persist_sw, LV_STATE_CHECKED, want);
            s->pg.power.persist_updating = 0;
        }
    }
}
