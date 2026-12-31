#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/ui/assets/airplay_icon.h"
#include "shared/log.h"
#include "frontends/lvgl/settings/touch_test.h"
#include "frontends/lvgl/app/display_lvgl.h"
#include "frontends/lvgl/ui/gpu_panel.h"
#include "frontends/lvgl/ui/gpu_scene.h"
#include "frontends/lvgl/ui/ui_transition.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void clear_page_refs(SettingsUI *s) {
    /* Overlay children are not under s->host, so lv_obj_clean(s->host) does
     * not remove them; delete the named ones before the union is zeroed. */
    if (s->usb_dac_modal) { lv_obj_delete(s->usb_dac_modal); s->usb_dac_modal = NULL; }
    wifi_close_modals(s);
    airplay_close_modals(s);
    web_close_modals(s);
    opt_reset_close_modal(s);
    dsp_uninstall_close_modal(s);
    if (s->ums_modal) { lv_obj_delete(s->ums_modal); s->ums_modal = NULL; }
    if (s->bt_modal) { lv_obj_delete(s->bt_modal); s->bt_modal = NULL; }
    if (s->bt_sheet) { lv_obj_delete(s->bt_sheet); s->bt_sheet = NULL; }
    if (s->touch60_modal) { lv_obj_delete(s->touch60_modal); s->touch60_modal = NULL; }
    if (s->volume_step_numpad) ui_numpad_close(s->volume_step_numpad);
    if (s->touch_test) { touch_test_destroy(s->touch_test); s->touch_test = NULL; }
    cal_page_reset(s);
#ifdef MUSICOS_HOST
    if (s->bt_timer) { lv_timer_delete(s->bt_timer); s->bt_timer = NULL; }
#endif
    s->ignored_count = 0;
    memset(s->ignored_paths, 0, sizeof(s->ignored_paths));
    s->version_taps = 0;
    s->version_last_ms = 0;
    memset(&s->pg, 0, sizeof(s->pg));
}

void show_toast(SettingsUI *s, const char *text) {
    if (s && s->hooks.on_toast) s->hooks.on_toast(s->hooks.ctx, text);
}

/* Tapping a switch starts a ~100 ms LVGL knob animation.  While a GPU scene
 * owns the screen LVGL does not rasterise, so hand it back for a moment; the
 * scene restarts on its own (2026-11-26 GPU toggle report). */
static void switch_anim_pause_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (s && s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 300.0);
}

lv_obj_t *settings_make_switch(SettingsUI *s, SettingsRow *r, int checked,
                               lv_event_cb_t cb) {
    if (!r || !r->row) return NULL;
    lv_obj_t *sw = lv_switch_create(r->row);
    lv_obj_set_pos(sw, 384, 26);
    lv_obj_set_size(sw, 66, 34);
    lv_obj_set_style_bg_color(sw, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, C_ACCENT, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, C_TEXT, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_KNOB);
    ui_mark_interactive(sw);
    lv_obj_set_state(sw, LV_STATE_CHECKED, checked);
    /* CLICKED fires before LVGL toggles the state, i.e. before the knob starts
     * moving. */
    lv_obj_add_event_cb(sw, switch_anim_pause_cb, LV_EVENT_CLICKED, s);
    if (cb) lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, s);
    return sw;
}

/* rows / sections                                                     */
/* ------------------------------------------------------------------ */

int add_section(SettingsUI *s, int y, const char *text) {
    lv_obj_t *l = ui_label_new(s->host, text, s->fonts->text_sm, C_DIM, 24, y);
    lv_obj_set_width(l, 432);
    return y + 40;
}

