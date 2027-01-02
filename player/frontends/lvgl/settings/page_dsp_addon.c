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

    char body_text[256];
    snprintf(body_text, sizeof(body_text), TR(STR_DSP_UNINSTALL_BODY_FMT),
             (name && name[0]) ? name : provider_id);
    const UiChoice choices[] = {
        { TR(STR_DSP_ADDON_BTN_REMOVE), UI_BTN_DANGER, uninstall_confirm_cb, NULL },
        { TR(STR_CANCEL), UI_BTN_OUTLINE, uninstall_cancel_cb, NULL },
    };
    s->dsp_uninstall_modal = ui_choice_open(
        s->overlay, s->fonts, TR(STR_DSP_UNINSTALL_TITLE), body_text, choices, 2,
        NULL, s);
}
