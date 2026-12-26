/* ui_shell.h - the full-content page chrome shared by settings, browser and
 * the USB DAC page.
 *
 * All three were built by a local `make_shell` of 43/76/76 lines that differed
 * only in the header title placement, the right-hand button and what each page
 * added to the scrolling host afterwards.  The geometry itself (overlay at
 * 480x752, back button 6,18,48,48, right button at x=420/400, divider at
 * UI_HEADER_H-1, scrollable host below) was identical.
 *
 * Layout produced:
 *
 *   overlay (480 x UI_CONTENT_H, opaque C_BG, absorbs clicks)
 *     back_btn  (6, 18, 48, 48)   LV_SYMBOL_LEFT
 *     back_hit  (54, 0, ...x84)   transparent iOS-style target over the title
 *     right_btn (x, 18, 48, 48)   optional utility button (USB DAC gear)
 *     title     (60, 10, 360x40)  or (0, 26, 480x40) when centred
 *     subtitle  (x, 52, ...; x defaults to 60 so it clears the back button)
 *     divider   (0, UI_HEADER_H-1, 480x1)
 *     host      (0, UI_HEADER_H, 480 x UI_BODY_H, vertical scroll, no bar)
 *
 * The pages keep their own member names for now (settings->back_btn,
 * usbdac->left_btn, ...) and copy the returned pointers; folding those into a
 * `UiShell` member is left to the per-page splits (REF-04/REF-06).
 */
#ifndef PLAYER_UI_SHELL_H
#define PLAYER_UI_SHELL_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_theme.h"

typedef struct {
    const char *title;          /* initial title text, may be "" */
    const lv_font_t *title_font;
    const lv_font_t *sub_font;
    const lv_font_t *icon_font; /* glyph font for both round buttons */

    /* 0: title at (60,10) 360x40, left aligned  (settings, browser)
     * 1: title at (0,26) 480x40, centred        (usbdac) */
    int title_center;

    int subtitle_x;             /* 60 by default, usbdac uses 64 */
    int subtitle_hidden;        /* 1: start hidden until a state sets it */

    /* Right-hand round button.  symbol == NULL creates no button. */
    const char *right_symbol;   /* LV_SYMBOL_CLOSE or LV_SYMBOL_SETTINGS */
    int right_x;                /* UI_CLOSE_X (420), usbdac uses 400 */

    lv_event_cb_t back_cb;
    lv_event_cb_t right_cb;
    void *user;
} UiShellParams;

typedef struct {
    lv_obj_t *overlay;
    lv_obj_t *header;      /* opaque chrome container (snapshot target) */
    lv_obj_t *back_btn;
    lv_obj_t *back_hit;    /* transparent title/header target for back_btn */
    lv_obj_t *right_btn;   /* NULL when right_symbol was NULL */
    lv_obj_t *title;
    lv_obj_t *subtitle;
    lv_obj_t *host;        /* scrolling container; pages add rows here */
} UiShell;

void ui_shell_create(UiShell *out, lv_obj_t *parent, const UiShellParams *params);

/* A transparent, clickable rectangle that forwards LV_EVENT_CLICKED to `cb`.
 * Used by the shell (and the playlist header) to make the whole title area
 * behave like an iOS back button without moving or restyling the chevron. */
lv_obj_t *ui_back_hit_area(lv_obj_t *parent, int x, int y, int w, int h,
                           lv_event_cb_t cb, void *user);

#endif /* PLAYER_UI_SHELL_H */
