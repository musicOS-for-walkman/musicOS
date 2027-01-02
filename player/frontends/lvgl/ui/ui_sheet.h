/* ui_sheet.h - the surface that comes up from the bottom edge: details of one
 * thing, or a short list to pick from.
 *
 * ui_sheet() is the bare surface with its grip line.  ui_sheet_open() adds the
 * scrim, the head (title, one quiet line, close button) and a scrolling body.
 */
#ifndef PLAYER_UI_SHEET_H
#define PLAYER_UI_SHEET_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

#define UI_SHEET_HEAD 92
#define UI_SHEET_MAX  (UI_CONTENT_H - UI_TOUCH)   /* leaves room to tap it away */

lv_obj_t *ui_sheet(lv_obj_t *parent, int h);

typedef struct {
    lv_obj_t *shade;    /* delete it to close, or hide it */
    lv_obj_t *sheet;
    lv_obj_t *title;
    lv_obj_t *sub;      /* NULL without `sub` */
    lv_obj_t *body;     /* UI_SCREEN_W wide, below UI_SHEET_HEAD */
} UiSheet;

/* `parent` is UI_CONTENT_H high.  `close_cb` gets a tap on the scrim and on the
 * close button. */
void ui_sheet_open(UiSheet *out, lv_obj_t *parent, const UiFonts *fonts, int h,
                   const char *title, const char *sub, lv_event_cb_t close_cb,
                   void *user);

#endif /* PLAYER_UI_SHEET_H */
