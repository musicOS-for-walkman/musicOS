/* page_pull.c - see page_pull.h.
 *
 * One gesture, one state object.  Everything here used to be PlayerUI fields;
 * the mapping from the finger's travel to the pull value is the same maths as
 * before, because the breakpoints and the easing are what the frame diffs were
 * recorded against.
 */
#include "frontends/lvgl/page/pull.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_scale.h"

#include "frontends/lvgl/page/cover.h"
#include "frontends/lvgl/page/mini.h"
#include "frontends/lvgl/page/nowplaying.h"
#include "frontends/lvgl/page/quick.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* Snap points and spans are shared with page/quick.c via ui/ui_theme.h. */

static void pull_content_cb(lv_event_t *e);
static void pull_tiles_cb(lv_event_t *e);

struct Pull {
    PullParams p;

    double value;
    int dragging;
    int armed;
    int from_tile;
    int polling;
    int suppress_click;
    lv_indev_t *indev;
    int start_y;
    double start_pull;
    int start_quick;
    uint32_t start_tick;
    int last_dy;
    int animating;
    lv_timer_t *timer;
};

static void pull_relayout(Pull *p) {
    double pull = p->value;
    if (pull < -1) pull = -1;
    if (pull > 1) pull = 1;
    double e = pull > 0 ? pull : 0;
    double m = pull < 0 ? -pull : 0;

    int cover_size = 168 + (int)(280.0 * e * e);

    cover_art_layout(p->p.cover, cover_size);
    nowplaying_set_pull(p->p.nowplaying, pull, cover_size);
    quick_menu_set_pull(p->p.quick, pull, p->dragging);

    /* Push the whole player block up in lockstep with the quick menu. The
     * quick menu's black backdrop is only a background; it must not be used to
     * cover upper content that is still in place. Once the player has slid
     * under the mini row it is hidden. */
    int player_push = (int)(UI_QUICK_SPAN_MINI * m);
    lv_obj_set_pos(p->p.player_layer, 0, -player_push);

    /* The player block slides under the mini row and is hidden once it has
     * fully arrived. */
    ui_set_hidden(p->p.player_layer, m >= 0.995);
    mini_player_set_pull(p->p.mini, pull);

    if (p->p.on_layout) p->p.on_layout(p->p.ctx);
}

static void pull_anim_cb(void *var, int32_t value) {
    Pull *p = (Pull *)var;
    p->value = value / 1000.0;
    pull_relayout(p);
}

static const int PULL_BREAKPOINTS[3] = { -1, 0, 1 };

static int nearest_breakpoint(double pull) {
    return pull <= (double)PULL_BREAKPOINTS[0] + 0.5 ? PULL_BREAKPOINTS[0]
         : pull >= (double)PULL_BREAKPOINTS[2] - 0.5 ? PULL_BREAKPOINTS[2]
         : PULL_BREAKPOINTS[1];
}

static void snap_anim_done(lv_anim_t *a) {
    Pull *p = (Pull *)a->var;
    if (p) p->animating = 0;
}

static void snap_pull_to(Pull *p, int target) {
    if (target < -1) target = -1;
    if (target > 1) target = 1;
    lv_anim_delete(p, pull_anim_cb);
    p->animating = 0;
    LOG_I("ui", "snap pull=%.2f target=%d\n", p->value, target);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, p);
    lv_anim_set_exec_cb(&a, pull_anim_cb);
    lv_anim_set_values(&a, (int32_t)(p->value * 1000), target * 1000);
    lv_anim_set_duration(&a, 280);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, snap_anim_done);
    lv_anim_start(&a);
    p->animating = 1;
}

static int target_is_inside(lv_obj_t *target, lv_obj_t *ancestor) {
    lv_obj_t *o = target;
    while (o) {
        if (o == ancestor) return 1;
        o = lv_obj_get_parent(o);
    }
    return 0;
}

static int target_is_interactive(Pull *p, lv_obj_t *target) {
    lv_obj_t *o = target;
    while (o && o != p->p.content) {
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_USER_1)) return 1;
        o = lv_obj_get_parent(o);
    }
    return 0;
}

