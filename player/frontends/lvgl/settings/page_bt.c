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
    char rate[32], delay[32];
    snprintf(rate, sizeof(rate), "%d Hz", s->bt.sample_rate ? s->bt.sample_rate : 44100);
    snprintf(delay, sizeof(delay), TR(STR_BT_DELAY_FMT), s->bt.delay_ms);
    const UiFact facts[] = {
        { TR(STR_BT_AUDIO_CODEC), s->bt.codec[0] ? s->bt.codec : "SBC", NULL },
        { TR(STR_BT_SAMPLE_RATE), rate, &s->pg.bt.details_rate },
        { TR(STR_BT_LATENCY), delay, &s->pg.bt.details_delay },
    };
    s->bt_sheet = ui_facts_sheet(
        s->overlay, s->fonts, TR(STR_BT_CONN_DETAILS),
        s->bt.current_name[0] ? s->bt.current_name : TR(STR_BT_DEVICE_FALLBACK),
        facts, 3, TR(STR_BT_DISCONNECT_BTN), live_disconnect_cb,
        TR(STR_BT_DONE), live_details_cb, s);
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
    UiSummary c = ui_summary(body, 0, s->fonts, NULL, TR(STR_BT_CONN_FAILED),
                             i18n_localize(s->bt.error, err_buf, sizeof(err_buf)));
    lv_obj_set_style_text_color(c.title, C_WARN, 0);
    ui_summary_actions(&c, s->fonts, TR(STR_CLOSE), live_error_close_cb,
                       TR(STR_RETRY), live_retry_cb, s);
    s->pg.bt.err_card = c.card;
    s->pg.bt.err_text = c.sub;
    s->pg.bt.card_h = c.h;
}

static void bt_err_card_drop(SettingsUI *s) {
    if (s->pg.bt.err_card) lv_obj_delete(s->pg.bt.err_card);
    s->pg.bt.err_card = NULL;
    s->pg.bt.err_text = NULL;
}

