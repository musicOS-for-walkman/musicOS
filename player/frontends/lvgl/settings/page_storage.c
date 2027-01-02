#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/ui/ui_library.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void scan_row_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    if (!s->hooks.start_scan) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return;
    }
    int rc = s->hooks.start_scan(s->hooks.ctx);
    if (rc == 1) show_toast(s, TR(STR_SET_STOR_SCAN_STARTED));
    else if (rc == 0) show_toast(s, TR(STR_SET_STOR_SCAN_BUSY));
    else show_toast(s, TR(STR_SET_STOR_SCAN_ERR));
    if (s->hooks.get_status) s->hooks.get_status(s->hooks.ctx, &s->status);
    if (s->page == PAGE_BLUETOOTH) {
        memset(&s->bt, 0, sizeof(s->bt));
        if (s->hooks.get_bt) s->hooks.get_bt(s->hooks.ctx, &s->bt);
    }
    settings_ui_tick(s);
}

static void auto_mount_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.storage.auto_switch || s->pg.storage.auto_updating) return;
    int on = lv_obj_has_state(s->pg.storage.auto_switch, LV_STATE_CHECKED);
    if (!s->hooks.set_auto_mount) {
        show_toast(s, TR(STR_UNAVAILABLE));
        s->pg.storage.auto_updating = 1;
        lv_obj_set_state(s->pg.storage.auto_switch, LV_STATE_CHECKED, !on);
        s->pg.storage.auto_updating = 0;
        return;
    }
    int rc = s->hooks.set_auto_mount(s->hooks.ctx, on);
    if (rc < 0) {
        show_toast(s, TR(STR_SET_STOR_AUTOMOUNT_ERR));
        s->pg.storage.auto_updating = 1;
        lv_obj_set_state(s->pg.storage.auto_switch, LV_STATE_CHECKED, !on);
        s->pg.storage.auto_updating = 0;
        return;
    }
    show_toast(s, TR(on ? STR_SET_STOR_AUTOMOUNT_ON : STR_SET_STOR_AUTOMOUNT_OFF));
    if (s->hooks.get_status) s->hooks.get_status(s->hooks.ctx, &s->status);
    settings_ui_tick(s);
}

static void rebuild_row_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || s->depth >= STACK_MAX) return;
    settings_push_current(s, PAGE_REBUILD);
    settings_build_page(s);
}

#ifndef MUSICOS_HOST
static void sd_row_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    if (s->hooks.get_status) s->hooks.get_status(s->hooks.ctx, &s->status);
    if (s->page == PAGE_BLUETOOTH) {
        memset(&s->bt, 0, sizeof(s->bt));
        if (s->hooks.get_bt) s->hooks.get_bt(s->hooks.ctx, &s->bt);
    }
    int mounted = s->status.sd_mounted;
    int (*action)(void *) = NULL;
    if (mounted) action = s->hooks.unmount_sd;
    else action = s->hooks.mount_sd;
    if (!action) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return;
    }
    int rc = action(s->hooks.ctx);
    if (rc == 1) show_toast(s, TR(mounted ? STR_SET_STOR_SD_UNMOUNTED : STR_SET_STOR_SD_MOUNTED));
    else if (rc == 0) show_toast(s, TR(STR_SET_STOR_SD_BUSY));
    else show_toast(s, TR(mounted ? STR_SET_STOR_SD_UNMOUNT_ERR : STR_SET_STOR_SD_MOUNT_ERR));
    if (s->hooks.get_status) s->hooks.get_status(s->hooks.ctx, &s->status);
    if (s->page == PAGE_BLUETOOTH) {
        memset(&s->bt, 0, sizeof(s->bt));
        if (s->hooks.get_bt) s->hooks.get_bt(s->hooks.ctx, &s->bt);
    }
    settings_ui_tick(s);
}
#endif

#define UMS_START_MS 12000   /* longest wait for the daemon to report it */

/* The session screen is gone: back to where the user started it. */
static void ums_ended(SettingsUI *s) {
    s->ums_starting = 0;
    if (s->ums_from_home) {
        s->ums_from_home = 0;
        settings_ui_back(s);
    } else {
        settings_ui_tick(s);
    }
}

/* The daemon refuses to stop a session it is still setting up. */
static int ums_still_starting(SettingsUI *s) {
    if (s->ums_starting) show_toast(s, TR(STR_SET_STOR_UMS_PREPARING));
    return s->ums_starting;
}

