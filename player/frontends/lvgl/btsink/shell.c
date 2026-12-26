#include "frontends/lvgl/btsink/internal.h"
#include "shared/i18n.h"

/* ------------------------------------------------------------------ */
/* shell                                                               */
/* ------------------------------------------------------------------ */

void btsink_left_cb(lv_event_t *e) {
    BtSinkUI *u = (BtSinkUI *)lv_event_get_user_data(e);
    if (!u) return;
    if (u->view == SINK_VIEW_DETAILS) {
        u->view = SINK_VIEW_MAIN;
        btsink_build(u);
        return;
    }
    /* The warning belongs to the connected page: waiting/idle leaves at once,
     * only an active connection asks before dropping it. */
    if (u->state == BT_SINK_CONNECTING || u->state == BT_SINK_STREAMING) {
        btsink_ask_exit(u);
        return;
    }
    btsink_close_page(u);
}

void btsink_dialog_hide(BtSinkUI *u) {
    if (u) ui_dialog_hide(&u->dialog);
}

void btsink_dialog_show(BtSinkUI *u, const char *title, const char *body) {
    if (u) ui_dialog_show(&u->dialog, title, body);
}

void btsink_ask_exit(BtSinkUI *u) {
    if (!u) return;
    char body[192], dloc[128];
    const char *who = u->status.device[0]
                          ? i18n_localize(u->status.device, dloc, sizeof(dloc))
                          : TR(STR_BTSINK_CONN_DEV_FALLBACK);
    snprintf(body, sizeof(body), TR(STR_BTSINK_EXIT_BODY_FMT), who);
    btsink_dialog_show(u, TR(STR_BTSINK_EXIT_TITLE), body);
}

void btsink_dialog_cancel_cb(lv_event_t *e) {
    btsink_dialog_hide((BtSinkUI *)lv_event_get_user_data(e));
}

void btsink_dialog_ok_cb(lv_event_t *e) {
    BtSinkUI *u = (BtSinkUI *)lv_event_get_user_data(e);
    if (!u) return;
    btsink_dialog_hide(u);
    if (u->hooks.deactivate && u->state != BT_SINK_IDLE) {
        int rc = u->hooks.deactivate(u->hooks.ctx);
        if (rc < 0 && u->hooks.on_toast) {
            u->hooks.on_toast(u->hooks.ctx, TR(STR_BTSINK_EXIT_FAILED));
        }
    }
    btsink_close_page(u);
}

void btsink_make_shell(BtSinkUI *u, lv_obj_t *parent) {
    UiShellParams p = {
        .title = TR(STR_BTSINK_TITLE),
        .title_font = u->fonts->text_lg,
        .sub_font = u->fonts->text_sm,
        .icon_font = u->fonts->icon_xl,
        /* Same left-aligned header as Settings/Browser; no utility button. */
        .title_center = 0,
        .subtitle_x = 60,
        .subtitle_hidden = 1,
        .right_symbol = NULL,
        .right_x = 0,
        .back_cb = btsink_left_cb,
        .right_cb = NULL,
        .user = u,
    };
    UiShell sh;
    ui_shell_create(&sh, parent, &p);
    u->overlay = sh.overlay;
    u->back_btn = sh.back_btn;
    u->title = sh.title;
    u->subtitle = sh.subtitle;
    u->body = sh.host;

    /* Modal exit confirmation; only shown for an active connection.  The
     * geometry lives in ui_dialog: the wrapped body re-measures the card so a
     * long device name cannot clip the buttons. */
    UiDialogParams dp = {
        .title = TR(STR_BTSINK_EXIT_TITLE),
        .cancel_text = TR(STR_CANCEL),
        .ok_text = TR(STR_BTSINK_EXIT_BTN),
        .ok_danger = 1,
        .cancel_cb = btsink_dialog_cancel_cb,
        .ok_cb = btsink_dialog_ok_cb,
        .user = u,
    };
    ui_dialog_create(&u->dialog, u->overlay, u->fonts, &dp);
}