SettingsRow add_row(SettingsUI *s, int y, int h, const char *icon,
                           const char *title, const char *sub, const char *value,
                           int chevron, lv_event_cb_t cb, void *user) {
    SettingsRow r;
    memset(&r, 0, sizeof(r));

    lv_obj_t *row = ui_obj_new(s->host, 0, y, UI_SCREEN_W, h);
    r.row = row;
    if (cb) {
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        ui_mark_interactive(row);
        ui_style_pressed(row, C_HOVER);
        lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, user);
    }

    int tx = 24;
    if (icon) {
        if (strcmp(icon, UI_ICON_AIRPLAY) == 0)
            r.icon = ui_airplay_icon_new(row, 32, C_DIM, 24, (h - 32) / 2);
        else
            r.icon = ui_label_new(row, icon, ui_icon(32), C_DIM,
                               24, (h - 32) / 2);
        tx = 76;
    }

    /* Playlist rows use 24 px titles and 20 px secondary text; settings uses
     * the same scale but gives every row an icon gutter and more air. */
    int value_x = 250;
    int value_w = 206;
    int title_w = 210;
    if (chevron && !value) {
        title_w = 428 - tx;
    } else if (chevron && !icon) {
        value_x = 256;
        value_w = 168;
        title_w = 224;
    } else if (chevron) {
        value_x = 324;
        value_w = 100;
        title_w = 240;
    } else if (icon && value) {
        value_x = 312;
        value_w = 144;
        title_w = 228;
    } else if (icon) {
        title_w = 364;
    } else if (!value) {
        title_w = UI_SCREEN_W - tx - 24;
    }
    int title_y = sub ? (h - 60) / 2 : (h - 31) / 2;

    r.title = ui_label_new(row, title, s->fonts->text_lg, C_STRONG, tx, title_y);
    ui_label_dot(r.title, title_w, 34, LV_TEXT_ALIGN_LEFT);
    if (sub) {
        r.sub = ui_label_new(row, sub, s->fonts->text_base, C_DIM, tx, title_y + 36);
        /* The value sits on the first line; the sub line can use the full row
         * width below it.  Icon rows stop before the chevron. */
        ui_label_dot(r.sub, icon ? 354 : 432, 28, LV_TEXT_ALIGN_LEFT);
    }

    if (value) {
        r.value = ui_label_new(row, value, s->fonts->text_base, C_MUTED,
                            value_x, sub ? title_y + 5 : (h - 24) / 2);
        ui_label_dot(r.value, value_w, 28, LV_TEXT_ALIGN_RIGHT);
    }

    if (chevron) {
        r.chevron = ui_label_new(row, LV_SYMBOL_RIGHT, ui_icon(24),
                              C_CHEVRON, 440, (h - 24) / 2);
    }

    /* Separators start at the text column on icon rows, matching the playlist's
     * inset divider instead of cutting through the icon gutter. */
    lv_obj_t *line = ui_obj_new(row, icon ? 76 : 24, h - 1, icon ? 380 : 432, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    return r;
}

void nav_row_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *target = lv_event_get_current_target_obj(e);
    SettingsPage page = (SettingsPage)(intptr_t)lv_obj_get_user_data(target);
    if (!s || s->depth >= STACK_MAX || ui_transition_busy()) return;
    settings_push_current(s, page);
    if (!ui_transition_page(s->overlay, s->host, +1,
                            (UiTransitionBuild)settings_build_page, s, NULL, NULL))
        settings_build_page(s);
}

/* Push `page` and remember where the current page was scrolled to.
 *
 * Five call sites opened a sub-page directly (device info, log view, loudness
 * target, rebuild, option page); three of them forgot the scroll bookkeeping,
 * so coming back landed at the top or kept a stale offset from another page
 * (2026-11-24 review UI-01).  Every push goes through here now. */
void settings_push_current(SettingsUI *s, SettingsPage page) {
    if (!s || s->depth >= STACK_MAX) return;
    s->scroll_stack[s->depth] = (int)lv_obj_get_scroll_y(s->host);
    s->pending_scroll = 0;
    s->stack[s->depth++] = s->page;
    s->page = page;
    LOG_I("settings", "push page=%d depth=%d\n", (int)page, s->depth);
}

/* ------------------------------------------------------------------ */
/* page header / shell                                                 */
/* ------------------------------------------------------------------ */