static void ums_stop_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || ums_still_starting(s)) return;
    if (s->hooks.ums_stop && s->hooks.ums_stop(s->hooks.ctx) < 0) {
        show_toast(s, TR(STR_SET_STOR_UMS_STOP_ERR));
        return;
    }
    settings_ums_close_modal(s);
    show_toast(s, TR(STR_SET_STOR_UMS_STOPPED));
    ums_ended(s);
}

static void ums_open(SettingsUI *s) {
    SettingsStatus *st = &s->status;
    /* Only starting needs a cable; a running session can always be stopped. */
    if (st->ums_active) {
        settings_ums_show_modal(s);
        return;
    }
    if (!st->usb_present || !st->ums_supported || st->scanning ||
        !s->hooks.ums_start) {
        show_toast(s, TR(!st->usb_present ? STR_SET_STOR_UMS_NO_USB
                         : !st->ums_supported ? STR_SET_STOR_UMS_UNSUP
                         : st->scanning ? STR_SET_STOR_SCAN_BUSY
                                        : STR_UNAVAILABLE));
        return;
    }
    char note[160] = "";
    int rc = s->hooks.ums_start(s->hooks.ctx, note, sizeof note);
    if (rc == 1) {
        /* The daemon accepted it and needs a few seconds; until it reports the
         * session, "not active" must not close the screen again. */
        s->ums_starting = 1;
        st->ums_active = 1;
        settings_ums_show_modal(s);
        /* A degraded session (internal LUN read-only) must say so: the plain
         * "shared" toast would claim a writable volume that is not there. */
        if (note[0]) {
            char loc[160];
            show_toast(s, i18n_localize(note, loc, sizeof(loc)));
        } else {
            show_toast(s, TR(STR_SET_STOR_UMS_PREPARING));
        }
    } else if (rc == 0) {
        show_toast(s, TR(STR_SET_STOR_UMS_PREPARING));
    } else {
        show_toast(s, TR(STR_SET_STOR_UMS_START_ERR));
    }
    settings_ui_tick(s);
}

static void ums_row_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    s->ums_from_home = 0;
    ums_open(s);
}

void settings_ui_ums_from_home(SettingsUI *s) {
    if (!s || !s->visible) return;
    s->ums_from_home = 1;
    ums_open(s);
    if (!s->ums_modal && s->ums_from_home) ums_ended(s);   /* refused */
}

void settings_ums_show_modal(SettingsUI *s) {
    if (!s) return;
    if (s->ums_modal) {
        lv_obj_move_foreground(s->ums_modal);
        return;
    }
    lv_obj_t *ov = ui_obj_new(s->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_BG, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_COVER, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(ov);
    s->ums_modal = ov;
    s->ums_modal_ms = lv_tick_get();

    lv_obj_t *icon = ui_label_new(ov, LV_SYMBOL_USB, ui_icon(40), C_ACCENT,
                                  0, 0);
    lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 130);
    lv_obj_t *title = ui_label_new(ov, TR(STR_SET_STOR_UMS), s->fonts->text_lg,
                                   C_STRONG, 0, 210);
    lv_obj_set_width(title, UI_SCREEN_W);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *body = ui_label_new(
        ov, TR(STR_SET_STOR_UMS_MODAL_BODY),
        s->fonts->text_sm, C_MUTED, 24, 268);
    lv_obj_set_width(body, UI_SCREEN_W - 48);
    lv_obj_set_style_text_align(body, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(body, 8, 0);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);

    ui_button(ov, UI_MARGIN, UI_CONTENT_H - UI_BUTTON_H - UI_MARGIN,
              UI_SCREEN_W - 2 * UI_MARGIN, UI_BUTTON_H,
              TR(STR_SET_STOR_UMS_STOP_BTN), s->fonts->text_md, UI_BTN_ACCENT,
              ums_stop_cb, s);
    lv_obj_move_foreground(ov);
}

void settings_ums_close_modal(SettingsUI *s) {
    if (!s || !s->ums_modal) return;
    lv_obj_delete(s->ums_modal);
    s->ums_modal = NULL;
    if (s->page == PAGE_STORAGE) refresh_storage(s);
}

