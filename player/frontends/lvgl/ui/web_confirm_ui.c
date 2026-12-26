/* web_confirm_ui.c - global device confirmation modal (ADR-0103). */
#include "frontends/lvgl/ui/web_confirm_ui.h"
#include "frontends/lvgl/ui/ui_dialog.h"
#include "shared/i18n.h"
#include "shared/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct WebConfirmUI {
    UiDialog dlg;
    WebConfirmDecideFn on_decide;
    void *ctx;
    int visible;
    char confirm_id[48];
    char kind[16];
    char name[64];
    char scopes[64];
    char code[16];
    char source[64];
    int remaining_s;
};

static void format_body(const WebConfirmUI *w, char *buf, size_t cap) {
    char pcode[48] = "";
    char src[96] = "";
    if (w->code[0]) snprintf(pcode, sizeof(pcode), TR(STR_WEBCFG_CODE_FMT), w->code);
    if (w->source[0]) snprintf(src, sizeof(src), TR(STR_WEBCFG_SRC_FMT), w->source);
    snprintf(buf, cap,
             TR(STR_WEBCFG_BODY_FMT),
             w->name[0] ? w->name : TR(STR_WEBCFG_UNKNOWN_CLIENT),
             w->scopes[0] ? w->scopes : "read",
             pcode, src,
             w->remaining_s > 0 ? w->remaining_s : 0);
}

static void decide_and_close(WebConfirmUI *w, int approved) {
    if (!w || !w->visible) return;
    char id[48];
    snprintf(id, sizeof(id), "%s", w->confirm_id);
    web_confirm_ui_hide(w);
    if (w->on_decide) w->on_decide(w->ctx, id, approved);
}

static void deny_cb(lv_event_t *e) {
    decide_and_close((WebConfirmUI *)lv_event_get_user_data(e), 0);
}

static void allow_cb(lv_event_t *e) {
    decide_and_close((WebConfirmUI *)lv_event_get_user_data(e), 1);
}

WebConfirmUI *web_confirm_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                                    WebConfirmDecideFn on_decide, void *ctx) {
    if (!parent || !fonts) return NULL;
    WebConfirmUI *w = calloc(1, sizeof(*w));
    if (!w) return NULL;
    w->on_decide = on_decide;
    w->ctx = ctx;

    UiDialogParams p = {
        .title = TR(STR_WEBCFG_TITLE),
        .cancel_text = TR(STR_WEBCFG_DENY),
        .ok_text = TR(STR_WEBCFG_ALLOW),
        .ok_danger = 0,
        .cancel_cb = deny_cb,
        .ok_cb = allow_cb,
        .user = w,
    };
    ui_dialog_create(&w->dlg, parent, fonts, &p);
    return w;
}

void web_confirm_ui_show(WebConfirmUI *w, const char *confirm_id,
                         const char *kind, const char *name,
                         const char *scopes, const char *code,
                         const char *source, int remaining_s) {
    if (!w || !confirm_id || !confirm_id[0]) return;
    snprintf(w->confirm_id, sizeof(w->confirm_id), "%s", confirm_id);
    snprintf(w->kind, sizeof(w->kind), "%s", kind ? kind : "agent");
    snprintf(w->name, sizeof(w->name), "%s", name ? name : "");
    snprintf(w->scopes, sizeof(w->scopes), "%s", scopes ? scopes : "");
    snprintf(w->code, sizeof(w->code), "%s", code ? code : "");
    snprintf(w->source, sizeof(w->source), "%s", source ? source : "");
    w->remaining_s = remaining_s > 0 ? remaining_s : 60;
    w->visible = 1;

    const char *title = TR(!strcmp(w->kind, "manual") ? STR_WEBCFG_TITLE_MANUAL
                                                      : STR_WEBCFG_TITLE_AGENT);
    char body[384];
    format_body(w, body, sizeof(body));
    ui_dialog_show(&w->dlg, title, body);
    LOG_I("web-confirm", "show id=%s kind=%s name=%s\n",
          w->confirm_id, w->kind, w->name);
}

void web_confirm_ui_update(WebConfirmUI *w, const char *confirm_id,
                           int remaining_s) {
    if (!w || !w->visible) return;
    if (confirm_id && confirm_id[0] && strcmp(w->confirm_id, confirm_id) != 0)
        return;
    if (remaining_s == w->remaining_s) return;
    w->remaining_s = remaining_s > 0 ? remaining_s : 0;
    char body[384];
    format_body(w, body, sizeof(body));
    if (w->dlg.body) lv_label_set_text(w->dlg.body, body);
}

void web_confirm_ui_hide(WebConfirmUI *w) {
    if (!w || !w->visible) return;
    w->visible = 0;
    w->confirm_id[0] = 0;
    ui_dialog_hide(&w->dlg);
    LOG_I("web-confirm", "hide\n");
}

int web_confirm_ui_is_open(const WebConfirmUI *w) {
    return w && w->visible;
}

void web_confirm_ui_destroy(WebConfirmUI *w) {
    if (!w) return;
    if (w->dlg.shade) lv_obj_delete(w->dlg.shade);
    free(w);
}