/* The row-snapshot panel owns the EGL surface while it is active.  Both the
 * animated close path and settings_ui_close() must hand it back before the
 * page underneath is shown; otherwise the last GPU frame stays on screen and
 * LVGL flushes are suppressed (2026-11-06: turning the settings GPU switch off
 * and returning home froze the UI). */
static void settings_panel_teardown(void) {
    if (!gpu_panel_active()) return;
    gpu_panel_close();
    display_set_gpu_render(0);
    gpu_scene_release(GPU_SCENE_PANEL);
    display_force_redraw();
}

static void settings_close_now(void *ctx) {
    SettingsUI *s = (SettingsUI *)ctx;
    if (!s || !s->visible) return;
    s->visible = 0;
    ui_set_hidden(s->overlay, 1);
    settings_panel_teardown();
    LOG_I("settings", "close\n");
    if (s->hooks.on_close) s->hooks.on_close(s->hooks.ctx);
}

void settings_ui_back(SettingsUI *s) {
    if (!s || ui_transition_busy()) return;
    /* Leaving the calibration page must stop the test tone before the page
     * transition starts; otherwise it keeps playing over the next page. */
    if (s->page == PAGE_CAL) cal_page_reset(s);
    if (s->volume_step_numpad && ui_numpad_is_open(s->volume_step_numpad)) {
        ui_numpad_close(s->volume_step_numpad);
        return;
    }
    if (wifi_handle_back(s)) return;
    if (airplay_handle_back(s)) return;
    if (web_handle_back(s)) return;
    if (opt_reset_handle_back(s) || dsp_uninstall_handle_back(s)) return;
    if (settings_ums_modal_active(s)) {
        (void)settings_ums_back(s);
        return;
    }
    if (s->usb_dac_modal) {
        lv_obj_delete(s->usb_dac_modal);
        s->usb_dac_modal = NULL;
        return;
    }
    if (s->depth > 0) {
        s->depth--;
        s->page = s->stack[s->depth];
        s->pending_scroll = s->scroll_stack[s->depth];
        LOG_I("settings", "back page=%d depth=%d scroll=%d\n",
                (int)s->page, s->depth, s->pending_scroll);
        if (!ui_transition_page(s->overlay, s->host, -1,
                                (UiTransitionBuild)settings_build_page, s, NULL, NULL))
            settings_build_page(s);
    } else {
        if (!ui_transition_close(s->overlay, settings_close_now, s))
            settings_close_now(s);
    }
}

void back_cb(lv_event_t *e) {
    settings_ui_back((SettingsUI *)lv_event_get_user_data(e));
}

static void make_shell(SettingsUI *s, lv_obj_t *parent) {
    UiShellParams p = {
        .title = TR(STR_SET_PAGE_ROOT),
        .title_font = s->fonts->text_lg,
        .sub_font = s->fonts->text_sm,
        .icon_font = s->fonts->icon_xl,
        .back_cb = back_cb,
        .user = s,
    };
    UiShell sh;
    ui_shell_create(&sh, parent, &p);
    s->overlay = sh.overlay;
    s->header = sh.header;
    s->back_btn = sh.back_btn;
    s->title = sh.title;
    s->subtitle = sh.subtitle;
    s->host = sh.host;
}

/* ------------------------------------------------------------------ */
/* pages                                                               */
/* ------------------------------------------------------------------ */

void empty_page(SettingsUI *s) {
    lv_obj_t *l = ui_label_new(s->host, TR(STR_SET_EMPTY_PAGE), s->fonts->text_base, C_DIM, 0, 320);
    lv_obj_set_width(l, UI_SCREEN_W);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
}