int settings_ums_modal_active(const SettingsUI *s) {
    return s && s->ums_modal != NULL;
}

int settings_ui_ums_modal_active(const SettingsUI *s) {
    return settings_ums_modal_active(s);
}

int settings_ums_back(SettingsUI *s) {
    if (!s || !s->ums_modal) return 0;
    if (ums_still_starting(s)) return 1;
    if (s->hooks.ums_stop && s->hooks.ums_stop(s->hooks.ctx) < 0) {
        show_toast(s, TR(STR_SET_STOR_UMS_STOP_ERR));
        return 1;
    }
    settings_ums_close_modal(s);
    show_toast(s, TR(STR_SET_STOR_UMS_STOPPED));
    ums_ended(s);
    return 1;
}

static SettingsRow capacity_row(SettingsUI *s, int *y, UiStrId title,
                                const char *usage) {
    UiRowParams p = { .title = TR(title), .value = usage, .meter = 1 };
    SettingsRow r = ui_row(s->host, *y, s->fonts, &p);
    *y += r.h;
    return r;
}

static void capacity_set(SettingsRow *r, const char *usage,
                         unsigned long long used, unsigned long long total) {
    ui_label_set_if_changed(r->value, usage);
    ui_row_show_meter(r, total != 0);
    int v = total ? (int)(used * 1000.0 / total) : 0;
    if (lv_bar_get_value(r->bar) != v) lv_bar_set_value(r->bar, v, LV_ANIM_OFF);
}

void build_storage(SettingsUI *s) {
    SettingsStatus *st = &s->status;
    char value[48];

    int y = 0;
    y = add_section(s, y, TR(STR_SET_STOR_SEC_LIB));
    snprintf(value, sizeof(value), TR(STR_SET_TRACKS_FMT), st->internal_tracks + st->sd_tracks);
    s->pg.storage.stats = add_row(s, &y, NULL, TR(STR_SET_PAGE_STATS),
                               NULL, value, 1, nav_row_cb, s);
    lv_obj_set_user_data(s->pg.storage.stats.row, (void *)(intptr_t)PAGE_STATS);

    snprintf(value, sizeof(value), TR(STR_SET_FOLDERS_FMT), ui_dirconfig_count_ignored());
    s->pg.storage.ignored = add_row(s, &y, NULL,
                                 TR(STR_SET_PAGE_IGNORED),
                                 NULL, value, 1,
                                 nav_row_cb, s);
    lv_obj_set_user_data(s->pg.storage.ignored.row, (void *)(intptr_t)PAGE_IGNORED);

    UiRowParams scan = { .title = TR(STR_SET_STOR_SCAN_LIB),
                         .value = TR(STR_SET_STOR_IDLE), .meter = 1,
                         .cb = scan_row_cb, .user = s };
    s->pg.storage.scan = ui_row(s->host, y, s->fonts, &scan);
    y += s->pg.storage.scan.h;
    ui_row_show_meter(&s->pg.storage.scan, 0);

    char usage[64];
    y = add_section(s, y, TR(STR_SET_STOR_SEC_CAPACITY));
    format_usage(usage, sizeof(usage), st->internal_used, st->internal_total);
    s->pg.storage.internal = capacity_row(s, &y, STR_INTERNAL_STORAGE, usage);
    if (st->sd_mounted)
        format_usage(usage, sizeof(usage), st->sd_used, st->sd_total);
    else
        snprintf(usage, sizeof(usage), "%s", TR(STR_SET_STOR_UNMOUNTED));
    s->pg.storage.sd_size = capacity_row(s, &y, STR_SD_CARD, usage);

    y = add_section(s, y, TR(STR_SD_CARD));
    SettingsRow auto_row = add_row(s, &y, NULL,
                                   TR(STR_SET_STOR_AUTO_MOUNT),
                                   NULL,
                                   NULL, 0, NULL, s);
    s->pg.storage.auto_switch = settings_make_switch(
        s, &auto_row,
        s->hooks.get_auto_mount && s->hooks.get_auto_mount(s->hooks.ctx),
        auto_mount_switch_cb);

#ifdef MUSICOS_HOST
    s->pg.storage.sd = add_row(s, &y, NULL, TR(STR_SD_CARD),
                            NULL, TR(STR_DEVICE_ONLY), 0,
                            NULL, s);
#else
    s->pg.storage.sd = add_row(s, &y, NULL, TR(STR_SET_STOR_MOUNT_SD),
                            NULL, TR(STR_SET_STOR_UNMOUNTED), 0,
                            sd_row_cb, s);
#endif

    /* Last and on its own: it throws the library away. */
    y += UI_GROUP_GAP;
    s->pg.storage.rebuild = add_row(s, &y, NULL, TR(STR_SET_PAGE_REBUILD),
                                 TR(STR_SET_STOR_REBUILD_SUB), NULL,
                                 1, rebuild_row_cb, s);
    lv_obj_set_style_text_color(s->pg.storage.rebuild.title, C_WARN, 0);
}

