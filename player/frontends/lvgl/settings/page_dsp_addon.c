/* settings/page_dsp_addon.c - on-device confirmation modal for removing an
 * installed third-party DSP provider add-on (RFC-0004).
 */
#include "frontends/lvgl/settings/internal.h"

#include <stdio.h>
#include <string.h>

void dsp_uninstall_close_modal(SettingsUI *s) {
    if (!s || !s->dsp_uninstall_modal) return;
    lv_obj_delete(s->dsp_uninstall_modal);
    s->dsp_uninstall_modal = NULL;
    s->dsp_uninstall_id[0] = 0;
}

int dsp_uninstall_modal_active(const SettingsUI *s) {
    return s && s->dsp_uninstall_modal != NULL;
}

int dsp_uninstall_handle_back(SettingsUI *s) {
    if (!s || !s->dsp_uninstall_modal) return 0;
    dsp_uninstall_close_modal(s);
    return 1;
}

static void uninstall_cancel_cb(lv_event_t *e) {
    dsp_uninstall_close_modal((SettingsUI *)lv_event_get_user_data(e));
}

static void uninstall_confirm_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s) return;
    char pid[33];
    snprintf(pid, sizeof(pid), "%s", s->dsp_uninstall_id);
    dsp_uninstall_close_modal(s);
    if (!pid[0] || !s->hooks.mf) return;
    MfOpId op = 0;
    if (mf_cmd_dsp_addon_remove(s->hooks.mf, pid, &op) != MF_OK) {
        show_toast(s, TR(STR_DSP_ADDON_TOAST_FAILED));
        return;
    }
    show_toast(s, TR(STR_DSP_ADDON_TOAST_REMOVING));
}

void dsp_uninstall_open(SettingsUI *s, const char *provider_id, const char *name) {
    if (!s || !provider_id || !provider_id[0]) return;
    dsp_uninstall_close_modal(s);
    snprintf(s->dsp_uninstall_id, sizeof(s->dsp_uninstall_id), "%s", provider_id);

    lv_obj_t *ov = ui_obj_new(s->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    s->dsp_uninstall_modal = ov;

    const int cw = 420, ch = 360;
    lv_obj_t *card = ui_obj_new(ov, (UI_SCREEN_W - cw) / 2, UI_CENTER_Y(ch), cw, ch);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 8, 0);

    ui_label_new(card, TR(STR_DSP_UNINSTALL_TITLE), s->fonts->text_lg, C_STRONG, 24, 22);

    char body_text[256];
    snprintf(body_text, sizeof(body_text), TR(STR_DSP_UNINSTALL_BODY_FMT),
             (name && name[0]) ? name : provider_id);
    lv_obj_t *body = ui_label_new(card, body_text, s->fonts->text_sm, C_DIM, 24, 68);
    lv_obj_set_width(body, cw - 48);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(body, 6, 0);

    ui_button(card, 24, ch - 152, cw - 48, 60, TR(STR_DSP_ADDON_BTN_REMOVE),
              s->fonts->text_base, UI_BTN_DANGER, uninstall_confirm_cb, s);
    ui_button(card, 24, ch - 80, cw - 48, 60, TR(STR_CANCEL),
              s->fonts->text_base, UI_BTN_OUTLINE, uninstall_cancel_cb, s);
}
