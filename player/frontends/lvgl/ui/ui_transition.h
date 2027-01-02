#ifndef PLAYER_UI_TRANSITION_H
#define PLAYER_UI_TRANSITION_H

#include "lvgl/lvgl.h"

/* Snapshot-based page transition.  The current overlay is captured, the
 * caller rebuilds the next page in `content`, then the old bitmap and the new
 * content slide in opposite directions.  Only one transition may run at a
 * time; callers should ignore navigation while ui_transition_busy(). */
typedef void (*UiTransitionBuild)(void *ctx);
typedef void (*UiTransitionDone)(void *ctx);

int  ui_transition_busy(void);
int  ui_transition_page(lv_obj_t *overlay, lv_obj_t *content, int direction,
                        UiTransitionBuild build, void *build_ctx,
                        UiTransitionDone done, void *done_ctx);
/* direction: +1 new page enters from the right, -1 parent enters from left */
int  ui_transition_close(lv_obj_t *overlay, UiTransitionDone done, void *done_ctx);
/* Slide an overlay in from the right without a snapshot (first open). */
int  ui_transition_slide_in(lv_obj_t *obj);
/* Complete the running transition immediately (used by deterministic dumps). */
void ui_transition_finish(void);
/* The same, only when it is `obj` that slides: call it before deleting `obj`. */
void ui_transition_finish_of(const lv_obj_t *obj);

#endif
