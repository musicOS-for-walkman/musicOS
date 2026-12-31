/* dsp_addon_ui.c - global confirmation modal for DSP provider add-on drop-ins. */
#include "frontends/lvgl/ui/dsp_addon_ui.h"
#include "frontends/lvgl/ui/ui_dialog.h"
#include "shared/i18n.h"
#include "shared/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct DspAddonUI {
    UiDialog dlg;
    DspAddonDecideFn on_decide;
    void *ctx;
    int visible;
    char provider_id[33];
    char action[16];
    char file[64];
    int64_t size;
};

static void format_size(int64_t bytes, char *buf, size_t cap) {
    if (bytes >= 1048576) {
        snprintf(buf, cap, "%.2f MB", (double)bytes / 1048576.0);
    } else if (bytes >= 1024) {
        snprintf(buf, cap, "%.1f KB", (double)bytes / 1024.0);
    } else {
        snprintf(buf, cap, "%lld B", (long long)(bytes > 0 ? bytes : 0));
    }
}

static void decide_and_close(DspAddonUI *u, int confirm) {
    if (!u || !u->visible) return;
    char pid[33], action[16];
    snprintf(pid, sizeof(pid), "%s", u->provider_id);
    snprintf(action, sizeof(action), "%s", u->action);
    dsp_addon_ui_hide(u);
    if (u->on_decide) u->on_decide(u->ctx, pid, action, confirm);
}

static void cancel_delete_cb(lv_event_t *e) {
    decide_and_close((DspAddonUI *)lv_event_get_user_data(e), 0);
}

static void confirm_cb(lv_event_t *e) {
    decide_and_close((DspAddonUI *)lv_event_get_user_data(e), 1);
}

DspAddonUI *dsp_addon_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                                DspAddonDecideFn on_decide, void *ctx) {
    if (!parent || !fonts) return NULL;
    DspAddonUI *u = calloc(1, sizeof(*u));
    if (!u) return NULL;
    u->on_decide = on_decide;
    u->ctx = ctx;

    UiDialogParams p = {
        .title = TR(STR_DSP_ADDON_TITLE_INSTALL),
        .cancel_text = TR(STR_DSP_ADDON_BTN_CANCEL_DELETE),
        .ok_text = TR(STR_DSP_ADDON_BTN_INSTALL),
        .ok_danger = 0,
        .no_scrim_cancel = 1,
        .cancel_cb = cancel_delete_cb,
        .ok_cb = confirm_cb,
        .user = u,
    };
    ui_dialog_create(&u->dlg, parent, fonts, &p);
    if (u->dlg.cancel && fonts->text_sm) {
        lv_obj_t *lbl = lv_obj_get_child(u->dlg.cancel, 0);
        if (lbl) lv_obj_set_style_text_font(lbl, fonts->text_sm, 0);
    }
    return u;
}

void dsp_addon_ui_show(DspAddonUI *u, const char *provider_id,
                       const char *action, const char *file, int64_t size) {
    if (!u || !provider_id || !provider_id[0] || !action || !action[0]) return;
    int is_remove = !strcmp(action, "remove");
    char fallback_file[64];
    snprintf(fallback_file, sizeof(fallback_file), "dsp-%s.%s",
             provider_id, is_remove ? "remove" : "tar.gz");
    const char *fname = (file && file[0]) ? file : fallback_file;

    if (u->visible && !strcmp(u->provider_id, provider_id) &&
        !strcmp(u->action, action) && !strcmp(u->file, fname) && u->size == size)
        return;

    snprintf(u->provider_id, sizeof(u->provider_id), "%s", provider_id);
    snprintf(u->action, sizeof(u->action), "%s", action);
    snprintf(u->file, sizeof(u->file), "%s", fname);
    u->size = size;
    u->visible = 1;

    const char *title = TR(is_remove ? STR_DSP_ADDON_TITLE_REMOVE
                                     : STR_DSP_ADDON_TITLE_INSTALL);
    const char *ok_text = TR(is_remove ? STR_DSP_ADDON_BTN_REMOVE
                                       : STR_DSP_ADDON_BTN_INSTALL);
    ui_dialog_set_buttons(&u->dlg, TR(STR_DSP_ADDON_BTN_CANCEL_DELETE),
                          ok_text, is_remove ? 1 : 0);

    char body[448];
    if (is_remove) {
        snprintf(body, sizeof(body), TR(STR_DSP_ADDON_BODY_REMOVE_FMT),
                 u->file, u->provider_id);
    } else {
        char sz[32];
        format_size(u->size, sz, sizeof(sz));
        snprintf(body, sizeof(body), TR(STR_DSP_ADDON_BODY_INSTALL_FMT),
                 u->file, sz, u->provider_id);
    }
    ui_dialog_show(&u->dlg, title, body);
    LOG_I("dsp-addon", "show confirm modal id=%s action=%s file=%s size=%lld\n",
          u->provider_id, u->action, u->file, (long long)u->size);
}

void dsp_addon_ui_hide(DspAddonUI *u) {
    if (!u || !u->visible) return;
    u->visible = 0;
    u->provider_id[0] = 0;
    u->action[0] = 0;
    u->file[0] = 0;
    u->size = 0;
    ui_dialog_hide(&u->dlg);
    LOG_I("dsp-addon", "hide confirm modal\n");
}

int dsp_addon_ui_is_open(const DspAddonUI *u) {
    return u && u->visible;
}

void dsp_addon_ui_destroy(DspAddonUI *u) {
    if (!u) return;
    if (u->dlg.shade) lv_obj_delete(u->dlg.shade);
    free(u);
}
