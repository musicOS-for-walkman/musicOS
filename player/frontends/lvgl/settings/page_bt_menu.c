/* settings/page_bt_menu.c - Bluetooth settings menu, source, sink and auto-off.
 *
 * Split out of page_bt.c to keep page_bt.c focused on PAGE_BT_PAIR and well
 * below the A10 line ceiling.
 */
#include "frontends/lvgl/settings/internal.h"

#include <stdio.h>
#include <string.h>

static const int BT_AUTO_OFF_VALUES[] = {0, 600, 1800, 3600, 21600, 43200};
static const UiStrId BT_AUTO_OFF_IDS[] = {
    STR_DUR_NEVER, STR_BT_AUTO_10M, STR_BT_AUTO_30M,
    STR_BT_AUTO_1H, STR_BT_AUTO_6H, STR_BT_AUTO_12H
};

const char *bt_auto_off_label(int seconds) {
    for (int i = 0; i < 6; i++)
        if (BT_AUTO_OFF_VALUES[i] == seconds) return TR(BT_AUTO_OFF_IDS[i]);
    return TR(STR_DUR_NEVER);
}

int bt_power_display_on(const SettingsUI *s) {
    return s->bt.powered || s->bt_power_pending > 0;
}

const char *bt_power_display_text(const SettingsUI *s) {
    if (s->bt_power_pending > 0 && !s->bt.powered) return TR(STR_BT_TURNING_ON);
    return s->bt.powered ? TR(STR_ENABLED) : TR(STR_DISABLED);
}

static void bt_power_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.bt.power_switch || s->pg.bt.power_updating) return;
    int on = lv_obj_has_state(s->pg.bt.power_switch, LV_STATE_CHECKED);
    if (!s->hooks.bt_set_powered) {
        show_toast(s, TR(STR_BT_BACKEND_NA));
        s->pg.bt.power_updating = 1;
        lv_obj_set_state(s->pg.bt.power_switch, LV_STATE_CHECKED, !on);
        s->pg.bt.power_updating = 0;
        return;
    }
    int rc = s->hooks.bt_set_powered(s->hooks.ctx, on);
    if (rc < 0) {
        show_toast(s, on ? TR(STR_BT_POWER_ON_ERR) : TR(STR_BT_POWER_OFF_ERR));
        s->pg.bt.power_updating = 1;
        lv_obj_set_state(s->pg.bt.power_switch, LV_STATE_CHECKED, !on);
        s->pg.bt.power_updating = 0;
    } else {
        /* Read the state back instead of trusting the requested value.  An
         * on request can take seconds in BlueZ/controller init; keep the
         * switch and the label in a shared "turning on" state meanwhile. */
        if (s->hooks.get_bt) s->hooks.get_bt(s->hooks.ctx, &s->bt);
        if (on && !s->bt.powered) {
            s->bt_power_pending = 8;
            show_toast(s, TR(STR_BT_TOAST_TURNING_ON));
        } else {
            s->bt_power_pending = 0;
            show_toast(s, s->bt.powered ? TR(STR_BT_TURNED_ON) : TR(STR_BT_TURNED_OFF));
        }
        settings_build_page(s);
    }
}

static void bt_forget_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *btn = lv_event_get_current_target_obj(e);
    const char *addr = (const char *)lv_obj_get_user_data(btn);
    if (!s || !addr || !addr[0]) return;
    if (!s->hooks.bt_forget) {
        show_toast(s, TR(STR_BT_BACKEND_NA));
        return;
    }
    if (s->hooks.bt_forget(s->hooks.ctx, addr) < 0) {
        show_toast(s, TR(STR_BT_FORGET_ERR));
        return;
    }
    for (int i = 0; i < s->bt.device_count; i++)
        if (!strcmp(s->bt.devices[i].address, addr)) s->bt.devices[i].paired = 0;
    show_toast(s, TR(STR_BT_FORGOTTEN));
    settings_build_page(s);
}

static void bt_auto_off_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    int seconds = (int)(intptr_t)lv_obj_get_user_data(row);
    if (!s || !s->hooks.bt_set_auto_off) return;
    if (s->hooks.bt_set_auto_off(s->hooks.ctx, seconds) < 0) {
        show_toast(s, TR(STR_BT_AUTO_OFF_ERR));
        return;
    }
    s->bt.auto_off_s = seconds;
    show_toast(s, TR(STR_BT_AUTO_OFF_SAVED));
    settings_build_page(s);
}

