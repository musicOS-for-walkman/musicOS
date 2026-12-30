#include "frontends/lvgl/settings/internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef MUSICOS_HOST
/* The desktop has no BlueZ and no MTK stack, so --state settings-bluetooth-*
 * selects a deterministic preview state instead of driving a backend.  This is
 * the only host-specific part of the page: it feeds bt_preview_status() below,
 * and the rendering code is shared with the device. */
int bt_view_from_name(const char *name) {
    const char *p = NULL;
    if (name) {
        p = strstr(name, "bluetooth-");
        if (p) p += 10;
        else {
            p = strstr(name, "bt-");
            if (p) p += 3;
        }
    }
    if (!p || !p[0]) return BT_VIEW_CONNECTED;
    if (!strcmp(p, "off")) return BT_VIEW_OFF;
    if (!strcmp(p, "ready")) return BT_VIEW_READY;
    if (!strcmp(p, "scanning")) return BT_VIEW_SCANNING;
    if (!strcmp(p, "pairing")) return BT_VIEW_PAIRING;
    if (!strcmp(p, "connected")) return BT_VIEW_CONNECTED;
    if (!strcmp(p, "details")) return BT_VIEW_DETAILS;
    if (!strcmp(p, "error")) return BT_VIEW_ERROR;
    return BT_VIEW_CONNECTED;
}
#endif

/* Device-side Bluetooth page.  It is driven by SettingsBtStatus (filled by
 * bt_backend_snapshot) and only queues non-blocking actions; settings_ui_tick
 * rebuilds when the snapshot changes. */

lv_obj_t *bt_live_card(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = ui_obj_new(parent, x, y, w, h);
    lv_obj_set_style_bg_color(o, C_ELEV, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, 16, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, C_LINE, 0);
    lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
    return o;
}

