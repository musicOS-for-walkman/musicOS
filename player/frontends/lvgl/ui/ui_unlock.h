/* ui_unlock.h - "Slide to unlock": a thin track from a knob to a ring.
 *
 * Let go past 65 % of the way and `done` is called, before that the knob
 * glides back.  The element owns the drag; the page owns what unlocking does.
 */
#ifndef PLAYER_UI_UNLOCK_H
#define PLAYER_UI_UNLOCK_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

#define UI_UNLOCK_H 64

typedef struct UiUnlock UiUnlock;

/* As wide as the margins allow; freed with its object. */
UiUnlock *ui_unlock_new(lv_obj_t *parent, int y, const UiFonts *fonts,
                        const char *hint, void (*done)(void *ctx), void *ctx);

/* Knob back to the start; `animate` lets it glide. */
void ui_unlock_reset(UiUnlock *u, int animate);

#endif /* PLAYER_UI_UNLOCK_H */