static void usb_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.usb.switch_ || s->pg.usb.updating) return;
    int on = lv_obj_has_state(s->pg.usb.switch_, LV_STATE_CHECKED);
    if (!s->hooks.set_adbd) {
        show_toast(s, TR(STR_UNAVAILABLE));
        s->pg.usb.updating = 1;
        lv_obj_set_state(s->pg.usb.switch_, LV_STATE_CHECKED, !on);
        s->pg.usb.updating = 0;
        return;
    }
    int rc = s->hooks.set_adbd(s->hooks.ctx, on);
    if (rc == 1) show_toast(s, TR(on ? STR_SET_USB_ADB_ON : STR_SET_USB_ADB_OFF));
    else if (rc == 0) show_toast(s, TR(STR_SET_USB_ADB_UNCHANGED));
    else {
        show_toast(s, TR(STR_SET_USB_ADB_ERR));
        s->pg.usb.updating = 1;
        lv_obj_set_state(s->pg.usb.switch_, LV_STATE_CHECKED, !on);
        s->pg.usb.updating = 0;
    }
    if (s->hooks.get_status) s->hooks.get_status(s->hooks.ctx, &s->status);
    if (s->page == PAGE_BLUETOOTH) {
        memset(&s->bt, 0, sizeof(s->bt));
        if (s->hooks.get_bt) s->hooks.get_bt(s->hooks.ctx, &s->bt);
    }
    settings_ui_tick(s);
}

void build_usb(SettingsUI *s) {
    int y = 0;
    y = add_section(s, y, TR(STR_SET_USB_SEC_AUDIO));
    SettingsRow dac = add_row(s, &y, NULL, TR(STR_SET_USB_DAC_SETTINGS),
                              NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(dac.row, (void *)(intptr_t)PAGE_USB_DAC);

#ifdef MUSICOS_HOST
    y = add_section(s, y, TR(STR_SET_SEC_CONNECTIVITY));
    add_row(s, &y, NULL, TR(STR_SET_USB_DEBUG),
            NULL, TR(STR_DEVICE_ONLY), 0, NULL, NULL);
    return;
#endif
    y = add_section(s, y, TR(STR_SET_USB_SEC_DEBUG));
    SettingsRow r = add_row(s, &y, NULL, TR(STR_SET_USB_DEBUG),
                            TR(STR_SET_USB_DEBUG_SUB), NULL, 0, NULL, NULL);

    s->pg.usb.switch_ = settings_make_switch(s, &r, s->status.adbd_running,
                                             usb_switch_cb);

    y = add_section(s, y, TR(STR_SET_SEC_STORAGE));
    s->pg.storage.ums = add_row(s, &y, NULL,
                             TR(STR_SET_STOR_UMS),
                             NULL,
                             TR(STR_SET_USB_NOT_CONN), 0, ums_row_cb, s);
    (void)ui_note(s->host, y, s->fonts, TR(STR_SET_USB_UMS_NOTE), C_DIM);
    if (s->ums_preview) settings_ums_show_modal(s);
}

/* ---- ignored folders ------------------------------------------------ */

static void ignored_restore_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    if (idx < 0 || idx >= s->ignored_count || idx >= 64) return;
    char path[512], name[128];
    snprintf(path, sizeof(path), "%s", s->ignored_paths[idx]);
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    snprintf(name, sizeof(name), "%s", base);
    if (ui_lib_set_dir_ignored(path, 0) != 0) {
        show_toast(s, TR(STR_SET_IGN_RESTORE_ERR));
        return;
    }
    settings_build_page(s);
    char msg[192];
    snprintf(msg, sizeof(msg), TR(STR_SET_IGN_RESTORED_FMT), name);
    show_toast(s, msg);
}