lv_obj_t *bt_live_button(SettingsUI *s, lv_obj_t *parent, int x, int y,
                         int w, int h, const char *text, int filled,
                         lv_event_cb_t cb, void *user) {
    lv_obj_t *b = ui_obj_new(parent, x, y, w, h);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(b);
    lv_obj_set_style_radius(b, 14, 0);
    if (filled) {
        lv_obj_set_style_bg_color(b, C_ACCENT, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        ui_style_pressed(b, C_ACCENT_HI);
    } else {
        lv_obj_set_style_bg_color(b, C_ELEV, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_set_style_border_color(b, C_LINE, 0);
        lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
        ui_style_pressed(b, C_HOVER);
    }
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *l = ui_label_new(b, text, s->fonts->text_sm,
                            filled ? C_BG : C_TEXT, 0, 0);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *live_headphone(lv_obj_t *parent, int x, int y, int size,
                                lv_color_t color) {
    lv_obj_t *box = ui_obj_new(parent, x, y, size, size);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(box, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    int sw = size >= 30 ? 3 : 2;
    int ad = size - 2;
    int ew = size / 4;
    int eh = (size * 42 + 50) / 100;
    int vis_h = ad / 2 - 2 + eh;
    int ax = (size - ad) / 2;
    int ay = (size - vis_h) / 2;
    lv_obj_t *arc = lv_arc_create(box);
    lv_obj_set_pos(arc, ax, ay);
    lv_obj_set_size(arc, ad, ad);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(arc, 0, 0);
    lv_obj_set_style_pad_all(arc, 0, 0);
    lv_obj_set_style_arc_width(arc, sw, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, color, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, sw, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, color, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_arc_set_bg_angles(arc, 180, 360);
    lv_arc_set_angles(arc, 180, 360);
    lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    int cy = ay + ad / 2 - 2;
    lv_obj_t *l = ui_obj_new(box, ax, cy, ew, eh);
    lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(l, color, 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(l, ew / 2, 0);
    lv_obj_t *r = ui_obj_new(box, ax + ad - ew, cy, ew, eh);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(r, color, 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(r, ew / 2, 0);
    return box;
}

static void live_headphone_set_color(lv_obj_t *box, lv_color_t color) {
    if (!box) return;
    lv_obj_t *arc = lv_obj_get_child(box, 0);
    lv_obj_t *l = lv_obj_get_child(box, 1);
    lv_obj_t *r = lv_obj_get_child(box, 2);
    if (arc) {
        lv_obj_set_style_arc_color(arc, color, LV_PART_MAIN);
        lv_obj_set_style_arc_color(arc, color, LV_PART_INDICATOR);
    }
    if (l) lv_obj_set_style_bg_color(l, color, 0);
    if (r) lv_obj_set_style_bg_color(r, color, 0);
}

static void live_headphone_badge(lv_obj_t *parent, int x, int y,
                                 int box_size, int icon_size,
                                 lv_color_t color) {
    lv_obj_t *badge = ui_obj_new(parent, x, y, box_size, box_size);
    lv_obj_clear_flag(badge, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(badge, C_HOVER, 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    int pad = (box_size - icon_size) / 2;
    live_headphone(badge, pad, pad, icon_size, color);
}

static void live_source_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (s->hooks.bt_start && s->hooks.bt_start(s->hooks.ctx) >= 0) {
        s->bt.initializing = 1;
        s->bt_error_dismissed = 0;
        settings_build_page(s);
    } else {
        show_toast(s, TR(STR_BT_BACKEND_NA));
    }
}

void bt_live_sink_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (s->hooks.open_btsink) s->hooks.open_btsink(s->hooks.ctx);
    else show_toast(s, TR(STR_BT_SINK_NOT_READY));
}

static void live_scan_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    /* The backend's scan command owns the worker for its whole inquiry window,
     * so "stop" is a cancel flag rather than a queued StopDiscovery.  The
     * snapshot catches up on the next 1 s tick. */
    if (s->bt.scanning) {
        if (s->hooks.bt_scan_stop && s->hooks.bt_scan_stop(s->hooks.ctx) >= 0)
            show_toast(s, TR(STR_BT_STOPPING_SCAN));
        else
            show_toast(s, TR(STR_BT_SCAN_ENDED));
        return;
    }
    if (s->hooks.bt_scan && s->hooks.bt_scan(s->hooks.ctx) >= 0) {
        s->bt.scanning = 1;
        s->bt_error_dismissed = 0;
        settings_build_page(s);
    } else {
        show_toast(s, TR(STR_BT_SCAN_START_ERR));
    }
}

static int bt_addr_is_paired(const SettingsUI *s, const char *addr) {
    if (!s || !addr || !addr[0]) return 0;
    for (int i = 0; i < s->bt.device_count; i++)
        if (!strcmp(s->bt.devices[i].address, addr))
            return s->bt.devices[i].paired ? 1 : 0;
    return 0;
}

static void live_row_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    const char *addr = (const char *)lv_obj_get_user_data(row);
    if (!addr || !addr[0]) return;
    int paired = 0;
    snprintf(s->bt_last_addr, sizeof(s->bt_last_addr), "%s", addr);
    for (int i = 0; i < s->bt.device_count; i++)
        if (!strcmp(s->bt.devices[i].address, addr)) {
            snprintf(s->bt_pair_name, sizeof(s->bt_pair_name), "%s",
                     s->bt.devices[i].name);
            paired = s->bt.devices[i].paired ? 1 : 0;
            break;
        }
    if (s->bt.connected && !strcmp(addr, s->bt.current)) {
        s->bt_details = 1;
        settings_build_page(s);
        return;
    }
    int (*act)(void *, const char *) =
        (paired && s->hooks.bt_connect) ? s->hooks.bt_connect : s->hooks.bt_pair;
    if (act && act(s->hooks.ctx, addr) >= 0) {
        s->bt.error[0] = 0;
        s->bt.pairing = paired ? 0 : 1;
        s->bt.connecting = paired ? 1 : 0;
        s->bt_modal_dismissed = 0;
        s->bt_error_dismissed = 0;
        settings_build_page(s);
    } else {
        show_toast(s, TR(paired ? STR_BT_CONNECT_START_ERR
                                : STR_BT_PAIR_START_ERR));
    }
}

static void live_disconnect_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (s->hooks.bt_disconnect) s->hooks.bt_disconnect(s->hooks.ctx);
    s->bt.connected = 0;
    s->bt_details = 0;
    settings_build_page(s);
}

static void live_details_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    s->bt_details = !s->bt_details;
    settings_build_page(s);
}

static void live_modal_close_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    s->bt.pairing = 0;
    s->bt.connecting = 0;
    s->bt_modal_dismissed = 1;
    settings_build_page(s);
}

static void live_error_close_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    s->bt.error[0] = 0;
    s->bt_error_dismissed = 1;
    settings_build_page(s);
}

static void live_retry_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    int paired = bt_addr_is_paired(s, s->bt_last_addr);
    int (*act)(void *, const char *) =
        (paired && s->hooks.bt_connect) ? s->hooks.bt_connect : s->hooks.bt_pair;
    if (act && s->bt_last_addr[0] && act(s->hooks.ctx, s->bt_last_addr) >= 0) {
        s->bt.error[0] = 0;
        s->bt.pairing = paired ? 0 : 1;
        s->bt.connecting = paired ? 1 : 0;
        s->bt_modal_dismissed = 0;
        s->bt_error_dismissed = 0;
    } else {
        show_toast(s, TR(STR_BT_RETRY_ERR));
    }
    settings_build_page(s);
}

