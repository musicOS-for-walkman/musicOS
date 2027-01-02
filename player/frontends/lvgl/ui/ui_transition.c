#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/ui/ui_motion.h"

#include <stdlib.h>
#include <string.h>


typedef struct {
    lv_obj_t *overlay;
    lv_obj_t *image;
    lv_obj_t *animated;
    lv_obj_t *blocker;
    lv_draw_buf_t *snap;
    int restore_overlay;   /* page/slide: make the live overlay visible at x=0 */
    int remaining;
    UiTransitionDone done;
    void *done_ctx;
} Transition;

static int g_busy;
static Transition *g_cur;

static void transition_cleanup(Transition *t);

int ui_transition_busy(void) { return g_busy; }

void ui_transition_finish(void) {
    Transition *t = g_cur;
    if (!t) return;
    if (t->animated) lv_anim_delete(t->animated, NULL);
    if (t->image && t->image != t->animated) lv_anim_delete(t->image, NULL);
    transition_cleanup(t);
}

void ui_transition_finish_of(const lv_obj_t *obj) {
    if (g_cur && g_cur->overlay == obj) ui_transition_finish();
}

static void transition_anim_cb(void *var, int32_t value) {
    lv_obj_set_x((lv_obj_t *)var, value);
}

static void transition_cleanup(Transition *t) {
    if (!t) return;
    if (t->image) lv_obj_delete(t->image);
    if (t->blocker) lv_obj_delete(t->blocker);
    if (t->restore_overlay && t->overlay) {
        lv_obj_set_x(t->overlay, 0);
        ui_set_hidden(t->overlay, 0);
        lv_obj_move_foreground(t->overlay);
    }
    if (t->snap) lv_draw_buf_destroy(t->snap);
    if (g_cur == t) g_cur = NULL;
    UiTransitionDone done = t->done;
    void *ctx = t->done_ctx;
    free(t);
    g_busy = 0;
    if (done) done(ctx);
}

static void transition_done_cb(lv_anim_t *a) {
    Transition *t = (Transition *)lv_anim_get_user_data(a);
    if (!t) return;
    if (--t->remaining > 0) return;
    transition_cleanup(t);
}

/* The animation needs a per-animation user_data pointer. */
static void anim_with_ctx(lv_obj_t *obj, int32_t from, int32_t to,
                          Transition *t) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, transition_anim_cb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, UI_T_BASE);
    lv_anim_set_path_cb(&a, UI_EASE_OUT);
    lv_anim_set_user_data(&a, t);
    lv_anim_set_completed_cb(&a, transition_done_cb);
    lv_anim_start(&a);
}

/* Page navigation: exactly one live object moves.
 *
 *   forward (+1): snapshot the old page as a static image underneath, build
 *                 the new page in the overlay, then slide the whole overlay
 *                 in from the right.  The old screen never moves.
 *   back    (-1): snapshot the current page above the overlay, build the
 *                 parent underneath, then slide only the snapshot out.  The
 *                 parent page is already static and never moves.
 */
int ui_transition_page(lv_obj_t *overlay, lv_obj_t *content, int direction,
                       UiTransitionBuild build, void *build_ctx,
                       UiTransitionDone done, void *done_ctx) {
    (void)content;
    if (!overlay || ui_transition_busy()) return 0;
    lv_obj_t *parent = lv_obj_get_parent(overlay);
    if (!parent) return 0;
    direction = direction >= 0 ? 1 : -1;

    lv_obj_update_layout(overlay);
    lv_draw_buf_t *snap = lv_snapshot_take(overlay, LV_COLOR_FORMAT_RGB565);
    if (!snap) return 0;

    Transition *t = calloc(1, sizeof(*t));
    if (!t) {
        lv_draw_buf_destroy(snap);
        return 0;
    }
    t->overlay = overlay;
    t->snap = snap;
    t->restore_overlay = 1;
    t->done = done;
    t->done_ctx = done_ctx;

    t->image = lv_image_create(parent);
    lv_image_set_src(t->image, snap);
    /* lv_obj_get_*() are physical pixels and lv_obj_set_pos() scales its
     * arguments, so the overlay offset must be un-scaled first (P1-06). */
    lv_obj_set_pos(t->image, ui_un(lv_obj_get_x(overlay)),
                   ui_un(lv_obj_get_y(overlay)));
    lv_obj_add_flag(t->image, LV_OBJ_FLAG_CLICKABLE);

    g_busy = 1;
    g_cur = t;
    t->remaining = 1;

    if (direction > 0) {
        /* Old page image stays put; the new overlay is the only moving part. */
        lv_obj_move_foreground(t->image);
        lv_obj_move_foreground(overlay);
        ui_set_hidden(overlay, 1);
        if (build) build(build_ctx);
        lv_obj_set_x(overlay, UI_SCREEN_W);
        ui_set_hidden(overlay, 0);
        lv_obj_move_foreground(overlay);
        t->animated = overlay;
        anim_with_ctx(overlay, UI_SCREEN_W, 0, t);
    } else {
        /* Current page image slides out over the rebuilt parent page. */
        lv_obj_move_foreground(t->image);
        if (build) build(build_ctx);
        t->animated = t->image;
        anim_with_ctx(t->image, 0, UI_SCREEN_W, t);
    }
    return 1;
}