static void pull_timer_cb(lv_timer_t *t) {
    Pull *p = (Pull *)lv_timer_get_user_data(t);
    if (!p || !p->polling) { lv_timer_pause(t); return; }
    lv_indev_t *indev = p->indev;
    if (!indev || lv_indev_get_state(indev) == LV_INDEV_STATE_RELEASED) {
        if (p->dragging) {
            uint32_t dt = lv_tick_get() - p->start_tick;
            int dy = p->last_dy;
            double vel = dt ? fabs((double)dy) / (double)dt : 0;
            int target = nearest_breakpoint(p->value);
            if (dt <= 350 && abs(dy) >= 10 && vel >= 0.10) {
                int start_bp = nearest_breakpoint(p->start_pull);
                target = start_bp + (dy < 0 ? -1 : 1);
                if (target < -1) target = -1;
                if (target > 1) target = 1;
            }
            snap_pull_to(p, target);
        }
        p->armed = 0;
        p->dragging = 0;
        p->from_tile = 0;
        p->polling = 0;
        p->indev = NULL;
        pull_relayout(p);
        lv_timer_pause(t);
        return;
    }
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    /* Touch coordinates are physical pixels; the gesture maths below is in
     * design units (the event path already uses ui_un()) (P1-06). */
    int dy = ui_un(pt.y - p->start_y);
    if (!p->dragging) {
        if (dy < -2) {
            /* Upward drag belongs to the scroll list.  Swallow the click that
             * would otherwise open the tile the drag started on. */
            p->armed = 0;
            p->from_tile = 0;
            p->polling = 0;
            p->indev = NULL;
            p->suppress_click = 1;
            lv_timer_pause(t);
            return;
        }
        if (abs(dy) < 3) return;
        p->dragging = 1;
        p->suppress_click = 1;
        quick_menu_set_scrollable(p->p.quick, 0);
    }
    int q = p->start_quick + dy;
    if (q < UI_QUICK_TOP_MINI) q = UI_QUICK_TOP_MINI;
    int qmax = p->start_pull <= -0.5 ? UI_QUICK_TOP_COMPACT : UI_QUICK_TOP_EXPANDED;
    if (q > qmax) q = qmax;
    double next;
    if (q >= UI_QUICK_TOP_COMPACT) {
        double tt = (double)(q - UI_QUICK_TOP_COMPACT) / UI_QUICK_SPAN_EXPANDED;
        next = pow(tt, 2.0 / 3.0);
    } else {
        next = -(double)(UI_QUICK_TOP_COMPACT - q) / UI_QUICK_SPAN_MINI;
    }
    if (next < -1) next = -1;
    if (next > 1) next = 1;
    p->last_dy = dy;
    p->value = next;
    pull_relayout(p);
}

static void pull_tiles_cb(lv_event_t *e) {
    Pull *p = (Pull *)lv_event_get_user_data(e);
    if (!p || lv_event_get_code(e) != LV_EVENT_PRESSED) return;
    if (p->polling) return;
    if (p->value > -0.5) return;
    p->from_tile = 1;
    p->armed = 1;
    p->dragging = 0;
    p->last_dy = 0;
    p->suppress_click = 0;
    lv_indev_t *indev = lv_event_get_indev(e);
    p->indev = indev;
    if (indev) {
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);
        p->start_y = pt.y;
    }
    p->start_pull = p->value;
    p->start_quick = ui_un(lv_obj_get_y(quick_menu_layer(p->p.quick)));
    p->start_tick = lv_tick_get();
    p->polling = 1;
    if (p->timer) lv_timer_resume(p->timer);
}

