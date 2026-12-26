/* btsink_internal.h - private surface of the Bluetooth receiver page.
 *
 *   btsink_ui.c     formatting, header, state dispatch, public API
 *   btsink_shell.c  shell bar and the exit confirmation
 *   btsink_pages.c  waiting / connecting / streaming / fault / details
 *
 * Private to the module; do not include from outside player/btsink_*.
 */
#ifndef PLAYER_BTSINK_INTERNAL_H
#define PLAYER_BTSINK_INTERNAL_H

#include "frontends/lvgl/btsink/btsink.h"
#include "frontends/lvgl/ui/scope.h"
#include "frontends/lvgl/ui/ui_dialog.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    SINK_VIEW_MAIN = 0,
    SINK_VIEW_DETAILS,
    SINK_VIEW_DIALOG
};

struct BtSinkUI {
    const UiFonts *fonts;
    BtSinkHooks hooks;

    lv_obj_t *overlay;
    lv_obj_t *title;
    lv_obj_t *subtitle;
    lv_obj_t *back_btn;
    lv_obj_t *body;

    UiDialog dialog;          /* shared two-button modal (ui/ui_dialog.h) */

    int visible;
    int view;
    BtSinkState state;
    BtSinkStatus status;

    int demo;
    int demo_view;
    BtSinkStatus demo_status;

    int unavailable;
    char unavailable_reason[160];

    /* Streaming-view dynamic widgets. */
    lv_obj_t *badge_box;
    lv_obj_t *badge_label;
    lv_obj_t *rate_label;
    lv_obj_t *codec_info;
    lv_obj_t *codec_sub;
    lv_obj_t *stat_time;
    lv_obj_t *stat_data;
    lv_obj_t *stat_drops;
    lv_obj_t *track_label;
    lv_obj_t *track_icon;

    ScopeView *scope;
    lv_timer_t *scope_timer;

    /* Row user-data must not point into BtSinkStatus: the backend rewrites the
     * whole snapshot every tick and could reorder/clear peers between the
     * build and the click. */
    char peer_addr[BT_SINK_MAX_PEERS][18];
    uint32_t peer_sig;
};

/* ---- btsink_ui.c ---- */
void btsink_add_line(lv_obj_t *parent, int y);
void btsink_build(BtSinkUI *u);
void btsink_clear_dynamic(BtSinkUI *u);
void btsink_close_page(BtSinkUI *u);
void btsink_fmt_data(int mb, char *buf, size_t n);
void btsink_fmt_rate(int rate, char *buf, size_t n);
void btsink_fmt_uptime(int seconds, char *buf, size_t n);
void btsink_label_wrap(lv_obj_t *l, int w, int h, lv_text_align_t align);
void btsink_set_status(BtSinkUI *u, BtSinkState st);
void btsink_update_header(BtSinkUI *u);
void btsink_update_stream_fields(BtSinkUI *u);

/* ---- btsink_shell.c ---- */
void btsink_ask_exit(BtSinkUI *u);
void btsink_dialog_cancel_cb(lv_event_t *e);
void btsink_dialog_hide(BtSinkUI *u);
void btsink_dialog_ok_cb(lv_event_t *e);
void btsink_dialog_show(BtSinkUI *u, const char *title, const char *body);
void btsink_left_cb(lv_event_t *e);
void btsink_make_shell(BtSinkUI *u, lv_obj_t *parent);

/* ---- btsink_pages.c ---- */
void btsink_activate_cb(lv_event_t *e);
void btsink_build_connecting(BtSinkUI *u);
void btsink_build_details(BtSinkUI *u);
void btsink_build_disconnected(BtSinkUI *u);
void btsink_build_error(BtSinkUI *u);
void btsink_build_idle(BtSinkUI *u);
void btsink_build_streaming(BtSinkUI *u);
void btsink_build_unavailable(BtSinkUI *u);
void btsink_build_waiting(BtSinkUI *u);
void btsink_close_cb(lv_event_t *e);
void btsink_details_cb(lv_event_t *e);
void btsink_forget_cb(lv_event_t *e);

#endif /* PLAYER_BTSINK_INTERNAL_H */