void settings_build_page(SettingsUI *s) {
    if (!s) return;
    int target_scroll = s->pending_scroll;
    if (target_scroll < 0)
        target_scroll = (int)lv_obj_get_scroll_y(s->host);
    s->pending_scroll = -1;
    clear_page_refs(s);
    /* The connected-device card and its details sheet live on PAGE_BT_PAIR;
     * reset them when leaving that page, not on every rebuild of it.  The old
     * PAGE_BLUETOOTH test made live_details_cb() set bt_details=1 and then
     * immediately clear it in this function, so "连接详情" did nothing. */
    if (s->page != PAGE_BT_PAIR) {
        s->bt_details = 0;
        s->bt_modal_dismissed = 0;
    }
    if (s->page != PAGE_AIRPLAY) {
        s->airplay_details = 0;
        s->airplay_modal_dismissed = 0;
    }
    lv_obj_clean(s->host);
    /* Slots are keyed by object pointer; LVGL recycles freed addresses, so
     * the panel must forget its snapshots before the new page is drawn. */
    gpu_panel_reset();

    const SettingsPageDef *def = settings_page_def(s->page);
    const char *title = (def && def->title_id != STR_NONE)
                            ? TR(def->title_id) : TR(STR_SET_PAGE_ROOT);
    const char *sub = (def && def->subtitle_id != STR_NONE)
                          ? TR(def->subtitle_id) : "";
    if (s->page == PAGE_OPTION) {
        int k = s->option_kind;
        if (k < 0 || k > OPT_MIX_BITS) k = OPT_DIM;
        title = TR(OPTION_TABLES[k].title_id);
        sub = OPTION_TABLES[k].sub_id != STR_NONE
                  ? TR(OPTION_TABLES[k].sub_id) : "";
    } else if (s->page == PAGE_LOG_VIEW) {
        const char *name = strrchr(s->log_path, '/');
        title = name ? name + 1
                     : (s->log_path[0] ? s->log_path : TR(STR_SET_PAGE_LOGS));
        sub = s->log_path[0] ? s->log_path : TR(STR_SET_LOG_NO_FILE);
    }

    int no_sub = (!sub || !sub[0]);
    lv_label_set_text(s->title, title);
    lv_label_set_text(s->subtitle, no_sub ? "" : sub);
    lv_obj_set_x(s->title, 60);
    lv_obj_set_x(s->subtitle, 60);
    lv_obj_set_y(s->title, no_sub ? 26 : 10);
    ui_set_hidden(s->subtitle, no_sub);
    ui_set_hidden(s->back_btn, 0);

    if (def && def->build)
        def->build(s);
    else
        empty_page(s);

    lv_obj_update_layout(s->host);
    lv_obj_scroll_to_y(s->host, target_scroll, LV_ANIM_OFF);
    s->page_gen++;
    LOG_I("settings", "restore page=%d target=%d actual=%d\n",
            (int)s->page, target_scroll, (int)lv_obj_get_scroll_y(s->host));
    settings_ui_tick(s);
}

/* lifecycle                                                           */
/* ------------------------------------------------------------------ */

