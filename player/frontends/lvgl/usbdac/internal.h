/* usbdac_internal.h - private surface of the USB DAC page module.
 *
 * usbdac.c was 1401 lines: shell, settings popup, confirm dialog, scope and
 * meters, five body pages and the public API.  It is now four files:
 *
 *   usbdac_ui.c     formatting helpers, header, page dispatch, public API
 *   usbdac_shell.c  shell bar, settings popup, confirm dialog
 *   usbdac_pages.c  the five body pages
 *
 * The oscilloscope/meter strip it used to own now lives in player/ui/scope.c
 * and is shared with the Bluetooth receiver page.
 *
 * Private to the module; do not include from outside player/usbdac_*.
 */
#ifndef PLAYER_USBDAC_INTERNAL_H
#define PLAYER_USBDAC_INTERNAL_H

#include "frontends/lvgl/usbdac/usbdac.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/ui/ui_dialog.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/scope.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


enum {
    VIEW_MAIN = 0,
    VIEW_DETAILS,
    VIEW_DIALOG
};



typedef struct {
    lv_obj_t *row;
    lv_obj_t *title;
    lv_obj_t *sub;
    lv_obj_t *value;
    lv_obj_t *chevron;
} DetailRow;

struct UsbDacUI {
    const UiFonts *fonts;
    UsbDacHooks hooks;

    lv_obj_t *overlay;
    lv_obj_t *title;
    lv_obj_t *subtitle;
    lv_obj_t *left_btn;
    lv_obj_t *right_btn;
    lv_obj_t *body;

    UiDialog dialog;          /* shared two-button modal (ui/ui_dialog.h) */

    /* Settings popup (gear): buffer and scope presets. */
    lv_obj_t *settings;
    lv_obj_t *buf_chips[6];
    lv_obj_t *scope_chips[6];

    int visible;
    int view;
    UsbDacState state;
    UsbDacStatus status;

    int demo;
    int demo_view;
    int demo_settings;
    UsbDacStatus demo_status;

    /* Desktop/other builds without a USB gadget: render a single "not
     * available" page instead of pretending the mode can be enabled. */
    int unavailable;
    char unavailable_reason[128];

    /* dynamic widgets on the active page */
    lv_obj_t *rate_label;
    lv_obj_t *format_info;
    lv_obj_t *format_sub;
    lv_obj_t *badge_box;
    lv_obj_t *badge_label;
    lv_obj_t *stat_time;
    lv_obj_t *stat_data;
    lv_obj_t *stat_errors;

    /* Shared oscilloscope + meter strip (ui/scope.h).  Owned by the active
     * page build; freed before the body is cleaned. */
    ScopeView *scope;
    int scope_ms;
    int buffer_ms;
    lv_timer_t *scope_timer;
};

extern const int BUF_PRESETS[5];
extern const int SCOPE_PRESETS[6];

/* ---- usbdac_ui.c ---- */
void usbdac_add_line(lv_obj_t *parent, int y) ;
void usbdac_build_unavailable(UsbDacUI *u) ;
void usbdac_close_page(UsbDacUI *u) ;
void usbdac_demo_active(UsbDacStatus *st) ;
void usbdac_fmt_data(int mb, char *buf, size_t n) ;
void usbdac_fmt_rate(const UsbDacStatus *st, char *buf, size_t n) ;
void usbdac_fmt_uptime(int seconds, char *buf, size_t n) ;
void usbdac_label_wrap(lv_obj_t *l, int w, int h, lv_text_align_t align) ;
void usbdac_set_status(UsbDacUI *u, UsbDacState state) ;
void usbdac_update_header(UsbDacUI *u) ;
void usbdac_build(UsbDacUI *u) ;
void usbdac_ui_close(UsbDacUI *u) ;
UsbDacUI *usbdac_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                           const UsbDacHooks *hooks) ;
void usbdac_ui_destroy(UsbDacUI *u) ;
int usbdac_ui_is_open(const UsbDacUI *u) ;
void usbdac_ui_open(UsbDacUI *u) ;
void usbdac_ui_set_demo(UsbDacUI *u, const char *which) ;
void usbdac_ui_set_unavailable(UsbDacUI *u, const char *reason) ;
void usbdac_ui_status_line(const UsbDacUI *u, char *buf, size_t size) ;
void usbdac_ui_tick(UsbDacUI *u) ;

/* ---- usbdac_shell.c ---- */
void usbdac_ask_exit(UsbDacUI *u) ;
void usbdac_buf_chip_cb(lv_event_t *e) ;
void usbdac_chip_style(lv_obj_t *chip, int selected) ;
void usbdac_dialog_cancel_cb(lv_event_t *e) ;
void usbdac_dialog_hide(UsbDacUI *u) ;
void usbdac_dialog_ok_cb(lv_event_t *e) ;
void usbdac_dialog_show(UsbDacUI *u, const char *title, const char *body) ;
void usbdac_left_cb(lv_event_t *e) ;
lv_obj_t *make_chip(UsbDacUI *u, lv_obj_t *parent, int x, int y,
                           const char *text, lv_event_cb_t cb) ;
void usbdac_make_shell(UsbDacUI *u, lv_obj_t *parent) ;
void usbdac_right_cb(lv_event_t *e) ;
void usbdac_scope_chip_cb(lv_event_t *e) ;
void usbdac_settings_card_cb(lv_event_t *e) ;
void usbdac_settings_create(UsbDacUI *u, lv_obj_t *ov) ;
void usbdac_settings_hide(UsbDacUI *u) ;
void usbdac_settings_hide_cb(lv_event_t *e) ;
void usbdac_settings_refresh(UsbDacUI *u) ;
void usbdac_settings_shade_cb(lv_event_t *e) ;
void usbdac_settings_show(UsbDacUI *u) ;

/* ---- usbdac_ui.c ---- */
void usbdac_clear_dynamic(UsbDacUI *u) ;
void usbdac_update_active_fields(UsbDacUI *u) ;

/* ---- usbdac_pages.c ---- */
void usbdac_activate_cb(lv_event_t *e) ;
void add_detail_row(UsbDacUI *u, int y, const char *title,
                           const char *value) ;
void usbdac_build_active(UsbDacUI *u, int streaming) ;
void usbdac_build_connecting(UsbDacUI *u) ;
void usbdac_build_details(UsbDacUI *u) ;
void usbdac_build_fault(UsbDacUI *u, int error) ;
void usbdac_build_off(UsbDacUI *u) ;
void usbdac_close_cb(lv_event_t *e) ;
void usbdac_details_cb(lv_event_t *e) ;
void usbdac_reconnect_cb(lv_event_t *e) ;

#endif /* PLAYER_USBDAC_INTERNAL_H */