/* First open: the home page is the backdrop and only the overlay moves. */
int ui_transition_slide_in(lv_obj_t *obj) {
#ifdef MUSICOS_HOST
    /* Keep --dump/screenshot states deterministic in the desktop build. */
    (void)obj;
    return 0;
#endif
    if (!obj || ui_transition_busy()) return 0;
    Transition *t = calloc(1, sizeof(*t));
    if (!t) return 0;
    t->overlay = obj;
    t->animated = obj;
    t->restore_overlay = 1;
    t->remaining = 1;
    g_busy = 1;
    g_cur = t;
    lv_obj_set_x(obj, UI_SCREEN_W);
    anim_with_ctx(obj, UI_SCREEN_W, 0, t);
    return 1;
}

/* Root close needs the home page to be the real backdrop.  A snapshot image
 * left inside the opaque overlay would reveal the overlay's own background
 * while sliding; reparent the image above the home content, hide the overlay,
 * and let LVGL repaint the live home underneath.  Only the image moves. */
int ui_transition_close(lv_obj_t *overlay, UiTransitionDone done,
                        void *done_ctx) {
    if (!overlay || ui_transition_busy()) return 0;
    lv_obj_t *parent = lv_obj_get_parent(overlay);
    if (!parent) return 0;

    Transition *t = calloc(1, sizeof(*t));
    if (!t) return 0;
    t->overlay = overlay;
    t->done = done;
    t->done_ctx = done_ctx;

    g_cur = t;
    lv_obj_update_layout(overlay);
    t->snap = lv_snapshot_take(overlay, LV_COLOR_FORMAT_RGB565);
    if (!t->snap) {
        /* g_cur was already published: freeing without clearing it left a
         * dangling pointer that ui_transition_finish() later dereferenced
         * (2026-11-24 review UI-01). */
        if (g_cur == t) g_cur = NULL;
        free(t);
        return 0;
    }

    /* Keep the live home page from taking presses while the old page is
     * still sliding over it. */
    t->blocker = lv_obj_create(parent);
    lv_obj_remove_style_all(t->blocker);
    lv_obj_set_pos(t->blocker, 0, 0);
    lv_obj_set_size(t->blocker, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_add_flag(t->blocker, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_foreground(t->blocker);

    t->image = lv_image_create(parent);
    lv_image_set_src(t->image, t->snap);
    /* lv_obj_get_*() are physical pixels and lv_obj_set_pos() scales its
     * arguments, so the overlay offset must be un-scaled first (P1-06). */
    lv_obj_set_pos(t->image, ui_un(lv_obj_get_x(overlay)),
                   ui_un(lv_obj_get_y(overlay)));
    lv_obj_add_flag(t->image, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_foreground(t->image);

    /* The live home is now the backdrop; the snapshot alone is the closing
     * page.  Invalidate so LVGL paints the home page during the animation. */
    ui_set_hidden(overlay, 1);
    lv_obj_invalidate(parent);

    g_busy = 1;
    t->remaining = 1;
    anim_with_ctx(t->image, 0, UI_SCREEN_W, t);
    return 1;
}