void build_ignored(SettingsUI *s) {
    s->ignored_count = ui_dirconfig_list_ignored(s->ignored_paths, 64);
    int y = 0;
    y = add_section(s, y, TR(STR_SET_IGN_SEC));
    if (s->ignored_count <= 0) {
        lv_obj_t *l = ui_label_new(s->host, TR(STR_SET_IGN_EMPTY),
                                   s->fonts->text_base, C_DIM, 0, 120);
        lv_obj_set_width(l, UI_SCREEN_W);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    int shown = s->ignored_count < 64 ? s->ignored_count : 64;
    for (int i = 0; i < shown; i++) {
        char path[512], name[128];
        snprintf(path, sizeof(path), "%s", s->ignored_paths[i]);
        const char *base = strrchr(path, '/');
        base = base ? base + 1 : path;
        snprintf(name, sizeof(name), "%s", base);
        SettingsRow r = add_row(s, &y, LV_SYMBOL_DIRECTORY, name, path,
                                TR(STR_SET_IGN_RESTORE), 0, ignored_restore_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)i);
    }
    if (s->ignored_count > shown) {
        (void)ui_note(s->host, y, s->fonts, TR(STR_SET_IGN_LIMIT_NOTE), C_DIM);
    }
}

/* ---- USB DAC settings ----------------------------------------------- */

static const int USBDAC_LATENCY_MS[] = { 10, 20, 40, 80, 160 };
#define USBDAC_LATENCY_COUNT \
    ((int)(sizeof(USBDAC_LATENCY_MS) / sizeof(USBDAC_LATENCY_MS[0])))

static void usb_dac_modal_close(SettingsUI *s) {
    if (!s || !s->usb_dac_modal) return;
    lv_obj_delete(s->usb_dac_modal);
    s->usb_dac_modal = NULL;
}

static void usb_dac_modal_scrim_cb(lv_event_t *e) {
    usb_dac_modal_close((SettingsUI *)lv_event_get_user_data(e));
}

static void usb_dac_pick_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    int ms = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    int got = s->hooks.set_usbdac_latency
                  ? s->hooks.set_usbdac_latency(s->hooks.ctx, ms)
                  : -1;
    if (got < 0) {
        show_toast(s, TR(STR_SET_USBDAC_LAT_ERR));
        return;
    }
    if (s->pg.usb.dac_latency.value)
        lv_label_set_text_fmt(s->pg.usb.dac_latency.value, "%d ms", got);
    usb_dac_modal_close(s);
    char msg[64];
    snprintf(msg, sizeof(msg), TR(STR_SET_USBDAC_LAT_SET_FMT), got);
    show_toast(s, msg);
}

static void usb_dac_latency_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    usb_dac_modal_close(s);
    int current = s->hooks.get_usbdac_latency
                      ? s->hooks.get_usbdac_latency(s->hooks.ctx)
                      : 80;

    char label[USBDAC_LATENCY_COUNT][24];
    UiChoice choices[USBDAC_LATENCY_COUNT + 1];
    for (int i = 0; i < USBDAC_LATENCY_COUNT; i++) {
        int ms = USBDAC_LATENCY_MS[i];
        snprintf(label[i], sizeof(label[i]), "%d ms", ms);
        choices[i] = (UiChoice){ label[i],
                                 ms == current ? UI_BTN_ACCENT : UI_BTN_OUTLINE,
                                 usb_dac_pick_cb, (void *)(intptr_t)ms };
    }
    choices[USBDAC_LATENCY_COUNT] = (UiChoice){ TR(STR_CANCEL), UI_BTN_OUTLINE,
                                                usb_dac_modal_scrim_cb, NULL };
    s->usb_dac_modal = ui_choice_open(
        s->overlay, s->fonts, TR(STR_SET_USBDAC_LATENCY),
        TR(STR_SET_USBDAC_LAT_SUB), choices, USBDAC_LATENCY_COUNT + 1,
        usb_dac_modal_scrim_cb, s);
}

