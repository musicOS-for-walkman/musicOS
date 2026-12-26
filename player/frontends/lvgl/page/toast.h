/* page_toast.h - the transient message at the bottom of the screen.
 *
 * Split out of ui.c: a toast is one label and one timer, and it outlived
 * every screen it was drawn over.  ui.c keeps ui_show_toast() as the call
 * everything else uses.
 */
#ifndef PLAYER_PAGE_TOAST_H
#define PLAYER_PAGE_TOAST_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct Toast Toast;

/* `parent` is the screen root, so the toast floats over every layer. */
Toast *toast_create(lv_obj_t *parent, const UiFonts *fonts);

/* Shows `text` and restarts the 1.7 s timer. */
void toast_show(Toast *t, const char *text);

/* Move the toast above later overlays (the full-screen visualizer).  The
 * screen root owns creation order, so a toast shown after the visualizer was
 * built would otherwise stay underneath it. */
void toast_raise(Toast *t);

/* 1 while a message is on screen; the refresh-pacing code treats that as
 * "something is animating". */
int toast_visible(const Toast *t);
lv_obj_t *toast_obj(const Toast *t);

void toast_destroy(Toast *t);

#endif /* PLAYER_PAGE_TOAST_H */