static void pull_content_cb(lv_event_t *e) {
    Pull *p = (Pull *)lv_event_get_user_data(e);
    if (!p) return;
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_PRESSED) {
        p->suppress_click = 0;
        p->armed = 0;
        p->dragging = 0;
        p->from_tile = 0;
        p->last_dy = 0;
        lv_obj_t *target = lv_event_get_target(e);
        /* In mini, the scroll container handles tile gestures directly. */
        if (quick_menu_tiles(p->p.quick) &&
            lv_obj_has_flag(quick_menu_tiles(p->p.quick), LV_OBJ_FLAG_SCROLLABLE) &&
            target_is_inside(target, quick_menu_tiles(p->p.quick))) return;
        int interactive = target_is_interactive(p, target);
        if (interactive) {
            /* In mini, a downward drag on a tile at scroll-top is also a
             * request to leave mini. A scrolled list keeps normal scrolling. */
            if (p->value <= -0.5 && target_is_inside(target, quick_menu_tiles(p->p.quick)) &&
                lv_obj_get_scroll_y(quick_menu_tiles(p->p.quick)) <= 0) {
                p->from_tile = 1;
            } else {
                return;
            }
        }
        p->armed = 1;
        p->start_y = 0;
        lv_indev_t *indev = lv_event_get_indev(e);
        if (indev) {
            lv_point_t pt;
            lv_indev_get_point(indev, &pt);
            p->start_y = pt.y;
        }
        p->start_pull = p->value;
        p->start_quick = ui_un(lv_obj_get_y(quick_menu_layer(p->p.quick)));
        p->start_tick = lv_tick_get();
        lv_anim_delete(p, pull_anim_cb);
        p->animating = 0;
    } else if (code == LV_EVENT_PRESSING) {
        if (!p->armed) return;
        lv_indev_t *indev = lv_event_get_indev(e);
        if (!indev) return;
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);
        int dy = ui_un(pt.y - p->start_y);
        if (!p->dragging) {
            if (p->from_tile && dy <= 0) {
                /* Upward drag on a tile belongs to the scroll list.  The
                 * release must not be delivered as a click to the tile (for
                 * example EQ): the gesture was a scroll, not a tap. */
                p->armed = 0;
                p->from_tile = 0;
                p->suppress_click = 1;
                return;
            }
            if (abs(dy) < 3) return;
            p->dragging = 1;
            p->suppress_click = 1;
        }
        int q = p->start_quick + dy;
        if (q < UI_QUICK_TOP_MINI) q = UI_QUICK_TOP_MINI;
        int qmax = p->start_pull <= -0.5 ? UI_QUICK_TOP_COMPACT : UI_QUICK_TOP_EXPANDED;
        if (q > qmax) q = qmax;
        double next;
        if (q >= UI_QUICK_TOP_COMPACT) {
            double t = (double)(q - UI_QUICK_TOP_COMPACT) / UI_QUICK_SPAN_EXPANDED;
            next = pow(t, 2.0 / 3.0);
        } else {
            next = -(double)(UI_QUICK_TOP_COMPACT - q) / UI_QUICK_SPAN_MINI;
        }
        if (next < -1) next = -1;
        if (next > 1) next = 1;
        p->last_dy = dy;
        p->value = next;
        pull_relayout(p);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (p->dragging) {
            uint32_t dt = lv_tick_get() - p->start_tick;
            int dy = p->last_dy;
            double vel = dt ? fabs((double)dy) / (double)dt : 0; /* px/ms */
            int target = nearest_breakpoint(p->value);
            /* Use raw finger travel for flick detection: the pull mapping is
             * nonlinear and compresses movement near the expanded endpoint. */
            if (dt <= 350 && abs(dy) >= 10 && vel >= 0.10) {
                int start_bp = nearest_breakpoint(p->start_pull);
                target = start_bp + (dy < 0 ? -1 : 1);
                if (target < -1) target = -1;
                if (target > 1) target = 1;
                LOG_I("ui", "flick dt=%ums dy=%d vel=%.2f start=%d target=%d\n",
                        (unsigned)dt, dy, vel, start_bp, target);
            }
            LOG_I("ui", "release pull=%.2f dt=%ums dy=%d vel=%.2f target=%d\n",
                    p->value, (unsigned)dt, dy, vel, target);
            snap_pull_to(p, target);
        }
        p->armed = 0;
        p->dragging = 0;
        pull_relayout(p); /* ensure mini scroll mode is applied even if snap was a no-op */
    }
}

/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

static void pull_timer_cb(lv_timer_t *t);

Pull *pull_create(const PullParams *params) {
    if (!params || !params->content) return NULL;
    Pull *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->p = *params;

    p->timer = lv_timer_create(pull_timer_cb, 16, p);
    lv_timer_pause(p->timer);

    lv_obj_add_event_cb(p->p.content, pull_content_cb, LV_EVENT_PRESSED, p);
    lv_obj_add_event_cb(p->p.content, pull_content_cb, LV_EVENT_PRESSING, p);
    lv_obj_add_event_cb(p->p.content, pull_content_cb, LV_EVENT_RELEASED, p);
    lv_obj_add_event_cb(p->p.content, pull_content_cb, LV_EVENT_PRESS_LOST, p);
    return p;
}

void pull_attach_tiles(Pull *p, lv_obj_t *tiles) {
    if (!p || !tiles) return;
    lv_obj_add_event_cb(tiles, pull_tiles_cb, LV_EVENT_PRESSED, p);
}

int pull_is_moving(const Pull *p) {
    if (!p) return 0;
    return p->dragging || p->polling || p->animating;
}

double pull_value(const Pull *p) {
    return p ? p->value : 0.0;
}

void pull_set(Pull *p, double value) {
    if (!p) return;
    if (value < -1) value = -1;
    if (value > 1) value = 1;
    lv_anim_delete(p, pull_anim_cb);
    p->value = value;
    pull_relayout(p);
}

int pull_take_suppress_click(Pull *p) {
    if (!p || !p->suppress_click) return 0;
    p->suppress_click = 0;
    return 1;
}

void pull_destroy(Pull *p) {
    if (!p) return;
    if (p->timer) {
        lv_timer_delete(p->timer);
        p->timer = NULL;
    }
    /* Widgets and the content callbacks belong to ui.c's tree. */
    free(p);
}
