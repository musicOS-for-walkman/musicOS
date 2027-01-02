/* ui_widgets.h - the small LVGL constructors every page used to copy.
 *
 * ui.c, settings.c, browser.c, usbdac.c and power_ui.c each had their own
 * `obj_new`, `label_new`, `set_hidden`, `mark_interactive`, `style_pressed` and
 * `label_dot`.  Three of those copies were byte-identical, and the `label_new`
 * copies differed only by one flag (see ui_label_new_overflow).  Keeping one
 * implementation means a styling fix lands on every page at once.
 *
 * See docs/player-module-split.md appendix A.4.
 */
#ifndef PLAYER_UI_WIDGETS_H
#define PLAYER_UI_WIDGETS_H

#include "lvgl/lvgl.h"

/* Plain container with every theme style removed: transparent, no border, no
 * padding, not scrollable.  Position and size are applied explicitly. */
lv_obj_t *ui_obj_new(lv_obj_t *parent, int x, int y, int w, int h);

/* Label positioned at (x, y).  Text is clipped by the label box, which is what
 * page rows and cards rely on. */
lv_obj_t *ui_label_new(lv_obj_t *parent, const char *text, const lv_font_t *font,
                       lv_color_t color, int x, int y);

/* Same, but keeps LV_OBJ_FLAG_OVERFLOW_VISIBLE: the player's own labels sit in
 * absolutely-positioned containers (marquee strips, transport readouts) where
 * the parent must not clip the glyphs.  ui.c used this variant everywhere. */
lv_obj_t *ui_label_new_overflow(lv_obj_t *parent, const char *text,
                                const lv_font_t *font, lv_color_t color,
                                int x, int y);

/* lv_label_set_text reallocates and invalidates even when the string is
 * identical.  The virtualised lists call this per row while scrolling. */
/* Width of one line of `text` in the font of `label`, nothing shortened. */
int ui_text_width(const lv_obj_t *label, const char *text);
void ui_label_set_if_changed(lv_obj_t *label, const char *text);

/* Single-line ellipsis label of a fixed box, clipped to that box. */
void ui_label_dot(lv_obj_t *label, int w, int h, lv_text_align_t align);

/* Same, without clearing LV_OBJ_FLAG_OVERFLOW_VISIBLE. */
void ui_label_dot_overflow(lv_obj_t *label, int w, int h, lv_text_align_t align);

void ui_set_hidden(lv_obj_t *obj, int hidden);

/* Layered opacity: lets a whole subtree fade as one layer. */
void ui_set_layered_opa(lv_obj_t *obj, lv_opa_t opa);

/* Marks an object as an interactive target so gesture code can tell a drag from
 * a tap on a tile/row. */
void ui_mark_interactive(lv_obj_t *obj);

void ui_style_pressed(lv_obj_t *obj, lv_color_t bg);

/* 1 while `obj` or any visible descendant is in LV_STATE_PRESSED.  GPU scenes
 * use this to repaint a texture snapshot as soon as a row/button is touched;
 * the tree is shallow and the search stops at a small depth. */
int ui_obj_pressed_deep(lv_obj_t *obj);

/* ui_button() and the other controls. */
#include "frontends/lvgl/ui/ui_controls.h"

#endif /* PLAYER_UI_WIDGETS_H */
