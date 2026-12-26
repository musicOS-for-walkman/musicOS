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
static const char *const DIM_LABELS[] = {
    "关闭", "10 秒", "15 秒", "30 秒", "1 分钟", "2 分钟", "5 分钟"
};
static const int OFF_SECONDS[] = {0, 15, 30, 60, 120, 300, 600};
static const char *const OFF_LABELS[] = {
    "关闭", "15 秒", "30 秒", "1 分钟", "2 分钟", "5 分钟", "10 分钟"
};
static const int SHUTDOWN_SECONDS[] = {0, 3600, 7200, 14400, 28800, 43200, 86400};
static const char *const SHUTDOWN_LABELS[] = {
    "关闭", "1 小时", "2 小时", "4 小时", "8 小时", "12 小时", "24 小时"
};
static const int LOW_BATTERY_PCT[] = {0, 1, 3, 5, 10};
static const char *const LOW_BATTERY_LABELS[] = {
    "关闭", "1%", "3%", "5%", "10%"
};
static const int BRIGHTNESS_PCT[] = {10, 25, 50, 75, 100};
static const char *const BRIGHTNESS_LABELS[] = {
    "10%", "25%", "50%", "75%", "100%"
};
/* perf_mode: 0 = screen-on lock (old default), 1 = touch-only, 2 = off. */
static const int PERF_VALUES[] = {
    POWER_PERF_SCREEN_ON, POWER_PERF_TOUCH, POWER_PERF_OFF
};
static const char *const PERF_LABELS[] = {
    "亮屏锁频", "触摸锁频", "不开启"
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
    {"变暗时间", "降为 25% 亮度", "屏幕",
     DIM_SECONDS, DIM_LABELS, 7},
    {"关闭屏幕时间", NULL, "屏幕",
     OFF_SECONDS, OFF_LABELS, 7},
    {"空闲关机", NULL, "空闲关机",
     SHUTDOWN_SECONDS, SHUTDOWN_LABELS, 7},
    {"低电量关机", NULL,
     "低电量保护", LOW_BATTERY_PCT, LOW_BATTERY_LABELS, 5},
    {"亮度", NULL, "屏幕",
     BRIGHTNESS_PCT, BRIGHTNESS_LABELS, 5},
    {"接电源时关闭屏幕", "外接电源时生效", "屏幕",
     OFF_SECONDS, OFF_LABELS, 7},
    {"高性能模式", NULL, "性能",
     PERF_VALUES, PERF_LABELS, 3},
    {"混音输出采样率", "重进混音生效", "混音",
     MIX_RATE_VALUES, MIX_RATE_LABELS, 3},
    {"混音输出位深", "重进混音生效", "混音",
     MIX_BITS_VALUES, MIX_BITS_LABELS, 3},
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
        show_toast(s, "当前不可用");
        return -1;
    }
    int rc = s->hooks.set_display(s->hooks.ctx, &next);
    if (rc < 0) {
        show_toast(s, "无法保存硬件加速设置");
        load_display(s);
        return -1;
    }
    load_display(s);
    return rc;
}

/* Per-scene copy for the hardware-acceleration page.  Index 0 is the master
 * switch; the remaining rows follow DisplayGpuField. */
static const struct {
    const char *icon;
    const char *title;
    const char *sub;
} GPU_ROWS[DISPLAY_GPU_FIELD_COUNT] = {
    { LV_SYMBOL_VIDEO, "硬件加速", "关闭后使用软件渲染" },
    { LV_SYMBOL_HOME, "主页", NULL },
    { LV_SYMBOL_LIST, "列表浏览", NULL },
    { LV_SYMBOL_PLAY, "播放队列", NULL },
    { LV_SYMBOL_SETTINGS, "设置页", NULL },
    { LV_SYMBOL_VIDEO, "可视化频谱", "仅频谱" },
};

/* "开启 · 3/5" or "关闭"; the summary sits on the display page's entry row. */
static void display_gpu_summary(const DisplayConfig *d, char *buf, size_t cap) {
    if (!d || !d->hw_accel) {
        snprintf(buf, cap, "%s", "关闭");
        return;
    }
    int on = 0;
    for (int i = 1; i < DISPLAY_GPU_FIELD_COUNT; i++)
        if (display_config_get_field(d, i)) on++;
    snprintf(buf, cap, "开启 · %d/%d", on, DISPLAY_GPU_FIELD_COUNT - 1);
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
        show_toast(s, on ? "硬件加速已开启" : "硬件加速已关闭");
}

