/* settings/page_bt_codec.c - Bluetooth A2DP codec preference & LDAC quality.
 *
 * Split out of page_bt.c to stay under the A10 line ceiling.  Preferred codec
 * is persisted in bt.conf and applied immediately via BlueALSA when an A2DP
 * source peer is connected; LDAC quality mode is read by S41bluealsa at start.
 */
#include "frontends/lvgl/settings/internal.h"

#include <stdio.h>
#include <string.h>

static const char *const k_codec_values[] = {
    "auto", "LDAC", "aptX-HD", "aptX", "AAC", "SBC"
};
static const char *const k_codec_labels[] = {
    NULL, "LDAC", "aptX HD", "aptX", "AAC", "SBC"
};
#define CODEC_COUNT 6

static int codec_option_available(const SettingsBtAddonCaps *c, const char *v) {
    if (!strcmp(v, "auto") || !strcmp(v, "SBC")) return 1;
    if (!strcmp(v, "LDAC")) return c->has_ldac_enc;
    if (!strcmp(v, "aptX-HD")) return c->has_aptx_hd;
    if (!strcmp(v, "aptX")) return c->has_aptx;
    if (!strcmp(v, "AAC")) return c->has_aac;
    return 0;
}

static void format_auto_codec_order(char *dst, size_t cap,
                                    const SettingsBtAddonCaps *c) {
    dst[0] = 0;
    size_t pos = 0;
    if (c->has_ldac_enc)
        pos += (size_t)snprintf(dst + pos, cap - pos, "%sLDAC", pos ? " → " : "");
    if (c->has_aptx_hd && pos < cap)
        pos += (size_t)snprintf(dst + pos, cap - pos, "%saptX HD", pos ? " → " : "");
    if (c->has_aptx && pos < cap)
        pos += (size_t)snprintf(dst + pos, cap - pos, "%saptX", pos ? " → " : "");
    if (c->has_aac && pos < cap)
        pos += (size_t)snprintf(dst + pos, cap - pos, "%sAAC", pos ? " → " : "");
    if (pos < cap)
        snprintf(dst + pos, cap - pos, "%sSBC", pos ? " → " : "");
}

static const char *const k_ldac_values[] = { "abr", "hq", "sq", "mq" };
static const UiStrId k_ldac_title_ids[] = {
    STR_BT_LDAC_ABR, STR_BT_LDAC_HQ, STR_BT_LDAC_SQ, STR_BT_LDAC_MQ
};
static const char *const k_ldac_subs[] = {
    NULL, NULL, NULL, NULL,
};
#define LDAC_QUALITY_COUNT ((int)(sizeof(k_ldac_values) / sizeof(k_ldac_values[0])))

static void codec_pick_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(row);
    if (idx < 0 || idx >= CODEC_COUNT) return;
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
    if (idx < 0 || idx >= LDAC_QUALITY_COUNT) return;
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

void build_bt_codec(SettingsUI *s) {
    int y = 0;
    SettingsBtAddonCaps caps;
    read_bt_addon_caps(&caps);

    const char *pref = s->bt.preferred_codec[0] ? s->bt.preferred_codec : "auto";
    if (!codec_option_available(&caps, pref))
        pref = "auto";
    const char *ldac = s->bt.ldac_quality[0] ? s->bt.ldac_quality : "abr";

    if (s->bt.connected) {
        lv_obj_t *card = ui_card(s->host, UI_MARGIN, y + UI_GAP, UI_SCREEN_W - 2 * UI_MARGIN, 124);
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
    char auto_sub[96];
    format_auto_codec_order(auto_sub, sizeof(auto_sub), &caps);
    for (int i = 0; i < CODEC_COUNT; i++) {
        if (!codec_option_available(&caps, k_codec_values[i])) continue;
        int active = !strcmp(pref, k_codec_values[i]);
        const char *sub = (i == 0) ? auto_sub : NULL;
        const char *title = (i == 0) ? TR(STR_AUTO) : k_codec_labels[i];
        SettingsRow r = add_row(s, &y, NULL, title,
                                sub, NULL, 0, codec_pick_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)i);
        if (active) ui_row_mark(&r);
    }

    if (caps.has_ldac_enc) {
        y = add_section(s, y, TR(STR_BT_LDAC_SEC));
        for (int i = 0; i < LDAC_QUALITY_COUNT; i++) {
            int active = !strcmp(ldac, k_ldac_values[i]);
            SettingsRow r = add_row(s, &y, NULL, TR(k_ldac_title_ids[i]),
                                    k_ldac_subs[i], NULL, 0, ldac_pick_cb, s);
            lv_obj_set_user_data(r.row, (void *)(intptr_t)i);
            if (active) ui_row_mark(&r);
        }

        (void)ui_note(s->host, y, s->fonts, TR(STR_BT_LDAC_NOTE), C_DIM);
    }
}