static SettingsPage page_from_name(const char *name, int *option_kind) {
    if (option_kind) *option_kind = OPT_DIM;
    if (!name || !name[0]) return PAGE_ROOT;
    if (!strcmp(name, "ums") || !strcmp(name, "settings-ums")) return PAGE_USB;
    if (!strcmp(name, "root") || !strcmp(name, "settings")) return PAGE_ROOT;
    if (!strcmp(name, "about") || !strcmp(name, "settings-about")) return PAGE_ABOUT;
    if (!strcmp(name, "connectivity") || !strcmp(name, "settings-connectivity"))
        return PAGE_CONNECTIVITY;
    if (!strcmp(name, "licenses") || !strcmp(name, "license") ||
        !strcmp(name, "settings-licenses")) return PAGE_LICENSES;
    if (!strcmp(name, "device-info") || !strcmp(name, "settings-device-info") ||
        !strcmp(name, "nvp") || !strcmp(name, "settings-nvp"))
        return PAGE_DEVICE_INFO;
    if (!strcmp(name, "storage") || !strcmp(name, "settings-storage")) return PAGE_STORAGE;
    if (!strcmp(name, "stats") || !strcmp(name, "storage-stats") ||
        !strcmp(name, "settings-stats")) return PAGE_STATS;
    if (!strcmp(name, "ignored") || !strcmp(name, "settings-ignored"))
        return PAGE_IGNORED;
    if (!strcmp(name, "region") || !strcmp(name, "settings-region")) return PAGE_REGION;
    if (!strcmp(name, "region-lang") || !strcmp(name, "language") ||
        !strcmp(name, "settings-language"))
        return PAGE_REGION_LANG;
    if (!strcmp(name, "region-tz") || !strcmp(name, "timezone")) return PAGE_REGION_TZ;
    if (!strcmp(name, "region-time")) return PAGE_REGION_TIME;
    if (!strcmp(name, "display") || !strcmp(name, "settings-display")) return PAGE_DISPLAY;
    if (!strcmp(name, "gpu") || !strcmp(name, "hardware-accel") ||
        !strcmp(name, "settings-gpu") || !strcmp(name, "settings-hardware-accel"))
        return PAGE_GPU;
    if (!strcmp(name, "accent") || !strcmp(name, "settings-accent"))
        return PAGE_ACCENT;
    if (!strcmp(name, "accent-custom") || !strcmp(name, "settings-accent-custom"))
        return PAGE_ACCENT_CUSTOM;
    if (!strcmp(name, "home-tiles")) return PAGE_HOME_TILES;
    if (!strcmp(name, "power") || !strcmp(name, "settings-power")) return PAGE_POWER;
    if (!strcmp(name, "playback") || !strcmp(name, "settings-playback"))
        return PAGE_PLAYBACK;
    if (!strcmp(name, "sound") || !strcmp(name, "settings-sound"))
        return PAGE_SOUND;
    if (!strcmp(name, "dsp") || !strcmp(name, "settings-dsp")) return PAGE_DSP;
    if (!strcmp(name, "balance") || !strcmp(name, "sound-balance"))
        return PAGE_SOUND_BALANCE;
    if (!strcmp(name, "loudness") || !strcmp(name, "settings-loudness") ||
        !strcmp(name, "loudness-target") ||
        !strcmp(name, "settings-loudness-target") ||
        !strncmp(name, "loudness-", 9))
        return PAGE_LOUDNESS_TARGET;
    if (!strcmp(name, "cal") || !strcmp(name, "volume-cal") ||
        !strcmp(name, "settings-cal") || !strcmp(name, "settings-volume-cal"))
        return PAGE_CAL;
    if (!strcmp(name, "dim") || !strcmp(name, "settings-dim")) {
        if (option_kind) *option_kind = OPT_DIM;
        return PAGE_OPTION;
    }
    if (!strcmp(name, "off") || !strcmp(name, "settings-off")) {
        if (option_kind) *option_kind = OPT_SCREEN_OFF_TIME;
        return PAGE_OPTION;
    }
    if (!strcmp(name, "off-power") || !strcmp(name, "settings-off-power")) {
        if (option_kind) *option_kind = OPT_SCREEN_OFF_ON_POWER;
        return PAGE_OPTION;
    }
    if (!strcmp(name, "shutdown") || !strcmp(name, "settings-shutdown")) {
        if (option_kind) *option_kind = OPT_IDLE_SHUTDOWN;
        return PAGE_OPTION;
    }
    if (!strcmp(name, "low-battery") || !strcmp(name, "settings-low-battery") ||
        !strcmp(name, "low_battery")) {
        if (option_kind) *option_kind = OPT_LOW_BATTERY;
        return PAGE_OPTION;
    }
    if (!strcmp(name, "brightness") || !strcmp(name, "settings-brightness")) {
        if (option_kind) *option_kind = OPT_BRIGHTNESS;
        return PAGE_OPTION;
    }
    if (!strcmp(name, "usb") || !strcmp(name, "settings-usb")) return PAGE_USB;
    if (!strcmp(name, "usb-dac") || !strcmp(name, "settings-usb-dac") ||
        !strcmp(name, "usbdac")) return PAGE_USB_DAC;
    if (!strcmp(name, "bluetooth-pair") || !strcmp(name, "bt-pair") ||
        !strcmp(name, "bluetooth") || !strcmp(name, "bt") ||
        !strcmp(name, "settings-bluetooth") || !strcmp(name, "settings-bt"))
        return (!strcmp(name, "bluetooth-pair") || !strcmp(name, "bt-pair"))
                   ? PAGE_BT_PAIR : PAGE_BLUETOOTH;
    if (!strcmp(name, "bluetooth-source") || !strcmp(name, "bt-source")) return PAGE_BT_SOURCE;
    if (!strcmp(name, "bluetooth-sink") || !strcmp(name, "bt-sink")) return PAGE_BT_SINK;
    if (!strcmp(name, "bluetooth-codec") || !strcmp(name, "bt-codec")) return PAGE_BT_CODEC;
    if (!strcmp(name, "bluetooth-auto-off") || !strcmp(name, "bt-auto-off")) return PAGE_BT_AUTO_OFF;
    if (!strcmp(name, "wifi") || !strcmp(name, "settings-wifi")) return PAGE_WIFI;
    if (!strcmp(name, "airplay") || !strcmp(name, "settings-airplay")) return PAGE_AIRPLAY;
    if (!strcmp(name, "web") || !strcmp(name, "settings-web")) return PAGE_WEB;
    if (!strncmp(name, "bluetooth-", 10) || !strncmp(name, "settings-bluetooth-", 19) ||
        !strncmp(name, "bt-", 3) || !strncmp(name, "settings-bt-", 12)) return PAGE_BT_PAIR;
    if (!strcmp(name, "rebuild") || !strcmp(name, "settings-rebuild")) return PAGE_REBUILD;
    if (!strcmp(name, "advanced") || !strcmp(name, "settings-advanced")) return PAGE_ADVANCED;
    if (!strcmp(name, "logs") || !strcmp(name, "settings-logs")) return PAGE_LOGS;
    if (!strcmp(name, "opt") || !strcmp(name, "opt3") || !strcmp(name, "settings-opt"))
        return PAGE_OPT_STORAGE;
    if (!strcmp(name, "touch-test") || !strcmp(name, "settings-touch-test") ||
        !strcmp(name, "touch")) return PAGE_TOUCH_TEST;
    if (!strcmp(name, "log") || !strcmp(name, "settings-log")) {
        if (option_kind) *option_kind = OPT_DIM;
        return PAGE_LOG_VIEW;
    }
    if (!strcmp(name, "perf") || !strcmp(name, "performance") ||
        !strcmp(name, "perf-mode") || !strcmp(name, "settings-perf")) {
        if (option_kind) *option_kind = OPT_PERF_MODE;
        return PAGE_OPTION;
    }
    return PAGE_ROOT;
}

