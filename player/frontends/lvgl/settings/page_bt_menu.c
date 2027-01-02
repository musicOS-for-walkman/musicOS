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
    return s->bt_power_pending > 0 ? s->bt_power_want : s->bt.powered;
}

const char *bt_power_display_text(const SettingsUI *s) {
    if (s->bt_power_pending > 0)
        return TR(s->bt_power_want ? STR_BT_TURNING_ON : STR_BT_TURNING_OFF);
    return s->bt.powered ? TR(STR_ENABLED) : TR(STR_DISABLED);
}

static void switch_row_cb(lv_event_t *e) {
    lv_obj_t *sw = (lv_obj_t *)lv_event_get_user_data(e);
    if (lv_obj_has_state(sw, LV_STATE_DISABLED)) return;
    lv_obj_set_state(sw, LV_STATE_CHECKED,
                     !lv_obj_has_state(sw, LV_STATE_CHECKED));
    /* May rebuild the page, which deletes the row and the switch. */
    lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, NULL);
}

void settings_switch_whole_row(SettingsRow *r, lv_obj_t *sw) {
    lv_obj_remove_flag(sw, LV_OBJ_FLAG_CLICKABLE);   /* the row takes it */
    lv_obj_add_flag(r->row, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(r->row);
    ui_style_pressed(r->row, C_HOVER);
    lv_obj_add_event_cb(r->row, switch_row_cb, LV_EVENT_CLICKED, sw);
}

void bt_power_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.bt.power_switch || s->pg.bt.power_updating) return;
    int on = lv_obj_has_state(s->pg.bt.power_switch, LV_STATE_CHECKED);
    if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 300.0);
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
        /* The command is asynchronous and the radio can take seconds, so keep
         * the switch and the label at the requested state until the status
         * reports it or the wait runs out. */
        if (s->hooks.get_bt) s->hooks.get_bt(s->hooks.ctx, &s->bt);
        s->bt_power_want = on ? 1 : 0;
        s->bt_power_pending = s->bt.powered != s->bt_power_want ? 8 : 0;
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
    int y = 0;
    SettingsRow r = add_row(s, &y, NULL, TR(STR_BT_TITLE),
                            bt_power_display_text(s),
                            NULL, 0, NULL, NULL);
    s->pg.bt.menu_power = r;
    s->pg.bt.power_switch = settings_make_switch(s, &r, bt_power_display_on(s),
                                                 bt_power_switch_cb);
    settings_switch_whole_row(&r, s->pg.bt.power_switch);

    r = add_row(s, &y, NULL, TR(STR_BT_SOURCE),
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_BT_SOURCE);

    r = add_row(s, &y, NULL, TR(STR_BT_SINK),
                NULL, NULL, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_BT_SINK);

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
    r = add_row(s, &y, NULL, TR(STR_BT_A2DP_CODEC),
                NULL, pref_codec, 1, nav_row_cb, s);
    lv_obj_set_user_data(r.row, (void *)(intptr_t)PAGE_BT_CODEC);

    r = add_row(s, &y, NULL, TR(STR_BT_AUTO_OFF),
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
        int is_conn = for_sink
            ? (s->bt.sink_connected && !strcmp(d->address, s->bt.sink_addr))
            : (d->connected ||
               (s->bt.connected && !strcmp(d->address, s->bt.current)));
        SettingsRow r = add_row(s, &y, NULL,
                                d->name[0] ? d->name : TR(STR_BT_DEVICE_FALLBACK),
                                is_conn ? TR(STR_CONNECTED) : d->address, NULL,
                                0, NULL, NULL);
        if (is_conn) lv_obj_set_style_text_color(r.sub, C_ACCENT, 0);
        lv_obj_set_user_data(ui_row_button(&r, s->fonts, TR(STR_FORGET),
                                           bt_forget_cb, s), d->address);
        shown++;
    }
    if (!shown)
        (void)ui_note(s->host, y - UI_GAP, s->fonts, TR(STR_BT_NO_PAIRED), C_DIM);
}

void build_bt_source(SettingsUI *s) {
    int y = 0;
    if (!s->bt.available || !s->bt.powered) {
        lv_obj_t *card = ui_card(s->host, UI_MARGIN, y + UI_GAP, UI_SCREEN_W - 2 * UI_MARGIN, 112);
        ui_label_new(card, TR(STR_BT_NOT_ENABLED), s->fonts->text_lg, C_STRONG, 20, 18);
        ui_label_new(card, TR(STR_BT_TURN_ON_FIRST), s->fonts->text_sm,
                     C_DIM, 20, 58);
        return;
    }

    y = add_section(s, y, TR(STR_BT_PAIRED_DEVICES));
    bt_add_paired_rows(s, y, 0);
}

void build_bt_sink(SettingsUI *s) {
    int y = 0;
    ui_button(s->host, UI_MARGIN, y + UI_GAP, UI_SCREEN_W - 2 * UI_MARGIN,
              UI_BUTTON_H, TR(STR_BT_OPEN_SINK), s->fonts->text_md,
              UI_BTN_ACCENT, bt_live_sink_cb, s);
    y += UI_BUTTON_H + 2 * UI_GAP;

    y = add_section(s, y, TR(STR_BT_PAIRED_DEVICES));
    bt_add_paired_rows(s, y, 1);
}

void build_bt_auto_off(SettingsUI *s) {
    int y = 0;
    y = add_section(s, y, TR(STR_BT_IDLE_AFTER_DISC));
    for (int i = 0; i < 6; i++) {
        int active = (BT_AUTO_OFF_VALUES[i] == s->bt.auto_off_s);
        SettingsRow r = add_row(s, &y, NULL, TR(BT_AUTO_OFF_IDS[i]), NULL,
                                NULL, 0, bt_auto_off_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)BT_AUTO_OFF_VALUES[i]);
        if (active) ui_row_mark(&r);
    }
}
