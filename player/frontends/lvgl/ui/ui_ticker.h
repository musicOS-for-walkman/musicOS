/* ui_ticker.h - one line of text that shortens with "..." and shows the rest
 * by itself while nobody touches the screen.
 *
 * Moving text costs a redraw per step, so it runs only when it can be read:
 * lit, no touch for a moment, and UI_TICKER_PASSES times.  Then it rests at its
 * start until the next touch.  A touch stops it within one step.
 */
#ifndef PLAYER_UI_TICKER_H
#define PLAYER_UI_TICKER_H

#include "lvgl/lvgl.h"

/* `h`: height of one line.  Starts empty and 0 px wide; takes no touches. */
lv_obj_t *ui_ticker_new(lv_obj_t *parent, const lv_font_t *font,
                        lv_color_t color, int y, int h);
/* As wide as its text, at most `w`. */
void ui_ticker_set_max_width(lv_obj_t *ticker, int w);
/* Cheap when nothing changed, so a page may call it every second. */
void ui_ticker_set_text(lv_obj_t *ticker, const char *text);
/* Call about once a second.  `still`: dimmed, off or covered. */
void ui_ticker_tick(lv_obj_t *ticker, int still);

#endif /* PLAYER_UI_TICKER_H */