void build_bluetooth(SettingsUI *s) {
    int y = 12;
    const int rh = 84;
    y = add_section(s, y, TR(STR_BT_TITLE));
    SettingsRow r = add_row(s, y, 92, LV_SYMBOL_BLUETOOTH, TR(STR_BT_TITLE),
                            bt_power_display_text(s),
                            NULL, 0, NULL, NULL);
    s->pg.bt.menu_power = r;
    s->pg.bt.power_switch = settings_make_switch(s, &r, bt_power_display_on(s),
                                                 bt_power_switch_cb);
    y += 92;

    r = add_row(s, y, rh, NULL, TR(STR_BT_SOURCE),
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_BT_SOURCE);
    y += rh;

    r = add_row(s, y, rh, NULL, TR(STR_BT_SINK),
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_BT_SINK);
    y += rh;

    SettingsBtAddonCaps caps;
    read_bt_addon_caps(&caps);
    const char *raw_pref = s->bt.preferred_codec;
    const char *pref_codec = TR(STR_AUTO);
    if (raw_pref[0] && strcmp(raw_pref, "auto") != 0) {
        if (!strcmp(raw_pref, "LDAC") && caps.has_ldac_enc)
            pref_codec = "LDAC";
        else if (!strcmp(raw_pref, "aptX-HD") && caps.has_aptx_hd)
            pref_codec = "aptX HD";
        else if (!strcmp(raw_pref, "aptX") && caps.has_aptx)
            pref_codec = "aptX";
        else if (!strcmp(raw_pref, "AAC") && caps.has_aac)
            pref_codec = "AAC";
        else if (!strcmp(raw_pref, "SBC"))
            pref_codec = "SBC";
    }
    r = add_row(s, y, rh, NULL, TR(STR_BT_A2DP_CODEC),
                NULL, pref_codec, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_BT_CODEC);
    y += rh;

    r = add_row(s, y, rh, NULL, TR(STR_BT_AUTO_OFF),
                NULL, bt_auto_off_label(s->bt.auto_off_s),
                1, nav_row_cb, s);
    s->pg.bt.menu_auto = r;
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_BT_AUTO_OFF);
}

static void bt_add_paired_rows(SettingsUI *s, int y, int for_sink) {
    int shown = 0;
    for (int i = 0; i < s->bt.device_count; i++) {
        SettingsBtDevice *d = &s->bt.devices[i];
        if (!d->paired) continue;
        /* Separate transmitter targets (A2DP Sink headphones/speakers) from
         * receiver sources (A2DP Source phones/PCs); dual-role or unknown-UUID
         * devices stay visible so they can still be managed or forgotten. */
        if (for_sink) {
            if (d->a2dp_sink && !d->a2dp_source) continue;
        } else {
            if (d->a2dp_source && !d->a2dp_sink) continue;
        }
        lv_obj_t *row = ui_obj_new(s->host, 0, y, UI_SCREEN_W, 96);
        lv_obj_t *name = ui_label_new(row, d->name[0] ? d->name : TR(STR_BT_DEVICE_FALLBACK),
                                      s->fonts->text_lg, C_STRONG, 24, 15);
        ui_label_dot(name, 308, 34, LV_TEXT_ALIGN_LEFT);
        ui_label_new(row, d->address, s->fonts->text_sm, C_DIM, 24, 54);
        int is_conn = for_sink
            ? (s->bt.sink_connected && !strcmp(d->address, s->bt.sink_addr))
            : (d->connected ||
               (s->bt.connected && !strcmp(d->address, s->bt.current)));
        if (is_conn) {
            lv_obj_t *conn = ui_label_new(row, TR(STR_CONNECTED),
                                          s->fonts->text_xs, C_ACCENT, 208, 56);
            ui_label_dot(conn, 128, 22, LV_TEXT_ALIGN_LEFT);
        }
        lv_obj_t *forget = bt_live_button(s, row, UI_SCREEN_W - 24 - 108, 26,
                                          108, 44, TR(STR_FORGET), 0,
                                          bt_forget_cb, s);
        lv_obj_set_user_data(forget, d->address);
        lv_obj_t *line = ui_obj_new(row, 24, 95, UI_SCREEN_W - 48, 1);
        lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
        lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
        y += 96;
        shown++;
    }
    if (!shown)
        ui_label_new(s->host, TR(STR_BT_NO_PAIRED), s->fonts->text_sm,
                     C_DIM, 24, y + 8);
}

void build_bt_source(SettingsUI *s) {
    int y = 12;
    if (!s->bt.available || !s->bt.powered) {
        lv_obj_t *card = bt_live_card(s->host, 24, y, 432, 112);
        ui_label_new(card, TR(STR_BT_NOT_ENABLED), s->fonts->text_lg, C_STRONG, 20, 18);
        ui_label_new(card, TR(STR_BT_TURN_ON_FIRST), s->fonts->text_sm,
                     C_DIM, 20, 58);
        return;
    }

    y = add_section(s, y, TR(STR_BT_PAIRED_DEVICES));
    bt_add_paired_rows(s, y, 0);
}

void build_bt_sink(SettingsUI *s) {
    int y = 12;
    bt_live_button(s, s->host, 24, y, 432, 52, TR(STR_BT_OPEN_SINK), 1,
                   bt_live_sink_cb, s);
    y += 72;

    y = add_section(s, y, TR(STR_BT_PAIRED_DEVICES));
    bt_add_paired_rows(s, y, 1);
}

void build_bt_auto_off(SettingsUI *s) {
    int y = 12;
    y = add_section(s, y, TR(STR_BT_IDLE_AFTER_DISC));
    for (int i = 0; i < 6; i++) {
        int active = (BT_AUTO_OFF_VALUES[i] == s->bt.auto_off_s);
        SettingsRow r = add_row(s, y, 84, NULL, TR(BT_AUTO_OFF_IDS[i]), NULL,
                                NULL, 0, bt_auto_off_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)BT_AUTO_OFF_VALUES[i]);
        ui_label_dot(r.title, 360, 34, LV_TEXT_ALIGN_LEFT);
        if (active) {
            lv_obj_set_style_text_color(r.title, C_ACCENT, 0);
            ui_label_new(r.row, LV_SYMBOL_OK, s->fonts->icon_lg, C_ACCENT,
                         424, 26);
        }
        y += 84;
    }
}