static void set_direct_page(SettingsUI *s, SettingsPage page) {
    s->depth = 0;
    s->page = page;
    if (page == PAGE_OPTION) {
        s->stack[s->depth++] = PAGE_ROOT;
        if (s->option_kind == OPT_PERF_MODE)
            s->stack[s->depth++] = PAGE_ADVANCED;
        else
            s->stack[s->depth++] =
                (s->option_kind == OPT_IDLE_SHUTDOWN ||
                 s->option_kind == OPT_LOW_BATTERY) ? PAGE_POWER : PAGE_DISPLAY;
        return;
    }
    const SettingsPageDef *def = settings_page_def(page);
    if (!def) {
        s->stack[s->depth++] = PAGE_ROOT;
        return;
    }
    for (unsigned i = 0; i < def->parent_count && s->depth < STACK_MAX; i++)
        s->stack[s->depth++] = def->parents[i];
}

SettingsUI *settings_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                               const SettingsHooks *hooks) {
    if (!parent) return NULL;
    SettingsUI *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->fonts = fonts;
    if (hooks) s->hooks = *hooks;

    make_shell(s, parent);
    /* The numpad is a body-sized bottom sheet.  Give it a layer below the
     * shell header so its card geometry matches the EQ page and the header's
     * back button stays visible above the shade. */
    lv_obj_t *volume_step_layer =
        ui_obj_new(s->overlay, 0, UI_HEADER_H, UI_SCREEN_W, UI_BODY_H);
    /* ui_obj_new() keeps LVGL's default clickable flag.  This layer is only a
     * positioning parent for the numpad; without clearing it, every tap on the
     * settings page would be swallowed even while the sheet is hidden. */
    lv_obj_clear_flag(volume_step_layer, LV_OBJ_FLAG_CLICKABLE);
    s->volume_step_numpad = ui_numpad_create(volume_step_layer, s->fonts);
    s->page = PAGE_ROOT;
    s->depth = 0;
    s->pending_scroll = 0;
    s->visible = 0;
    load_status(s);
    settings_build_page(s);
    return s;
}