static void live_details_panel(SettingsUI *s) {
    lv_obj_t *sheet = s->bt_sheet = ui_obj_new(s->overlay, 0, UI_FROM_BOTTOM(452), UI_SCREEN_W, 452);
    lv_obj_set_style_bg_color(sheet, C_ELEV, 0);
    lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(sheet, 18, 0);
    lv_obj_set_style_border_width(sheet, 1, 0);
    lv_obj_set_style_border_color(sheet, C_LINE, 0);
    lv_obj_set_style_border_opa(sheet, LV_OPA_COVER, 0);

    lv_obj_t *handle = ui_obj_new(sheet, 222, 10, 36, 4);
    lv_obj_set_style_bg_color(handle, C_TRACK, 0);
    lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(handle, LV_RADIUS_CIRCLE, 0);
    ui_label_new(sheet, TR(STR_BT_CONN_DETAILS), s->fonts->text_lg, C_STRONG, 24, 28);
    ui_label_new(sheet, s->bt.current_name[0] ? s->bt.current_name : TR(STR_BT_DEVICE_FALLBACK),
              s->fonts->text_sm, C_DIM, 24, 62);
    ui_label_new(sheet, TR(STR_BT_AUDIO_CODEC), s->fonts->text_base, C_DIM, 24, 100);
    ui_label_new(sheet, s->bt.codec[0] ? s->bt.codec : "SBC",
              s->fonts->text_base, C_TEXT, 220, 100);
    ui_label_new(sheet, TR(STR_BT_SAMPLE_RATE), s->fonts->text_base, C_DIM, 24, 136);
    lv_obj_t *rate = ui_label_new(sheet, "", s->fonts->text_base, C_TEXT, 220, 136);
    lv_label_set_text_fmt(rate, "%d Hz", s->bt.sample_rate ? s->bt.sample_rate : 44100);
    ui_label_new(sheet, TR(STR_BT_LATENCY), s->fonts->text_base, C_DIM, 24, 172);
    lv_obj_t *delay = ui_label_new(sheet, "", s->fonts->text_base, C_TEXT, 220, 172);
    lv_label_set_text_fmt(delay, TR(STR_BT_DELAY_FMT), s->bt.delay_ms);
    s->pg.bt.details_rate = rate;
    s->pg.bt.details_delay = delay;
    bt_live_button(s, sheet, 24, 330, 204, 44, TR(STR_BT_DISCONNECT_BTN), 0,
                   live_disconnect_cb, s);
    bt_live_button(s, sheet, 252, 330, 204, 44, TR(STR_BT_DONE), 1,
                   live_details_cb, s);
}

/* ---- pair page: built once, then updated in place (REF-12) ----------
 *
 * Scanning adds/removes device rows and flips status text every second.  The
 * old tick rebuilt the whole page for that, which reset the scroll position
 * and silently closed the pairing modal / details sheet mid-interaction.  The
 * builders below are shared by build_bt_pair() and refresh_bt(): the first
 * call creates the widgets, a refresh edits text, shows/hides the optional
 * cards and adds or deletes device rows, and the body keeps its scroll offset.
 */

static const char *bt_dev_state(const SettingsBtDevice *d) {
    return d->connected ? TR(STR_CONNECTED)
         : (d->paired ? TR(STR_BT_PAIRED) : TR(STR_BT_NEW_DEVICE));
}

static void bt_err_card_make(SettingsUI *s, lv_obj_t *body) {
    char err_buf[256];
    lv_obj_t *err = bt_live_card(body, 24, 124, 432, 82);
    ui_label_new(err, TR(STR_BT_CONN_FAILED), s->fonts->text_base, C_WARN, 16, 12);
    lv_obj_t *txt = ui_label_new(err, i18n_localize(s->bt.error, err_buf, sizeof(err_buf)),
                                 s->fonts->text_xs, C_DIM, 16, 40);
    ui_label_dot(txt, 212, 24, LV_TEXT_ALIGN_LEFT);
    bt_live_button(s, err, 326, 20, 90, 40, TR(STR_RETRY), 1, live_retry_cb, s);
    bt_live_button(s, err, 238, 20, 80, 40, TR(STR_CLOSE), 0, live_error_close_cb, s);
    s->pg.bt.err_card = err;
    s->pg.bt.err_text = txt;
}

