/* ui_shell.h - the page header and the full-content page chrome.
 *
 * ui_header() is the one header of every page: a back arrow, the title with an
 * optional quiet line below it and room for one icon button at the right.
 * ui_shell_create() puts it on top of an opaque page with a scrolling body:
 *
 *   overlay (480 x UI_CONTENT_H, opaque C_BG, absorbs clicks)
 *     header  (0, 0, 480 x UI_HEADER_H)
 *     host    (0, UI_HEADER_H, 480 x UI_BODY_H, vertical scroll, no bar)
 */
#ifndef PLAYER_UI_SHELL_H
#define PLAYER_UI_SHELL_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_theme.h"

typedef struct {
    lv_obj_t *back;
    lv_obj_t *right;       /* NULL without right_symbol */
    lv_obj_t *title;
    lv_obj_t *sub;
} UiHeader;

typedef struct {
    const char *title;          /* may be "" */
    const UiFonts *fonts;
    const char *right_symbol;   /* NULL: no button at the right */
    lv_event_cb_t back_cb;
    lv_event_cb_t right_cb;
    void *user;
} UiShellParams;

typedef struct {
    lv_obj_t *overlay;
    lv_obj_t *header;      /* opaque chrome container (snapshot target) */
    lv_obj_t *back_btn;
    lv_obj_t *right_btn;
    lv_obj_t *title;
    lv_obj_t *subtitle;
    lv_obj_t *host;        /* scrolling container; pages add rows here */
} UiShell;

/* `parent` is UI_HEADER_H high or more.  The title area goes back as well.
 * Without `back_cb` there is no arrow and the title starts at the margin. */
void ui_header(UiHeader *out, lv_obj_t *parent, const UiShellParams *params);

/* Set both lines.  Without `sub` (NULL or "") the title is centred. */
void ui_header_set(lv_obj_t *title, lv_obj_t *sub_label, const char *text,
                   const char *sub);

void ui_shell_create(UiShell *out, lv_obj_t *parent, const UiShellParams *params);

#endif /* PLAYER_UI_SHELL_H */