void settings_ui_open(SettingsUI *s, const char *page) {
    if (!s) return;
    int option_kind = OPT_DIM;
    s->ums_preview = page && (!strcmp(page, "ums") || !strcmp(page, "settings-ums"));
    SettingsPage target = page_from_name(page, &option_kind);
    if (target == PAGE_OPTION) s->option_kind = option_kind;
    if (target == PAGE_LOUDNESS_TARGET) {
        /* The picker is per route; let --dump and --settings pick one with
         * settings-loudness[-usbdac|-sink] (route 0 is the default). */
        s->loudness_route = 0;
        if (page && strstr(page, "usbdac")) s->loudness_route = 1;
        else if (page && strstr(page, "sink")) s->loudness_route = 2;
    }
#if defined(MUSICOS_HOST) && !defined(MUSICOS_SIM)
    if (target == PAGE_BLUETOOTH || target == PAGE_BT_PAIR) {
        s->bt_view = bt_view_from_name(page);
        s->bt_preview = (strstr(page, "bluetooth-") || strstr(page, "bt-")) ? 1 : 0;
    }
#endif
    int first_open = !s->visible;
    s->pending_scroll = 0;
    if (target == PAGE_LOG_VIEW && !s->log_path[0]) {
#ifdef MUSICOS_HOST
        snprintf(s->log_path, sizeof(s->log_path), "%s/player.log",
                 music_config_dir());
#else
        snprintf(s->log_path, sizeof(s->log_path),
                 "/opt3/musicOS/data/player.log");
#endif
    }
    set_direct_page(s, target);
    /* Direct entry from the main UI is not "Settings > page": the shell's
     * back button must return to home, not synthesize a Settings root page. */
    if (first_open && target != PAGE_ROOT) s->depth = 0;
    if (first_open) {
        s->visible = 1;
        ui_set_hidden(s->overlay, 0);
        lv_obj_move_foreground(s->overlay);
    }
    load_status(s);
    settings_build_page(s);
    if (first_open) ui_transition_slide_in(s->overlay);
    LOG_I("settings", "open page=%d depth=%d\n", (int)s->page, s->depth);
}

void settings_ui_close(SettingsUI *s) {
    if (!s || !s->visible) return;
    /* Finish any in-flight transition so cleanup cannot unhide s->overlay later. */
    ui_transition_finish();
    if (s->page == PAGE_CAL) cal_page_reset(s);
    if (settings_ums_modal_active(s)) {
        /* The modal owns a live UMS session; only hide Settings after the
         * gadget and SD card have been handed back. */
        if (s->hooks.ums_stop && s->hooks.ums_stop(s->hooks.ctx) < 0) return;
        settings_ums_close_modal(s);
    }
    if (s->volume_step_numpad) ui_numpad_close(s->volume_step_numpad);
    wifi_close_modals(s);
    airplay_close_modals(s);
    web_close_modals(s);
    opt_reset_close_modal(s); dsp_uninstall_close_modal(s);
    s->visible = 0;
    s->bt_details = 0;
    s->bt_modal_dismissed = 0;
    s->airplay_details = 0;
    s->airplay_modal_dismissed = 0;
    if (s->touch_test) {
        touch_test_destroy(s->touch_test);
        s->touch_test = NULL;
    }
    ui_set_hidden(s->overlay, 1);
    /* Stop the row-snapshot scene before the repaint, mirroring the browser
     * close path: while the scene owns the surface the home page underneath
     * is not scanned out, and the poll only notices a frame later. */
    settings_panel_teardown();
    LOG_I("settings", "close\n");
    if (s->hooks.on_close) s->hooks.on_close(s->hooks.ctx);
}