void build_usb_dac(SettingsUI *s) {
    int y = 0;
    s->pg.usb.dac_version = add_row(s, &y, NULL,
                                 TR(STR_SET_USBDAC_UAC_VER),
                                 NULL,
                                 "UAC2", 0, NULL, NULL);

    int ms = s->hooks.get_usbdac_latency
                 ? s->hooks.get_usbdac_latency(s->hooks.ctx)
                 : 80;
    char value[32];
    snprintf(value, sizeof(value), "%d ms", ms);
    s->pg.usb.dac_latency = add_row(s, &y, NULL,
                                 TR(STR_SET_USBDAC_BUF_LAT),
                                 NULL, value, 1,
                                 usb_dac_latency_cb, s);
}

#define STAT_H 112

static lv_obj_t *stat_card(SettingsUI *s, int y, const char *title,
                           const char *hint, lv_color_t color,
                           lv_obj_t **size_out) {
    lv_obj_t *card = ui_card(s->host, UI_MARGIN, y, UI_SCREEN_W - 2 * UI_MARGIN, STAT_H);

    lv_obj_t *t = ui_label_new(card, title, s->fonts->text_base, C_MUTED, 24, 10);
    (void)t;
    lv_obj_t *n = ui_label_new(card, "0", s->fonts->text_xl, color, 24, 38);
    lv_obj_set_width(n, 180);
    lv_obj_t *u = ui_label_new(card, TR(STR_SET_STATS_UNIT_TRACKS), s->fonts->text_base, C_DIM, 120, 70);
    (void)u;
    if (hint) {
        lv_obj_t *h = ui_label_new(card, hint, s->fonts->text_base, C_DIM, 208, 46);
        ui_label_dot(h, 200, 28, LV_TEXT_ALIGN_RIGHT);
    }
    if (size_out) {
        lv_obj_t *sz = ui_label_new(card, "", s->fonts->text_xs, C_DIM, 208, 78);
        ui_label_dot(sz, 200, 28, LV_TEXT_ALIGN_RIGHT);
        *size_out = sz;
    }
    return n;
}

void build_stats(SettingsUI *s) {
    SettingsStatus *st = &s->status;
    s->pg.stats.internal = stat_card(s, UI_GAP, TR(STR_INTERNAL_STORAGE), NULL, C_ACCENT,
                                  &s->pg.stats.internal_size);
    s->pg.stats.sd = stat_card(s, UI_GAP + STAT_H + UI_GAP, TR(STR_SD_CARD), NULL, C_TEXT,
                            &s->pg.stats.sd_size);
    s->pg.stats.total = stat_card(s, UI_GAP + 2 * (STAT_H + UI_GAP), TR(STR_SET_STATS_TOTAL), NULL, C_STRONG,
                               &s->pg.stats.total_size);

    char hint[320];
    snprintf(hint, sizeof(hint),
             TR(STR_SET_STATS_HINT_FMT),
             st->scanning ? TR(STR_SET_STOR_BG_SCANNING)
                          : (st->scan_total ? TR(STR_SET_STOR_IDLE)
                                            : TR(STR_SET_STOR_NEVER_SCANNED)),
             st->db_path[0] ? st->db_path : music_db_path());
    s->pg.stats.hint = ui_label_new(s->host, hint, s->fonts->text_sm, C_DIM, UI_MARGIN,
                                     UI_MARGIN + 3 * (STAT_H + UI_GAP));
    lv_obj_set_width(s->pg.stats.hint, 432);
    lv_obj_set_style_text_line_space(s->pg.stats.hint, 8, 0);
}

static void rebuild_cancel_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    back_cb(e);
}

static void rebuild_confirm_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    if (!s->hooks.rebuild_db) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return;
    }
    int rc = s->hooks.rebuild_db(s->hooks.ctx);
    if (rc == 1) {
        show_toast(s, TR(STR_SET_REBUILD_STARTED));
        back_cb(e);
    } else if (rc == 0) {
        show_toast(s, TR(STR_SET_REBUILD_BUSY));
    } else {
        show_toast(s, TR(STR_SET_REBUILD_ERR));
    }
}