void build_gpu(SettingsUI *s) {
    load_display(s);
    int y = 12;
    y = add_section(s, y, "总开关");
    SettingsRow r = add_row(s, y, 116, GPU_ROWS[0].icon, GPU_ROWS[0].title,
                            GPU_ROWS[0].sub, NULL, 0, NULL, NULL);
    ui_label_dot(r.title, 280, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(r.sub, 300, 28, LV_TEXT_ALIGN_LEFT);
    s->pg.display.gpu_master = settings_make_switch(
        s, &r, s->display.hw_accel ? 1 : 0, gpu_switch_cb);
    lv_obj_set_user_data(s->pg.display.gpu_master, (void *)(intptr_t)0);
    s->pg.display.gpu_switches[0] = s->pg.display.gpu_master;
    y += 116;

    for (int i = 1; i < DISPLAY_GPU_FIELD_COUNT; i++) {
        int rh = GPU_ROWS[i].sub ? 96 : 84;
        r = add_row(s, y, rh, GPU_ROWS[i].icon, GPU_ROWS[i].title,
                    GPU_ROWS[i].sub, NULL, 0, NULL, NULL);
        ui_label_dot(r.title, 280, 34, LV_TEXT_ALIGN_LEFT);
        if (r.sub) ui_label_dot(r.sub, 300, 28, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *sw = settings_make_switch(
            s, &r, display_config_get_field(&s->display, i) ? 1 : 0,
            gpu_switch_cb);
        lv_obj_set_user_data(sw, (void *)(intptr_t)i);
        s->pg.display.gpu_switches[i] = sw;
        y += rh;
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
        show_toast(s, "当前不可用");
        return -1;
    }
    int rc = s->hooks.set_power(s->hooks.ctx, &next);
    if (rc < 0) {
        show_toast(s, "无法保存电源设置");
        load_power(s);
        return -1;
    }
    show_toast(s, rc > 0 ? "已保存" : "设置未变化");
    load_power(s);
    return rc;
}

const char *option_label(const PowerOptionTable *t, int value) {
    for (int i = 0; i < t->count; i++) {
        if (t->values[i] == value) return t->labels[i];
    }
    return t->labels[0];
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
            show_toast(s, "无法保存混音输出设置");
            return;
        }
        show_toast(s, s->option_kind == OPT_MIX_RATE ? "混音采样率已更新"
                                                     : "混音位深已更新");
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
    /* The switch means "播放时也计时"; playback_counts_as_activity is the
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
        show_toast(s, "已开启自动休眠");
    else if (!on && !s->power.auto_suspend)
        show_toast(s, "已关闭自动休眠");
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
        show_toast(s, "正在切换到 Classic 界面...");
    else
        show_toast(s, "切换前端失败");
}
#endif

static void display_theme_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.display.theme || s->pg.display.updating) return;
    int on = lv_obj_has_state(s->pg.display.theme, LV_STATE_CHECKED);
    int rc = s->hooks.set_theme ? s->hooks.set_theme(s->hooks.ctx, on) : -1;
    if (rc < 0) {
        s->pg.display.updating = 1;
        lv_obj_set_state(s->pg.display.theme, LV_STATE_CHECKED, on ? 0 : 1);
        s->pg.display.updating = 0;
        show_toast(s, "无法保存主题设置");
        return;
    }
    if (rc == 0) return;
    show_toast(s, on ? "已切换浅色主题，正在重新启动"
                     : "已切换深色主题，正在重新启动");
}

static void display_font_oem_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.display.font || s->pg.display.updating) return;
    int on = lv_obj_has_state(s->pg.display.font, LV_STATE_CHECKED);
    int rc = s->hooks.set_font_oem ? s->hooks.set_font_oem(s->hooks.ctx, on)
                                   : -1;
    if (rc < 0) {
        s->pg.display.updating = 1;
        lv_obj_set_state(s->pg.display.font, LV_STATE_CHECKED, on ? 0 : 1);
        s->pg.display.updating = 0;
        show_toast(s, "无法保存字体设置");
        return;
    }
    if (rc == 0) return;
    show_toast(s, on ? "已优先使用原厂字体，正在重新启动"
                     : "已恢复默认字体，正在重新启动");
}

void build_display(SettingsUI *s) {
    load_power(s);
    load_display(s);
    const PowerOptionTable *bright = &OPTION_TABLES[OPT_BRIGHTNESS];
    const PowerOptionTable *dim = &OPTION_TABLES[OPT_DIM];
    const PowerOptionTable *off = &OPTION_TABLES[OPT_SCREEN_OFF_TIME];

    int y = 12;
    y = add_section(s, y, "屏幕");
    s->pg.display.brightness = add_row(
        s, y, 84, LV_SYMBOL_EYE_OPEN, "亮度", bright->sub,
        option_label(bright, s->power.backlight_pct), 1, option_nav_cb, s);
    lv_obj_set_user_data(s->pg.display.brightness.row,
                         (void *)(intptr_t)OPT_BRIGHTNESS);
    y += 84;

    s->pg.display.dim = add_row(s, y, 100, LV_SYMBOL_EYE_OPEN, "变暗时间",
                             dim->sub, option_label(dim, s->power.dim_after_s),
                             1, option_nav_cb, s);
    lv_obj_set_user_data(s->pg.display.dim.row, (void *)(intptr_t)OPT_DIM);
    y += 100;

    s->pg.display.off = add_row(s, y, 84, LV_SYMBOL_EYE_CLOSE, "关闭屏幕时间",
                             off->sub, option_label(off, s->power.screen_off_after_s),
                             1, option_nav_cb, s);
    lv_obj_set_user_data(s->pg.display.off.row, (void *)(intptr_t)OPT_SCREEN_OFF_TIME);
    y += 84;

    const PowerOptionTable *off_power = &OPTION_TABLES[OPT_SCREEN_OFF_ON_POWER];
    s->pg.display.off_power = add_row(
        s, y, 100, LV_SYMBOL_POWER, "接电源时关闭屏幕",
        off_power->sub,
        option_label(off_power, s->power.screen_off_on_power_s),
        1, option_nav_cb, s);
    lv_obj_set_user_data(s->pg.display.off_power.row,
                         (void *)(intptr_t)OPT_SCREEN_OFF_ON_POWER);
    y += 100;

#ifndef MUSICOS_WASM
    /* The web demo has no process to re-exec and its MEMFS is gone on
     * reload, so the toggle would only lie about persisting. */
    y = add_section(s, y + 12, "外观");
    int theme_light = s->hooks.get_theme
                          ? s->hooks.get_theme(s->hooks.ctx)
                          : (ui_theme_mode() == UI_THEME_LIGHT);
    SettingsRow theme = add_row(s, y, 104, LV_SYMBOL_IMAGE, "浅色主题",
                                "切换后重启",
                                NULL, 0, NULL, NULL);
    ui_label_dot(theme.title, 280, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(theme.sub, 300, 28, LV_TEXT_ALIGN_LEFT);
    s->pg.display.theme = settings_make_switch(
        s, &theme, theme_light ? 1 : 0, display_theme_cb);
    y += 104;

    /* ADR-0089: prepend the stock Walkman faces (SST UI + DFHei + SSTJpPro)
     * to the font chain.  The faces are created once with the labels, so the
     * switch restarts the player like the theme one does. */
    int font_oem = s->hooks.get_font_oem ? s->hooks.get_font_oem(s->hooks.ctx) : 0;
    SettingsRow font = add_row(s, y, 104, LV_SYMBOL_LIST, "原厂字体",
                               "切换后重启", NULL, 0, NULL, NULL);
    ui_label_dot(font.title, 280, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(font.sub, 300, 28, LV_TEXT_ALIGN_LEFT);
    s->pg.display.font = settings_make_switch(
        s, &font, font_oem ? 1 : 0, display_font_oem_cb);
    y += 104;

    if (s->hooks.switch_frontend &&
        access("/usr/bin/musicos-ui-classic", X_OK) == 0) {
        add_row(s, y, 104, LV_SYMBOL_AUDIO, "Classic 经典界面",
                "不断音热切换", "切换", 1, display_classic_cb, s);
        y += 104;
    }
#endif

    y = add_section(s, y + 12, "图形");
    char gpu_value[32];
    display_gpu_summary(&s->display, gpu_value, sizeof(gpu_value));
    s->pg.display.gpu = add_row(s, y, 84, LV_SYMBOL_VIDEO, "硬件加速",
                            NULL, gpu_value, 1,
                            nav_row_cb, s);
    lv_obj_set_user_data(s->pg.display.gpu.row, (void *)(intptr_t)PAGE_GPU);
    y += 84;

    y = add_section(s, y + 12, "可视化");
    SettingsRow r = add_row(s, y, 104, LV_SYMBOL_VIDEO, "高性能可视化",
                            "不限 30 fps", NULL, 0, NULL, NULL);
    ui_label_dot(r.title, 280, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(r.sub, 300, 28, LV_TEXT_ALIGN_LEFT);
    s->pg.display.vis_fps = settings_make_switch(
        s, &r, s->power.vis_high_fps ? 1 : 0, display_vis_fps_cb);
    y += 104;

    r = add_row(s, y, 84, LV_SYMBOL_EYE_OPEN, "可视化时保持亮屏",
                NULL, NULL, 0, NULL, NULL);
    ui_label_dot(r.title, 280, 34, LV_TEXT_ALIGN_LEFT);
    s->pg.display.vis_awake = settings_make_switch(
        s, &r, s->power.vis_keep_awake ? 1 : 0, display_vis_awake_cb);
}

void build_power(SettingsUI *s) {
    load_power(s);
    const PowerOptionTable *idle = &OPTION_TABLES[OPT_IDLE_SHUTDOWN];

    int y = 12;
    y = add_section(s, y, "关机与低电量");
    s->pg.power.idle = add_row(s, y, 84, LV_SYMBOL_POWER, "空闲关机",
                            idle->sub,
                            option_label(idle, s->power.auto_shutdown_s),
                            1, option_nav_cb, s);
    lv_obj_set_user_data(s->pg.power.idle.row, (void *)(intptr_t)OPT_IDLE_SHUTDOWN);
    y += 84;

    const PowerOptionTable *low = &OPTION_TABLES[OPT_LOW_BATTERY];
    s->pg.power.low_battery = add_row(s, y, 84, LV_SYMBOL_WARNING, "低电量关机",
                                   low->sub,
                                   option_label(low, s->power.low_battery_off_pct),
                                   1, option_nav_cb, s);
    lv_obj_set_user_data(s->pg.power.low_battery.row, (void *)(intptr_t)OPT_LOW_BATTERY);
    y += 84;

    SettingsRow r = add_row(s, y, 104, LV_SYMBOL_PLAY, "播放时也计时",
                            "播放中仍计为空闲", NULL, 0,
                            NULL, NULL);
    ui_label_dot(r.title, 280, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(r.sub, 280, 28, LV_TEXT_ALIGN_LEFT);
    s->pg.power.playback_sw = settings_make_switch(
        s, &r, s->power.playback_counts_as_activity ? 0 : 1,
        power_playback_switch_cb);
    y += 104;

    r = add_row(s, y, 104, LV_SYMBOL_PAUSE, "暂停后自动休眠",
                "实验 · 熄屏 10 秒后休眠", NULL, 0, NULL, NULL);
    ui_label_dot(r.title, 260, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(r.sub, 280, 28, LV_TEXT_ALIGN_LEFT);
    s->pg.power.autosuspend_sw = settings_make_switch(
        s, &r, s->power.auto_suspend ? 1 : 0, power_autosuspend_switch_cb);

}

void build_option(SettingsUI *s) {
    load_power(s);
    int kind = s->option_kind;
    if (kind < 0 || kind > OPT_MIX_BITS) kind = OPT_DIM;
    const PowerOptionTable *t = &OPTION_TABLES[kind];
    int current = option_value(s, kind);

    int y = 12;
    y = add_section(s, y, t->section);
    for (int i = 0; i < t->count; i++) {
        /* 关闭屏幕时间 must be >= 变暗时间; hide the impossible choices rather
         * than silently clamping the user's pick. */
        if ((kind == OPT_SCREEN_OFF_TIME || kind == OPT_SCREEN_OFF_ON_POWER) &&
            t->values[i] != 0 && t->values[i] < s->power.dim_after_s)
            continue;
        SettingsRow r = add_row(s, y, 88, NULL, t->labels[i], NULL, NULL, 0,
                                option_row_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)t->values[i]);
        ui_label_dot(r.title, 360, 34, LV_TEXT_ALIGN_LEFT);
        if (t->values[i] == current)
            ui_label_new(r.row, LV_SYMBOL_OK, s->fonts->icon_lg, C_ACCENT, 424, 28);
        y += 88;
    }
}

void refresh_display(SettingsUI *s) {
    if (s->pg.display.brightness.value)
        lv_label_set_text(s->pg.display.brightness.value,
                          option_label(&OPTION_TABLES[OPT_BRIGHTNESS],
                                       s->power.backlight_pct));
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
    if (s->pg.display.vis_fps && !s->pg.display.updating) {
        int want = s->power.vis_high_fps ? 1 : 0;
        if (lv_obj_has_state(s->pg.display.vis_fps, LV_STATE_CHECKED) != want) {
            s->pg.display.updating = 1;
            lv_obj_set_state(s->pg.display.vis_fps, LV_STATE_CHECKED, want);
            s->pg.display.updating = 0;
        }
    }
    if (s->pg.display.vis_awake && !s->pg.display.updating) {
        int want = s->power.vis_keep_awake ? 1 : 0;
        if (lv_obj_has_state(s->pg.display.vis_awake, LV_STATE_CHECKED) != want) {
            s->pg.display.updating = 1;
            lv_obj_set_state(s->pg.display.vis_awake, LV_STATE_CHECKED, want);
            s->pg.display.updating = 0;
        }
    }
    if (s->pg.display.font && !s->pg.display.updating) {
        int want = s->hooks.get_font_oem ? s->hooks.get_font_oem(s->hooks.ctx) : 0;
        int on = want ? 1 : 0;
        if (lv_obj_has_state(s->pg.display.font, LV_STATE_CHECKED) != on) {
            s->pg.display.updating = 1;
            lv_obj_set_state(s->pg.display.font, LV_STATE_CHECKED, on);
            s->pg.display.updating = 0;
        }
    }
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
    if (s->pg.power.playback_sw && !s->pg.power.updating) {
        int want = s->power.playback_counts_as_activity ? 0 : 1;
        if (lv_obj_has_state(s->pg.power.playback_sw, LV_STATE_CHECKED) != want) {
            s->pg.power.updating = 1;
            lv_obj_set_state(s->pg.power.playback_sw, LV_STATE_CHECKED, want);
            s->pg.power.updating = 0;
        }
    }
    if (s->pg.power.autosuspend_sw) {
        int want = s->power.auto_suspend ? 1 : 0;
        if (lv_obj_has_state(s->pg.power.autosuspend_sw, LV_STATE_CHECKED) != want) {
            s->pg.power.updating = 1;
            lv_obj_set_state(s->pg.power.autosuspend_sw, LV_STATE_CHECKED, want);
            s->pg.power.updating = 0;
        }
    }
}

/* ------------------------------------------------------------------ */
/* playback session                                                    */
/* ------------------------------------------------------------------ */

static void playback_persist_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.power.persist_sw || s->pg.power.persist_updating) return;
    int on = lv_obj_has_state(s->pg.power.persist_sw, LV_STATE_CHECKED);
    if (!s->hooks.set_persist_playback) {
        show_toast(s, "当前不可用");
        s->pg.power.persist_updating = 1;
        lv_obj_set_state(s->pg.power.persist_sw, LV_STATE_CHECKED, !on);
        s->pg.power.persist_updating = 0;
        return;
    }
    int rc = s->hooks.set_persist_playback(s->hooks.ctx, on);
    if (rc < 0) {
        show_toast(s, "无法保存播放状态设置");
        s->pg.power.persist_updating = 1;
        lv_obj_set_state(s->pg.power.persist_sw, LV_STATE_CHECKED, !on);
        s->pg.power.persist_updating = 0;
        return;
    }
    show_toast(s, on ? "已开启播放状态持久化" : "已关闭播放状态持久化");
}

void build_playback(SettingsUI *s) {
    int y = 12;
    y = add_section(s, y, "启动与恢复");
    SettingsRow r = add_row(s, y, 116, LV_SYMBOL_PLAY, "持久化播放状态",
                            "开机恢复上次曲目、进度与模式", NULL, 0,
                            NULL, NULL);
    ui_label_dot(r.title, 280, 34, LV_TEXT_ALIGN_LEFT);
    ui_label_dot(r.sub, 300, 28, LV_TEXT_ALIGN_LEFT);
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