static void bt_err_card_drop(SettingsUI *s) {
    if (s->pg.bt.err_card) lv_obj_delete(s->pg.bt.err_card);
    s->pg.bt.err_card = NULL;
    s->pg.bt.err_text = NULL;
}

static void bt_conn_card_make(SettingsUI *s, lv_obj_t *body) {
    lv_obj_t *card = bt_live_card(body, 24, 124, 432, 160);
    live_headphone_badge(card, 18, 20, 48, 28, C_ACCENT);
    lv_obj_t *n = ui_label_new(card,
        s->bt.current_name[0] ? s->bt.current_name : TR(STR_BT_DEVICE_FALLBACK),
        s->fonts->text_lg, C_STRONG, 82, 18);
    ui_label_dot(n, 332, 31, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *line = ui_label_new(card, "", s->fonts->text_sm, C_DIM, 82, 51);
    lv_label_set_text_fmt(line, TR(STR_BT_A2DP_SOURCE_FMT),
        s->bt.codec[0] ? s->bt.codec : "SBC",
        s->bt.sample_rate ? s->bt.sample_rate : 44100);
    ui_label_dot(line, 332, 24, LV_TEXT_ALIGN_LEFT);
    bt_live_button(s, card, 18, 94, 192, 50, TR(STR_DISCONNECT), 0,
                   live_disconnect_cb, s);
    bt_live_button(s, card, 222, 94, 192, 50, TR(STR_BT_DETAILS_BTN), 0,
                   live_details_cb, s);
    s->pg.bt.conn_card = card;
    s->pg.bt.conn_name = n;
    s->pg.bt.conn_line = line;
}

static void bt_conn_card_drop(SettingsUI *s) {
    if (s->pg.bt.conn_card) lv_obj_delete(s->pg.bt.conn_card);
    s->pg.bt.conn_card = NULL;
    s->pg.bt.conn_name = NULL;
    s->pg.bt.conn_line = NULL;
}

static int bt_dev_is_source_target(const SettingsBtDevice *d) {
    /* Hide pure A2DP-source-only peers (phones/PCs) from transmitter lists. */
    return !(d->a2dp_source && !d->a2dp_sink);
}

static void bt_dev_row_make(SettingsUI *s, lv_obj_t *body, int slot,
                            SettingsBtDevice *d) {
    lv_obj_t *row = ui_obj_new(body, 0, 0, UI_SCREEN_W, 84);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(row);
    ui_style_pressed(row, C_HOVER);
    lv_obj_set_user_data(row, d->address);
    lv_obj_add_event_cb(row, live_row_cb, LV_EVENT_CLICKED, s);
    lv_obj_t *icon = live_headphone(row, 24, 30, 24,
                                    d->connected ? C_ACCENT : C_DIM);
    lv_obj_t *n = ui_label_new(row, d->name, s->fonts->text_base,
                               d->connected ? C_STRONG : C_TEXT, 64, 29);
    ui_label_dot(n, 246, 26, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *st = ui_label_new(row, bt_dev_state(d), s->fonts->text_xs,
                                d->connected ? C_ACCENT : C_MUTED, 316, 31);
    ui_label_dot(st, 112, 22, LV_TEXT_ALIGN_RIGHT);
    ui_label_new(row, LV_SYMBOL_RIGHT, ui_icon(24), C_CHEVRON, 440, 30);
    lv_obj_t *line = ui_obj_new(row, 64, 83, 392, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    s->pg.bt.dev[slot].row = row;
    s->pg.bt.dev[slot].icon = icon;
    s->pg.bt.dev[slot].name = n;
    s->pg.bt.dev[slot].state = st;
}

static void bt_dev_row_update(SettingsUI *s, int slot, SettingsBtDevice *d) {
    lv_obj_t *row = s->pg.bt.dev[slot].row;
    if (!row) return;
    lv_obj_set_user_data(row, d->address);
    live_headphone_set_color(s->pg.bt.dev[slot].icon,
                             d->connected ? C_ACCENT : C_DIM);
    if (s->pg.bt.dev[slot].name) {
        lv_label_set_text(s->pg.bt.dev[slot].name, d->name);
        lv_obj_set_style_text_color(s->pg.bt.dev[slot].name,
                                    d->connected ? C_STRONG : C_TEXT, 0);
    }
    if (s->pg.bt.dev[slot].state) {
        lv_label_set_text(s->pg.bt.dev[slot].state, bt_dev_state(d));
        lv_obj_set_style_text_color(s->pg.bt.dev[slot].state,
                                    d->connected ? C_ACCENT : C_MUTED, 0);
    }
}

/* Recompute the vertical stack after cards/rows appeared or disappeared. */
static void bt_pair_layout(SettingsUI *s) {
    int err = s->bt.error[0] && !s->bt_error_dismissed;
    int conn = s->bt.connected;
    int y = 124;
    if (err) y = 222;
    if (conn) {
        if (s->pg.bt.conn_card) lv_obj_set_pos(s->pg.bt.conn_card, 24, y);
        y += 176;
    }
    if (s->pg.bt.dev_section) lv_obj_set_pos(s->pg.bt.dev_section, 24, y);
    y += 40;
    if (s->pg.bt.dev_empty)
        lv_obj_set_pos(s->pg.bt.dev_empty, 24, y);
    for (int i = 0; i < s->pg.bt.dev_count; i++)
        if (s->pg.bt.dev[i].row) {
            lv_obj_set_pos(s->pg.bt.dev[i].row, 0, y);
            y += 84;
        }
}

static void bt_pair_modal_make(SettingsUI *s) {
    lv_obj_t *ov = s->bt_modal = ui_obj_new(s->overlay, 0, 0, UI_SCREEN_W,
                                            UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_t *panel = bt_live_card(ov, 60, 220 + UI_PANEL_EXTRA / 2, 360, 260);
    live_headphone_badge(panel, 152, 24, 56, 32, C_ACCENT);
    /* The page used to build this modal twice, and the second copy - the
     * one drawn on top - was the centred one.  Keep one block, centred,
     * with the pairing target name preferred over the connected one. */
    lv_obj_t *t = ui_label_new(panel,
                               s->bt.pairing ? TR(STR_BT_PAIRING)
                                             : TR(STR_BT_CONNECTING),
                               s->fonts->text_lg, C_STRONG, 0, 96);
    lv_obj_set_width(t, 360);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    const char *who = s->bt_pair_name[0] ? s->bt_pair_name
                    : (s->bt.current_name[0] ? s->bt.current_name
                                             : TR(STR_BT_DEVICE_FALLBACK));
    lv_obj_t *dn = ui_label_new(panel, who, s->fonts->text_base, C_TEXT, 24,
                                134);
    ui_label_dot(dn, 312, 28, LV_TEXT_ALIGN_CENTER);
    bt_live_button(s, panel, 24, 196, 312, 44, TR(STR_CLOSE), 0,
                   live_modal_close_cb, s);
    s->pg.bt.pair_modal_title = t;
    s->pg.bt.pair_modal_name = dn;
}

void build_bt_pair(SettingsUI *s) {
    if (!s->bt.available && !s->bt.initializing) {
        lv_obj_t *icon = ui_obj_new(s->host, 200, 116, 80, 80);
        lv_obj_set_style_radius(icon, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(icon, C_ELEV, 0);
        lv_obj_set_style_bg_opa(icon, LV_OPA_COVER, 0);
        lv_obj_t *il = ui_label_new(icon, LV_SYMBOL_BLUETOOTH,
                                 ui_icon(40), C_DIM, 0, 0);
        lv_obj_center(il);
        lv_obj_t *title = ui_label_new(s->host, TR(STR_BT_IS_OFF), s->fonts->text_lg,
                                    C_STRONG, 0, 226);
        lv_obj_set_width(title, UI_SCREEN_W);
        lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_t *body = ui_label_new(s->host, TR(STR_BT_CHOOSE_MODE),
            s->fonts->text_sm, C_DIM, 60, 272);
        lv_obj_set_width(body, 360);
        lv_obj_set_style_text_align(body, LV_TEXT_ALIGN_CENTER, 0);
        bt_live_button(s, s->host, 24, 344, 204, 52, TR(STR_BT_START_SOURCE), 1,
                       live_source_cb, s);
        bt_live_button(s, s->host, 252, 344, 204, 52, TR(STR_BT_START_SINK), 0,
                       bt_live_sink_cb, s);
        return;
    }

    lv_obj_t *body = ui_obj_new(s->host, 0, 0, UI_SCREEN_W, UI_BODY_H - 84);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_bottom(body, 16, 0);
    s->pg.bt.pair_body = body;

    lv_obj_t *adapter = bt_live_card(body, 24, 12, 432, 96);
    live_headphone_badge(adapter, 18, 24, 48, 28, C_ACCENT);
    s->pg.bt.adapter_title = ui_label_new(adapter, TR(STR_BT_IS_ON),
                                          s->fonts->text_base, C_STRONG,
                                          82, 22);
    ui_label_dot(s->pg.bt.adapter_title, 332, 26, LV_TEXT_ALIGN_LEFT);
    s->pg.bt.adapter_sub = ui_label_new(adapter, TR(STR_BT_ADAPTER_SUB),
                                        s->fonts->text_sm, C_DIM, 82, 52);
    ui_label_dot(s->pg.bt.adapter_sub, 332, 24, LV_TEXT_ALIGN_LEFT);

    if (s->bt.initializing) {
        s->pg.bt.init_label = ui_label_new(body, TR(STR_BT_INITIALIZING),
                                           s->fonts->text_base, C_TEXT,
                                           24, 140);
        return;
    }

    if (s->bt.error[0] && !s->bt_error_dismissed) bt_err_card_make(s, body);
    if (s->bt.connected) bt_conn_card_make(s, body);

    {
        s->pg.bt.dev_section = ui_label_new(body, TR(STR_BT_AVAIL_DEVICES),
                                            s->fonts->text_sm, C_DIM, 24, 0);
        int shown = 0;
        for (int i = 0; i < s->bt.device_count && shown < SETTINGS_BT_MAX; i++) {
            if (!bt_dev_is_source_target(&s->bt.devices[i])) continue;
            bt_dev_row_make(s, body, shown, &s->bt.devices[i]);
            shown++;
        }
        if (shown == 0)
            s->pg.bt.dev_empty = ui_label_new(body, TR(STR_BT_NO_DEVICES),
                                              s->fonts->text_xs, C_DIM,
                                              24, 0);
        s->pg.bt.dev_count = shown;
    }

    lv_obj_t *scan = bt_live_button(s, s->host, 24, UI_BODY_H - 72, 432, 52,
                                    s->bt.scanning ? TR(STR_BT_STOP_SCAN) : TR(STR_BT_SCAN_NEARBY),
                                    0, live_scan_cb, s);
    s->pg.bt.scan_btn = scan;
    s->pg.bt.scan_label = lv_obj_get_child(scan, 0);

    if ((s->bt.pairing || s->bt.connecting) && !s->bt_modal_dismissed)
        bt_pair_modal_make(s);
    if (s->bt_details) live_details_panel(s);

    bt_pair_layout(s);
}

/* 1 Hz in-place refresh (REF-12): text, cards and device rows only. */

void refresh_bt(SettingsUI *s) {
    if (!s) return;
    if (s->page == PAGE_BLUETOOTH) {
        if (s->pg.bt.power_switch) {
            s->pg.bt.power_updating = 1;
            lv_obj_set_state(s->pg.bt.power_switch, LV_STATE_CHECKED,
                             bt_power_display_on(s) ? true : false);
            s->pg.bt.power_updating = 0;
        }
        /* build_bluetooth() passes the power state as the row subtitle
         * (there is no right-hand value); updating `.value` left the text
         * stale after the switch synced from a later status poll. */
        if (s->pg.bt.menu_power.sub)
            lv_label_set_text(s->pg.bt.menu_power.sub,
                              bt_power_display_text(s));
        if (s->pg.bt.menu_auto.value)
            lv_label_set_text(s->pg.bt.menu_auto.value,
                              bt_auto_off_label(s->bt.auto_off_s));
        return;
    }
    if (s->page != PAGE_BT_PAIR) {
        /* Source/sink/codec pages list paired devices and own no in-place
         * state worth keeping; a rebuild there is rare and safe. */
        settings_build_page(s);
        return;
    }
    if (!s->pg.bt.pair_body || s->bt.initializing) {
        /* Left the "off"/"initializing" layout: that needs the other branch. */
        settings_build_page(s);
        return;
    }
    lv_obj_t *body = s->pg.bt.pair_body;
    int scroll = lv_obj_get_scroll_y(body);

    int want_err = s->bt.error[0] && !s->bt_error_dismissed;
    if (want_err && !s->pg.bt.err_card) bt_err_card_make(s, body);
    else if (!want_err && s->pg.bt.err_card) bt_err_card_drop(s);
    else if (want_err && s->pg.bt.err_text) {
        char err_buf[256];
        lv_label_set_text(s->pg.bt.err_text,
                          i18n_localize(s->bt.error, err_buf, sizeof(err_buf)));
    }

    int want_conn = s->bt.connected;
    if (want_conn && !s->pg.bt.conn_card) bt_conn_card_make(s, body);
    else if (!want_conn && s->pg.bt.conn_card) bt_conn_card_drop(s);
    else if (want_conn) {
        if (s->pg.bt.conn_name)
            lv_label_set_text(s->pg.bt.conn_name,
                              s->bt.current_name[0] ? s->bt.current_name
                                                    : TR(STR_BT_DEVICE_FALLBACK));
        if (s->pg.bt.conn_line)
            lv_label_set_text_fmt(s->pg.bt.conn_line,
                TR(STR_BT_A2DP_SOURCE_FMT),
                s->bt.codec[0] ? s->bt.codec : "SBC",
                s->bt.sample_rate ? s->bt.sample_rate : 44100);
    }

    {
        if (!s->pg.bt.dev_section)
            s->pg.bt.dev_section = ui_label_new(body, TR(STR_BT_AVAIL_DEVICES),
                                                s->fonts->text_sm, C_DIM,
                                                24, 0);
        int want = 0;
        for (int i = 0; i < s->bt.device_count && want < SETTINGS_BT_MAX; i++) {
            if (!bt_dev_is_source_target(&s->bt.devices[i])) continue;
            if (!s->pg.bt.dev[want].row)
                bt_dev_row_make(s, body, want, &s->bt.devices[i]);
            else
                bt_dev_row_update(s, want, &s->bt.devices[i]);
            want++;
        }
        if (want == 0 && !s->pg.bt.dev_empty)
            s->pg.bt.dev_empty = ui_label_new(body, TR(STR_BT_NO_DEVICES),
                                              s->fonts->text_xs, C_DIM,
                                              24, 0);
        else if (want > 0 && s->pg.bt.dev_empty) {
            lv_obj_delete(s->pg.bt.dev_empty);
            s->pg.bt.dev_empty = NULL;
        }
        for (int i = want; i < s->pg.bt.dev_count; i++)
            if (s->pg.bt.dev[i].row) {
                lv_obj_delete(s->pg.bt.dev[i].row);
                memset(&s->pg.bt.dev[i], 0, sizeof(s->pg.bt.dev[i]));
            }
        s->pg.bt.dev_count = want;
    }

    bt_pair_layout(s);

    if (s->pg.bt.scan_label)
        lv_label_set_text(s->pg.bt.scan_label,
                          s->bt.scanning ? TR(STR_BT_STOP_SCAN) : TR(STR_BT_SCAN_NEARBY));

    int want_pair = (s->bt.pairing || s->bt.connecting) && !s->bt_modal_dismissed;
    if (want_pair && !s->bt_modal) bt_pair_modal_make(s);
    else if (!want_pair && s->bt_modal) {
        lv_obj_delete(s->bt_modal);
        s->bt_modal = NULL;
        s->pg.bt.pair_modal_title = NULL;
        s->pg.bt.pair_modal_name = NULL;
    } else if (want_pair) {
        if (s->pg.bt.pair_modal_title)
            lv_label_set_text(s->pg.bt.pair_modal_title,
                              s->bt.pairing ? TR(STR_BT_PAIRING)
                                            : TR(STR_BT_CONNECTING));
        if (s->pg.bt.pair_modal_name) {
            const char *who = s->bt_pair_name[0] ? s->bt_pair_name
                            : (s->bt.current_name[0] ? s->bt.current_name
                                                     : TR(STR_BT_DEVICE_FALLBACK));
            lv_label_set_text(s->pg.bt.pair_modal_name, who);
        }
    }

    if (!s->bt_details && s->bt_sheet) {
        lv_obj_delete(s->bt_sheet);
        s->bt_sheet = NULL;
        s->pg.bt.details_rate = NULL;
        s->pg.bt.details_delay = NULL;
    } else if (s->bt_details && !s->bt_sheet) {
        live_details_panel(s);
    } else if (s->bt_details && s->bt_sheet) {
        if (s->pg.bt.details_rate)
            lv_label_set_text_fmt(s->pg.bt.details_rate, "%d Hz",
                s->bt.sample_rate ? s->bt.sample_rate : 44100);
        if (s->pg.bt.details_delay)
            lv_label_set_text_fmt(s->pg.bt.details_delay, TR(STR_BT_DELAY_FMT),
                                  s->bt.delay_ms);
    }

    lv_obj_scroll_to_y(body, scroll, LV_ANIM_OFF);
}

/* build_bluetooth(), build_bt_source(), build_bt_sink(), build_bt_auto_off()
 * live in page_bt_menu.c; build_bt_codec() lives in page_bt_codec.c. */

#ifdef MUSICOS_HOST
/* Deterministic stand-ins for the seven preview states the fixture renderer
 * used to draw by hand.  They feed the same build_bt_pair() the device uses,
 * so a layout change is exercised here exactly as on hardware. */
void bt_preview_status(SettingsUI *s, SettingsBtStatus *out) {
    memset(out, 0, sizeof(*out));
    memset(&s->bt_details, 0, sizeof(s->bt_details));
    switch (s->bt_view) {
    case BT_VIEW_OFF:
        out->available = 0;
        break;
    case BT_VIEW_READY:
        out->available = 1;
        out->powered = 1;
        out->device_count = 0;
        break;
    case BT_VIEW_SCANNING:
        out->available = 1;
        out->powered = 1;
        out->scanning = 1;
        out->device_count = 3;
        snprintf(out->devices[0].address, sizeof(out->devices[0].address), "AC:12:2F:00:11:01");
        snprintf(out->devices[0].name, sizeof(out->devices[0].name), "Xiaomi Buds 5 Pro");
        out->devices[0].paired = 1;
        out->devices[0].rssi = -48;
        snprintf(out->devices[1].address, sizeof(out->devices[1].address), "AC:12:2F:00:11:02");
        snprintf(out->devices[1].name, sizeof(out->devices[1].name), "WH-1000XM4");
        out->devices[1].rssi = -66;
        snprintf(out->devices[2].address, sizeof(out->devices[2].address), "AC:12:2F:00:11:03");
        snprintf(out->devices[2].name, sizeof(out->devices[2].name), "SoundCore Motion");
        out->devices[2].rssi = -78;
        break;
    case BT_VIEW_PAIRING:
        out->available = 1;
        out->powered = 1;
        out->pairing = 1;
        snprintf(out->current_name, sizeof(out->current_name), "Xiaomi Buds 5 Pro");
        out->device_count = 1;
        snprintf(out->devices[0].address, sizeof(out->devices[0].address), "AC:12:2F:00:11:01");
        snprintf(out->devices[0].name, sizeof(out->devices[0].name), "Xiaomi Buds 5 Pro");
        break;
    case BT_VIEW_CONNECTED:
        out->available = 1;
        out->powered = 1;
        out->connected = 1;
        snprintf(out->current, sizeof(out->current), "AC:12:2F:00:11:01");
        snprintf(out->current_name, sizeof(out->current_name), "Xiaomi Buds 5 Pro");
        snprintf(out->codec, sizeof(out->codec), "SBC");
        out->sample_rate = 48000;
        out->delay_ms = 160;
        out->device_count = 2;
        snprintf(out->devices[0].address, sizeof(out->devices[0].address), "AC:12:2F:00:11:01");
        snprintf(out->devices[0].name, sizeof(out->devices[0].name), "Xiaomi Buds 5 Pro");
        out->devices[0].paired = 1;
        out->devices[0].connected = 1;
        snprintf(out->devices[1].address, sizeof(out->devices[1].address), "AC:12:2F:00:11:02");
        snprintf(out->devices[1].name, sizeof(out->devices[1].name), "WH-1000XM4");
        out->devices[1].paired = 1;
        break;
    case BT_VIEW_DETAILS:
        out->available = 1;
        out->powered = 1;
        out->connected = 1;
        snprintf(out->current, sizeof(out->current), "AC:12:2F:00:11:01");
        snprintf(out->current_name, sizeof(out->current_name), "Xiaomi Buds 5 Pro");
        snprintf(out->codec, sizeof(out->codec), "SBC");
        out->sample_rate = 48000;
        out->delay_ms = 160;
        s->bt_details = 1;
        break;
    case BT_VIEW_ERROR:
    default:
        out->available = 1;
        out->powered = 1;
        snprintf(out->error, sizeof(out->error), "%s", TR(STR_BT_PREVIEW_ERR));
        break;
    }
}
#endif