lv_obj_t *settings_ui_host(const SettingsUI *s) { return s ? s->host : NULL; }
lv_obj_t *settings_ui_header(const SettingsUI *s) { return s ? s->header : NULL; }

int settings_ui_is_open(const SettingsUI *s) { return s && s->visible; }
unsigned settings_ui_page_gen(const SettingsUI *s) { return s ? s->page_gen : 0; }

int settings_ui_page_is_text(const SettingsUI *s) {
    /* The log viewer and the touch test own full-content widgets; the GPU row
     * panel must not cover them.  The flag lives in the page registry so a
     * new full-content page does not have to edit this predicate. */
    const SettingsPageDef *def = s ? settings_page_def(s->page) : NULL;
    return def && (def->flags & SETTINGS_PAGE_TEXT);
}

int settings_ui_overlay_modal_active(const SettingsUI *s) {
    if (!s) return 0;
    return s->bt_details ||
           ((s->bt.pairing || s->bt.connecting) && !s->bt_modal_dismissed) ||
           s->usb_dac_modal != NULL ||
           /* The 60 Hz touch-helper dialog is a modal too: it sits under
            * s->overlay, so the panel scene painted over it (UI-01). */
           s->touch60_modal != NULL ||
           opt_reset_modal_active(s) || dsp_uninstall_modal_active(s) ||
           wifi_modal_active(s) ||
           airplay_modal_active(s) ||
           web_modal_active(s) ||
           ui_numpad_is_open(s->volume_step_numpad);
}

void settings_ui_tick(SettingsUI *s) {
    if (!s || !s->visible || ui_transition_busy()) return;
    SettingsBtStatus old_bt = s->bt;
    load_status(s);
    if (s->bt_power_pending > 0) {
        if (s->bt.powered) {
            s->bt_power_pending = 0;
        } else if (--s->bt_power_pending == 0) {
            if (s->page == PAGE_BLUETOOTH) settings_build_page(s);
            return;
        }
    }
    if (page_shows_bt(s->page) && !settings_bt_equal(&old_bt, &s->bt)) {
        /* Update the existing widgets instead of rebuilding the page: a scan
         * tick used to reset the scroll position and close the pairing modal
         * or details sheet the user was looking at (REF-12). */
        refresh_bt(s);
        return;
    }
    refresh_status(s);
}

void settings_ui_destroy(SettingsUI *s) {
    if (!s) return;
    if (s->touch_test) {
        touch_test_destroy(s->touch_test);
        s->touch_test = NULL;
    }
    if (settings_ums_modal_active(s) && s->hooks.ums_stop)
        (void)s->hooks.ums_stop(s->hooks.ctx);
    if (s->volume_step_numpad) {
        ui_numpad_destroy(s->volume_step_numpad);
        s->volume_step_numpad = NULL;
    }
    if (s->wifi_pwd_pad) {
        ui_textpad_destroy(s->wifi_pwd_pad);
        s->wifi_pwd_pad = NULL;
    }
    if (s->airplay_pin_pad) {
        ui_textpad_destroy(s->airplay_pin_pad);
        s->airplay_pin_pad = NULL;
    }
    if (s->overlay) lv_obj_delete(s->overlay);
    free(s);
}