void build_rebuild(SettingsUI *s) {
    lv_obj_t *icon = ui_label_new(s->host, LV_SYMBOL_WARNING,
                               ui_icon(40), C_WARN, 24, 28);
    (void)icon;

    lv_obj_t *body = ui_label_new(s->host,
        TR(STR_SET_REBUILD_BODY),
        s->fonts->text_base, C_TEXT, 24, 96);
    lv_obj_set_size(body, 432, 220);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(body, 8, 0);

    int button_y = UI_BODY_H - UI_BUTTON_H - UI_MARGIN;
    int w = (UI_SCREEN_W - 2 * UI_MARGIN - UI_GAP) / 2;
    ui_button(s->host, UI_MARGIN, button_y, w, UI_BUTTON_H, TR(STR_CANCEL),
              s->fonts->text_md, UI_BTN_OUTLINE, rebuild_cancel_cb, s);
    ui_button(s->host, UI_MARGIN + w + UI_GAP, button_y, w, UI_BUTTON_H,
              TR(STR_SET_REBUILD_CONFIRM), s->fonts->text_md, UI_BTN_DANGER,
              rebuild_confirm_cb, s);
}

void refresh_storage(SettingsUI *s) {
    SettingsStatus *st = &s->status;
    int total = st->internal_tracks + st->sd_tracks;
    char buf[96];

    if (s->pg.storage.auto_switch && s->hooks.get_auto_mount && !s->pg.storage.auto_updating) {
        int on = s->hooks.get_auto_mount(s->hooks.ctx) != 0;
        int checked = lv_obj_has_state(s->pg.storage.auto_switch, LV_STATE_CHECKED);
        if (on != checked) {
            s->pg.storage.auto_updating = 1;
            lv_obj_set_state(s->pg.storage.auto_switch, LV_STATE_CHECKED, on);
            s->pg.storage.auto_updating = 0;
        }
    }

    if (s->pg.storage.stats.value) {
        snprintf(buf, sizeof(buf), TR(STR_SET_TRACKS_FMT), total);
        lv_label_set_text(s->pg.storage.stats.value, buf);
    }
    if (s->pg.storage.scan.value) {
        if (st->scanning)
            snprintf(buf, sizeof(buf), "%d / %d", st->scan_done, st->scan_total);
        else
            snprintf(buf, sizeof(buf), "%s",
                     TR(st->scan_total ? STR_SET_STOR_IDLE : STR_SET_STOR_UNSCANNED));
        lv_label_set_text(s->pg.storage.scan.value, buf);
    }
    if (s->pg.storage.scan.sub) {
        lv_label_set_text(s->pg.storage.scan.sub,
                          TR(st->scanning ? STR_SET_STOR_SCAN_SUB_ACTIVE
                                          : STR_SET_STOR_SCAN_SUB_IDLE));
    }
    if (s->pg.storage.scan.bar) {
        ui_row_show_meter(&s->pg.storage.scan, st->scanning);
        if (st->scanning) {
            int v = st->scan_total > 0 ? st->scan_done * 1000 / st->scan_total : 0;
            if (v < 0) v = 0;
            if (v > 1000) v = 1000;
            lv_bar_set_value(s->pg.storage.scan.bar, v, LV_ANIM_OFF);
        }
    }
    if (s->pg.storage.internal.value) {
        char usage[64];
        format_usage(usage, sizeof(usage), st->internal_used,
                     st->internal_total);
        capacity_set(&s->pg.storage.internal, usage, st->internal_used,
                     st->internal_total);
    }
    if (s->pg.storage.sd_size.value) {
        char usage[64];
        if (st->sd_mounted) {
            format_usage(usage, sizeof(usage), st->sd_used, st->sd_total);
        } else {
            snprintf(usage, sizeof(usage), "%s", TR(STR_SET_STOR_UNMOUNTED));
        }
        capacity_set(&s->pg.storage.sd_size, usage, st->sd_used,
                     st->sd_mounted ? st->sd_total : 0);
    }
    if (s->pg.storage.sd.title) {
        lv_label_set_text(s->pg.storage.sd.title,
                          TR(st->sd_mounted ? STR_SET_STOR_UNMOUNT_SD
                                            : STR_SET_STOR_MOUNT_SD));
        lv_label_set_text(s->pg.storage.sd.value,
                          TR(st->sd_mounted ? STR_SET_STOR_MOUNTED
                                            : STR_SET_STOR_UNMOUNTED));
    }

}