static void bt_conn_card_make(SettingsUI *s, lv_obj_t *body) {
    char line[96];
    snprintf(line, sizeof(line), TR(STR_BT_A2DP_SOURCE_FMT),
             s->bt.codec[0] ? s->bt.codec : "SBC",
             s->bt.sample_rate ? s->bt.sample_rate : 44100);
    UiSummary c = ui_summary(
        body, 0, s->fonts, LV_SYMBOL_BLUETOOTH,
        s->bt.current_name[0] ? s->bt.current_name : TR(STR_BT_DEVICE_FALLBACK), line);
    ui_summary_actions(&c, s->fonts, TR(STR_DISCONNECT), live_disconnect_cb,
                       TR(STR_BT_DETAILS_BTN), live_details_cb, s);
    s->pg.bt.conn_card = c.card;
    s->pg.bt.conn_name = c.title;
    s->pg.bt.conn_line = c.sub;
    s->pg.bt.card_h = c.h;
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

static void bt_dev_row_update(SettingsUI *s, int slot, SettingsBtDevice *d) {
    SettingsRow *r = &s->pg.bt.dev[slot];
    lv_obj_set_user_data(r->row, d->address);
    lv_label_set_text(r->title, d->name);
    lv_label_set_text(r->value, bt_dev_state(d));
    lv_obj_set_style_text_color(r->value, d->connected ? C_ACCENT : C_MUTED, 0);
    lv_obj_set_style_text_color(r->icon, d->connected ? C_ACCENT : C_MUTED, 0);
}

static void bt_dev_row_make(SettingsUI *s, lv_obj_t *body, int slot,
                            SettingsBtDevice *d) {
    UiRowParams p = { .icon = LV_SYMBOL_BLUETOOTH, .title = d->name,
                      .value = bt_dev_state(d), .chevron = 1,
                      .cb = live_row_cb, .user = s };
    s->pg.bt.dev[slot] = ui_row(body, 0, s->fonts, &p);
    bt_dev_row_update(s, slot, d);
}

/* Recompute the vertical stack after cards/rows appeared or disappeared. */
static void bt_pair_layout(SettingsUI *s) {
    int err = s->bt.error[0] && !s->bt_error_dismissed;
    int conn = s->bt.connected;
    int y = UI_ROW_L;     /* the switch */
    if (err && s->pg.bt.err_card) {
        lv_obj_set_y(s->pg.bt.err_card, y + UI_GAP);
        y += UI_GAP + s->pg.bt.card_h;
    }
    if (conn && s->pg.bt.conn_card) {
        lv_obj_set_y(s->pg.bt.conn_card, y + UI_GAP);
        y += UI_GAP + s->pg.bt.card_h;
    }
    if (s->pg.bt.dev_section) lv_obj_set_y(s->pg.bt.dev_section, y + 18);
    y += UI_SECTION_H;
    if (s->pg.bt.dev_empty)
        lv_obj_set_pos(s->pg.bt.dev_empty, UI_MARGIN, y + UI_GAP);
    for (int i = 0; i < s->pg.bt.dev_count; i++)
        if (s->pg.bt.dev[i].row) {
            lv_obj_set_pos(s->pg.bt.dev[i].row, 0, y);
            y += s->pg.bt.dev[i].h;
        }
}

static void bt_pair_modal_make(SettingsUI *s) {
    const char *who = s->bt_pair_name[0] ? s->bt_pair_name
                    : (s->bt.current_name[0] ? s->bt.current_name
                                             : TR(STR_BT_DEVICE_FALLBACK));
    const UiChoice close = { TR(STR_CLOSE), UI_BTN_OUTLINE, live_modal_close_cb, NULL };
    s->bt_modal = ui_choice_open(s->overlay, s->fonts,
                                 TR(s->bt.pairing ? STR_BT_PAIRING : STR_BT_CONNECTING),
                                 who, &close, 1, NULL, s);
    lv_obj_t *card = lv_obj_get_child(s->bt_modal, 0);
    s->pg.bt.pair_modal_title = lv_obj_get_child(card, 0);
    s->pg.bt.pair_modal_name = lv_obj_get_child(card, 1);
}

static void bt_adapter_text(SettingsUI *s) {
    int ready = s->bt.powered && s->bt_power_pending <= 0;
    lv_label_set_text(s->pg.bt.adapter_sub, ready ? TR(STR_BT_ADAPTER_SUB)
                                                  : bt_power_display_text(s));
}

void build_bt_pair(SettingsUI *s) {
    /* No radio and nothing to report: the switch is all there is to use. */
    int off = !s->bt.powered && !s->bt.initializing && !s->bt.error[0];
    lv_obj_t *body = ui_obj_new(s->host, 0, 0, UI_SCREEN_W,
                                UI_BODY_H - UI_BUTTON_H - 2 * UI_MARGIN);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_bottom(body, 16, 0);
    s->pg.bt.pair_body = body;

    UiRowParams p = { .icon = LV_SYMBOL_BLUETOOTH, .title = TR(STR_SET_PAGE_BLUETOOTH),
                      .sub = "" };
    SettingsRow top = ui_row(body, 0, s->fonts, &p);
    s->pg.bt.adapter_sub = top.sub;
    s->pg.bt.power_switch = settings_make_switch(s, &top, bt_power_display_on(s),
                                                 bt_power_switch_cb);
    settings_switch_whole_row(&top, s->pg.bt.power_switch);
    bt_adapter_text(s);

    if (off) {
        s->pg.bt.pair_body = NULL;   /* a status change rebuilds the page */
        if (s->bt_power_pending > 0) return;
        (void)ui_note(body, top.h, s->fonts, TR(STR_BT_OFF_HINT), C_DIM);
        return;
    }

    if (s->bt.initializing) {
        s->pg.bt.init_label = ui_label_new(body, TR(STR_BT_INITIALIZING),
                                           s->fonts->text_base, C_TEXT,
                                           UI_MARGIN, top.h + UI_MARGIN);
        return;
    }

    if (s->bt.error[0] && !s->bt_error_dismissed) bt_err_card_make(s, body);
    if (s->bt.connected) bt_conn_card_make(s, body);

    {
        s->pg.bt.dev_section = ui_label_new(body, TR(STR_BT_AVAIL_DEVICES),
                                                s->fonts->text_xs, C_DIM,
                                                UI_MARGIN, 0);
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

    lv_obj_t *scan = ui_button(
        s->host, UI_MARGIN, UI_BODY_H - UI_BUTTON_H - UI_MARGIN,
        UI_SCREEN_W - 2 * UI_MARGIN, UI_BUTTON_H,
        s->bt.scanning ? TR(STR_BT_STOP_SCAN) : TR(STR_BT_SCAN_NEARBY),
        s->fonts->text_md, UI_BTN_ACCENT, live_scan_cb, s);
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
    if (!s->pg.bt.pair_body || s->bt.initializing ||
        (!s->bt.powered && !s->bt.error[0])) {
        /* Entered or left the "off"/"initializing" layout: other branch. */
        settings_build_page(s);
        return;
    }
    lv_obj_t *body = s->pg.bt.pair_body;
    int scroll = lv_obj_get_scroll_y(body);

    lv_obj_set_state(s->pg.bt.power_switch, LV_STATE_CHECKED,
                     bt_power_display_on(s) ? true : false);
    bt_adapter_text(s);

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
                                                s->fonts->text_xs, C_DIM,
                                                UI_MARGIN, 0);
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
