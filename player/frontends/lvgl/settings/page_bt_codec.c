/* settings/page_bt_codec.c - Bluetooth A2DP codec preference & LDAC quality.
 *
 * Split out of page_bt.c to stay under the A10 line ceiling.  Preferred codec
 * is persisted in bt.conf and applied immediately via BlueALSA when an A2DP
 * source peer is connected; LDAC quality mode is read by S41bluealsa at start.
 */
#include "frontends/lvgl/settings/internal.h"

#include <stdio.h>
#include <string.h>

static const char *const k_codec_values[] = { "auto", "LDAC", "AAC", "SBC" };
static const char *const k_codec_subs[] = {
    "LDAC → AAC → SBC",
    NULL,
    NULL,
    NULL,
};

static const char *const k_ldac_values[] = { "abr", "hq", "sq", "mq" };
static const UiStrId k_ldac_title_ids[] = {
    STR_BT_LDAC_ABR, STR_BT_LDAC_HQ, STR_BT_LDAC_SQ, STR_BT_LDAC_MQ
};
static const char *const k_ldac_subs[] = {
    NULL, NULL, NULL, NULL,
};

static void codec_pick_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(row);
    if (idx < 0 || idx >= 4) return;
    if (!s->hooks.bt_set_codec) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return;
    }
    const char *want = k_codec_values[idx];
    if (s->hooks.bt_set_codec(s->hooks.ctx, want, NULL) < 0) {
        show_toast(s, TR(STR_BT_CODEC_SAVE_ERR));
        return;
    }
    snprintf(s->bt.preferred_codec, sizeof(s->bt.preferred_codec), "%s", want);
    if (s->bt.connected)
        show_toast(s, TR(STR_BT_CODEC_SWITCHED));
    else
        show_toast(s, TR(STR_BT_CODEC_SAVED));
    settings_build_page(s);
}

static void ldac_pick_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(row);
    if (idx < 0 || idx >= 4) return;
    if (!s->hooks.bt_set_codec) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return;
    }
    const char *want = k_ldac_values[idx];
    if (s->hooks.bt_set_codec(s->hooks.ctx, NULL, want) < 0) {
        show_toast(s, TR(STR_BT_LDAC_SAVE_ERR));
        return;
    }
    snprintf(s->bt.ldac_quality, sizeof(s->bt.ldac_quality), "%s", want);
    show_toast(s, TR(STR_BT_LDAC_SAVED));
    settings_build_page(s);
}

static lv_obj_t *codec_card(lv_obj_t *parent, int y, int h) {
    lv_obj_t *card = ui_obj_new(parent, 24, y, 432, h);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 6, 0);
    return card;
}

void build_bt_codec(SettingsUI *s) {
    int y = 12;
    const char *pref = s->bt.preferred_codec[0] ? s->bt.preferred_codec : "auto";
    const char *ldac = s->bt.ldac_quality[0] ? s->bt.ldac_quality : "abr";

    if (s->bt.connected) {
        lv_obj_t *card = codec_card(s->host, y, 124);
        ui_label_new(card,
                     s->bt.current_name[0] ? s->bt.current_name : s->bt.current,
                     s->fonts->text_lg, C_STRONG, 20, 14);
        char line1[96];
        snprintf(line1, sizeof(line1), TR(STR_BT_CODEC_CUR_FMT),
                 s->bt.codec[0] ? s->bt.codec : "SBC",
                 (s->bt.sample_rate > 0 ? s->bt.sample_rate : 44100) / 1000.0);
        ui_label_new(card, line1, s->fonts->text_sm, C_ACCENT, 20, 54);
        char line2[128];
        snprintf(line2, sizeof(line2), TR(STR_BT_CODEC_PEER_FMT),
                 s->bt.available_codecs[0] ? s->bt.available_codecs : "SBC");
        lv_obj_t *sup = ui_label_new(card, line2, s->fonts->text_xs, C_DIM, 20, 86);
        ui_label_dot(sup, 392, 24, LV_TEXT_ALIGN_LEFT);
        y += 140;
    }

    y = add_section(s, y, TR(STR_BT_CODEC_PREF_SEC));
    for (int i = 0; i < 4; i++) {
        int active = !strcmp(pref, k_codec_values[i]);
        int rh = k_codec_subs[i] ? 92 : 80;
        const char *title = (i == 0) ? TR(STR_AUTO) : k_codec_values[i];
        SettingsRow r = add_row(s, y, rh, NULL, title,
                                k_codec_subs[i], NULL, 0, codec_pick_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)i);
        ui_label_dot(r.title, 360, 34, LV_TEXT_ALIGN_LEFT);
        if (r.sub) ui_label_dot(r.sub, 360, 28, LV_TEXT_ALIGN_LEFT);
        if (active) {
            lv_obj_set_style_text_color(r.title, C_ACCENT, 0);
            ui_label_new(r.row, LV_SYMBOL_OK, s->fonts->icon_lg, C_ACCENT,
                         424, (rh - 32) / 2);
        }
        y += rh;
    }

    y = add_section(s, y + 16, TR(STR_BT_LDAC_SEC));
    for (int i = 0; i < 4; i++) {
        int active = !strcmp(ldac, k_ldac_values[i]);
        int rh = 80;
        SettingsRow r = add_row(s, y, rh, NULL, TR(k_ldac_title_ids[i]),
                                k_ldac_subs[i], NULL, 0, ldac_pick_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)i);
        ui_label_dot(r.title, 360, 34, LV_TEXT_ALIGN_LEFT);
        if (r.sub) ui_label_dot(r.sub, 360, 28, LV_TEXT_ALIGN_LEFT);
        if (active) {
            lv_obj_set_style_text_color(r.title, C_ACCENT, 0);
            ui_label_new(r.row, LV_SYMBOL_OK, s->fonts->icon_lg, C_ACCENT,
                         424, (rh - 32) / 2);
        }
        y += rh;
    }

    lv_obj_t *note = ui_label_new(
        s->host,
        TR(STR_BT_LDAC_NOTE),
        s->fonts->text_xs, C_DIM, 24, y + 12);
    lv_obj_set_width(note, UI_SCREEN_W - 48);
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
}