void refresh_stats(SettingsUI *s) {
    SettingsStatus *st = &s->status;
    int total = st->internal_tracks + st->sd_tracks;

    if (s->pg.stats.internal)
        lv_label_set_text_fmt(s->pg.stats.internal, "%d", st->internal_tracks);
    if (s->pg.stats.sd)
        lv_label_set_text_fmt(s->pg.stats.sd, "%d", st->sd_tracks);
    if (s->pg.stats.total)
        lv_label_set_text_fmt(s->pg.stats.total, "%d", total);
    if (s->pg.stats.internal_size) {
        char usage[64];
        format_usage(usage, sizeof(usage), st->internal_used,
                     st->internal_total);
        lv_label_set_text(s->pg.stats.internal_size, usage);
    }
    if (s->pg.stats.sd_size) {
        char usage[64];
        if (st->sd_mounted)
            format_usage(usage, sizeof(usage), st->sd_used, st->sd_total);
        else
            snprintf(usage, sizeof(usage), "%s", TR(STR_SET_STOR_UNMOUNTED));
        lv_label_set_text(s->pg.stats.sd_size, usage);
    }
    if (s->pg.stats.total_size) {
        char usage[64];
        format_usage(usage, sizeof(usage),
                     st->internal_used + (st->sd_mounted ? st->sd_used : 0),
                     st->internal_total + (st->sd_mounted ? st->sd_total : 0));
        lv_label_set_text(s->pg.stats.total_size, usage);
    }
    if (s->pg.stats.hint) {
        lv_label_set_text_fmt(s->pg.stats.hint,
                              TR(STR_SET_STATS_HINT_FMT),
                              st->scanning ? TR(STR_SET_STOR_BG_SCANNING)
                                           : (st->scan_total ? TR(STR_SET_STOR_IDLE)
                                                             : TR(STR_SET_STOR_NEVER_SCANNED)),
                              st->db_path[0] ? st->db_path : music_db_path());
    }
}

void refresh_usb(SettingsUI *s) {
    if (!s) return;
    if (s->pg.usb.switch_) {
        int on = s->status.adbd_running ? 1 : 0;
        if (lv_obj_has_state(s->pg.usb.switch_, LV_STATE_CHECKED) != on) {
            s->pg.usb.updating = 1;
            lv_obj_set_state(s->pg.usb.switch_, LV_STATE_CHECKED, on);
            s->pg.usb.updating = 0;
        }
    }

    SettingsStatus *st = &s->status;
    if (s->ums_modal) ui_storage_ums_tick();
    if (s->pg.storage.ums.row) {
        const char *value;
        if (st->ums_active)
            value = TR(STR_ENABLED);
        else if (!st->ums_supported)
            value = TR(STR_SET_NA);
        else if (!st->usb_present)
            value = TR(STR_SET_USB_NOT_CONN);
        else if (!st->sd_present)
            value = TR(STR_SET_STOR_NO_SD);
        else
            value = TR(STR_SET_STOR_UMS_READY);
        int disabled = !st->ums_active &&
                       (!st->usb_present || !st->sd_present ||
                        !st->ums_supported);
        lv_label_set_text(s->pg.storage.ums.value, value);
        ui_row_set_dim(&s->pg.storage.ums, disabled);
        if (st->ums_active)
            lv_obj_set_style_text_color(s->pg.storage.ums.value, C_ACCENT, 0);
        lv_obj_set_state(s->pg.storage.ums.row, LV_STATE_DISABLED, disabled);
    }
    if (s->ums_starting && st->ums_active) {
        s->ums_starting = 0;
        show_toast(s, TR(STR_SET_STOR_UMS_SHARED));
    } else if (s->ums_starting && lv_tick_elaps(s->ums_modal_ms) > UMS_START_MS) {
        settings_ums_close_modal(s);
        show_toast(s, TR(STR_SET_STOR_UMS_START_ERR));
        ums_ended(s);
        return;
    }
    if (s->ums_modal && !s->ums_preview && !st->ums_active && !s->ums_starting) {
        settings_ums_close_modal(s);
        ums_ended(s);
        return;
    }
    /* A cable pull leaves the card unmounted; put the player back into its
     * normal adb + SD state instead of waiting for a button on a dead link. */
    if (s->ums_modal && !s->ums_preview && !st->usb_present &&
        lv_tick_get() - s->ums_modal_ms > 5000) {
        if (s->hooks.ums_stop) (void)s->hooks.ums_stop(s->hooks.ctx);
        settings_ums_close_modal(s);
        show_toast(s, TR(STR_SET_STOR_UMS_UNPLUGGED));
        ums_ended(s);
    }
}
