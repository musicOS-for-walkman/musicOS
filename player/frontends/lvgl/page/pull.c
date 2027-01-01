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

/* Minimum vertical travel (design units) before a press becomes a pull drag. */
#define PULL_DRAG_THRESHOLD    3
/* Downward travel (design units) from scroll_y == 0 inside tiles before
 * handing off to the 3-stage pull sheet. Kept below LVGL's 10 px scroll_limit
 * so fast downward flicks still intercept before LVGL starts scrolling, while
 * tolerating small touch jitter at the start of an upward scroll. */
#define PULL_TILE_DOWN_SLOP    6
/* Finger travel (design units) inside tiles that marks the gesture as a drag
 * rather than a tap even when the grid has no scroll overflow (e.g. More). */
#define PULL_TAP_SLOP          8
/* Extra downward travel (design units) past scroll_y == 0 required to hand off
 * from a scrolled tile list to the 3-stage sheet. Keeps fast scroll-to-top
 * flings from accidentally dismissing mini while slow drags hand off smoothly. */
#define PULL_HANDOFF_DEADZONE  18

static void pull_content_cb(lv_event_t *e);
static void pull_tiles_cb(lv_event_t *e);

struct Pull {
    PullParams p;

    double value;
    int dragging;
    int armed;
    int polling;
    int suppress_click;

    /* Nested-scroll tracking while a press is active inside mini's scrollable
     * tile container. */
    int tile_watch;      /* press started inside scrollable tiles in mini */
    int tile_scrolled;   /* list was scrolled (scroll_y > 0 or coasting) */
    int tile_handoff;    /* current pull drag was handed off from list scroll */
    int tile_top_valid;  /* 1 once tile_top_y is anchored at scroll_y <= 0 */
    int tile_top_y;      /* physical y where scroll_y reached 0 (or press y) */
    int tile_prev_y;     /* previous physical y while tile_watch is active */

    /* Seamless upward continuation from 3-stage pull into tile list scroll. */
    int start_scroll_y;      /* design-unit tiles scroll_y when pull started */
    int overflow_scroll;     /* 1 while drag is past mini scrolling tiles */
    int drag_prev_y;         /* previous physical y for release velocity */
    uint32_t drag_prev_tick; /* tick of drag_prev_y sample */
    double scroll_vel_y;     /* smoothed upward scroll vel (design px/ms) */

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
    quick_menu_set_pull(p->p.quick, pull, pull_is_moving(p));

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
    if (!p) return;
    p->animating = 0;
    pull_relayout(p);
}

static void snap_pull_to(Pull *p, int target) {
    if (target < -1) target = -1;
    if (target > 1) target = 1;
    lv_anim_delete(p, pull_anim_cb);
    p->animating = 0;
    LOG_I("ui", "snap pull=%.2f target=%d\n", p->value, target);
    lv_obj_t *tiles = quick_menu_tiles(p->p.quick);
    if (target >= 0 && tiles && lv_obj_get_scroll_y(tiles) != 0) {
        lv_obj_scroll_to_y(tiles, 0, LV_ANIM_ON);
    }
    if (fabs(p->value - (double)target) < 0.001) {
        p->value = (double)target;
        pull_relayout(p);
        return;
    }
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

static void apply_pull_drag(Pull *p, int cur_y) {
    /* Touch coordinates are physical pixels; the gesture maths below is in
     * design units (P1-06). */
    uint32_t now = lv_tick_get();
    uint32_t dt = now - p->drag_prev_tick;
    if (dt > 0) {
        /* Positive scroll_vel_y means finger moving upward (increasing scroll_y). */
        double inst = (double)ui_un(p->drag_prev_y - cur_y) / (double)dt;
        p->scroll_vel_y = p->scroll_vel_y * 0.5 + inst * 0.5;
        p->drag_prev_y = cur_y;
        p->drag_prev_tick = now;
    }

    int dy = ui_un(cur_y - p->start_y);
    int raw_q = p->start_quick + dy;
    int q = raw_q;
    if (q < UI_QUICK_TOP_MINI) q = UI_QUICK_TOP_MINI;
    if (q > UI_QUICK_TOP_EXPANDED) q = UI_QUICK_TOP_EXPANDED;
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

    lv_obj_t *tiles = quick_menu_tiles(p->p.quick);
    if (!tiles) return;
    if (raw_q < UI_QUICK_TOP_MINI) {
        /* Seamless upward continuation from 3-stage pull into tile scrolling.
         * Refresh layout first so tiles reflects its full mini viewport height. */
        int want_sy = p->start_scroll_y + (UI_QUICK_TOP_MINI - raw_q);
        if (want_sy < 0) want_sy = 0;
        lv_obj_update_layout(tiles);
        lv_obj_scroll_to_y(tiles, ui_sz(want_sy), LV_ANIM_OFF);
        int actual_sy = ui_un((int)lv_obj_get_scroll_y(tiles));
        if (actual_sy < want_sy) {
            /* Hit list bottom: pull start_y along so reversing downward
             * responds immediately without dead travel. */
            p->start_y -= ui_sz(want_sy - actual_sy);
        }
        p->overflow_scroll = 1;
    } else if (p->overflow_scroll) {
        /* Reversed downward out of upward overflow back into pull range. */
        lv_obj_scroll_to_y(tiles, ui_sz(p->start_scroll_y), LV_ANIM_OFF);
        p->overflow_scroll = 0;
    }
}

static void finish_pull_release(Pull *p) {
    uint32_t dt = lv_tick_get() - p->start_tick;
    int dy = p->last_dy;
    double vel = dt ? fabs((double)dy) / (double)dt : 0; /* px/ms */
    int target = nearest_breakpoint(p->value);
    lv_obj_t *tiles = quick_menu_tiles(p->p.quick);

    if (p->overflow_scroll) {
        target = -1;
    } else if (p->tile_handoff) {
        /* Handoff from a scrolled list: ignore short flicks so a fast
         * scroll-to-top fling stays in mini, while a deliberate continuous
         * pull can land in compact (>= 40% of mini span) or continue all the
         * way into expanded (>= 0.5). */
        if (p->value >= 0.5) target = 1;
        else if (p->value >= -0.60) target = 0;
        else target = -1;
    } else if (dt <= 350 && abs(dy) >= 10 && vel >= 0.10) {
        /* Use raw finger travel for flick detection: the pull mapping is
         * nonlinear and compresses movement near the expanded endpoint. */
        int start_bp = nearest_breakpoint(p->start_pull);
        int flick_target = start_bp + (dy < 0 ? -1 : 1);
        if (flick_target < -1) flick_target = -1;
        if (flick_target > 1) flick_target = 1;
        /* Never let a flick pull back against a drag that already crossed
         * more than one breakpoint in the same direction. */
        if ((dy < 0 && flick_target < target) || (dy > 0 && flick_target > target)) {
            target = flick_target;
        }
        LOG_I("ui", "flick dt=%ums dy=%d vel=%.2f start=%d target=%d\n",
                (unsigned)dt, dy, vel, start_bp, target);
    }
    LOG_I("ui", "release pull=%.2f dt=%ums dy=%d vel=%.2f target=%d\n",
            p->value, (unsigned)dt, dy, vel, target);
    snap_pull_to(p, target);

    /* Carry recent velocity into the tile list when releasing out of a
     * continuous upward pull-to-scroll drag. */
    if (p->overflow_scroll && tiles &&
        lv_tick_get() - p->drag_prev_tick <= 80 &&
        fabs(p->scroll_vel_y) >= 0.15) {
        int cur_sy = ui_un((int)lv_obj_get_scroll_y(tiles));
        int coast = (int)(p->scroll_vel_y * 180.0);
        if (coast > 600) coast = 600;
        if (coast < -600) coast = -600;
        int dest = cur_sy + coast;
        if (dest < 0) dest = 0;
        if (dest != cur_sy) {
            lv_obj_scroll_to_y(tiles, ui_sz(dest), LV_ANIM_ON);
        }
    }
}

static void handoff_tile_to_pull(Pull *p, lv_obj_t *tiles, lv_indev_t *indev,
                                 int cur_y, int from_scroll) {
    p->tile_watch = 0;
    p->tile_scrolled = 0;
    p->tile_top_valid = 0;
    p->tile_handoff = from_scroll ? 1 : 0;
    p->armed = 1;
    p->dragging = 1;
    p->polling = 1;
    p->suppress_click = 1;
    p->indev = indev;
    p->start_pull = p->value;
    p->start_quick = ui_un(lv_obj_get_y(quick_menu_layer(p->p.quick)));
    p->start_scroll_y = tiles ? ui_un((int)lv_obj_get_scroll_y(tiles)) : 0;
    p->overflow_scroll = 0;
    if (from_scroll) {
        p->start_y = cur_y;
        p->start_tick = lv_tick_get();
    } else {
        p->start_y = p->tile_top_y;
    }
    p->drag_prev_y = cur_y;
    p->drag_prev_tick = lv_tick_get();
    p->scroll_vel_y = 0.0;
    p->last_dy = 0;

    lv_anim_delete(p, pull_anim_cb);
    p->animating = 0;
    lv_obj_stop_scroll_anim(tiles);
    quick_menu_set_scrollable(p->p.quick, 0);
    /* Reset LVGL's active press and scroll_obj synchronously before
     * lv_indev_scroll_handler() runs on this frame, then wait for release so
     * LVGL cannot start scroll throw or fire CLICKED when the finger lifts. */
    lv_indev_reset(indev, NULL);
    lv_indev_wait_release(indev);

    apply_pull_drag(p, cur_y);
    if (p->timer) lv_timer_resume(p->timer);
}

static void pull_timer_cb(lv_timer_t *t) {
    Pull *p = (Pull *)lv_timer_get_user_data(t);
    if (!p || !p->polling) { lv_timer_pause(t); return; }
    lv_indev_t *indev = p->indev;
    if (!indev || lv_indev_get_state(indev) == LV_INDEV_STATE_RELEASED) {
        if (p->dragging) finish_pull_release(p);
        p->armed = 0;
        p->dragging = 0;
        p->tile_handoff = 0;
        p->overflow_scroll = 0;
        p->scroll_vel_y = 0.0;
        p->polling = 0;
        p->indev = NULL;
        pull_relayout(p);
        lv_timer_pause(t);
        return;
    }
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    apply_pull_drag(p, pt.y);
}

static void pull_tiles_cb(lv_event_t *e) {
    Pull *p = (Pull *)lv_event_get_user_data(e);
    if (!p) return;
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *tiles = quick_menu_tiles(p->p.quick);
    if (!tiles) return;

    if (code == LV_EVENT_PRESSED) {
        if (p->polling || p->dragging || p->animating) return;
        if (p->value > -0.5) return;
        if (!lv_obj_has_flag(tiles, LV_OBJ_FLAG_SCROLLABLE)) return;
        lv_indev_t *indev = lv_event_get_indev(e);
        if (!indev) return;
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);

        int32_t sy = lv_obj_get_scroll_y(tiles);
        int scrolling = lv_obj_is_scrolling(tiles) ? 1 : 0;

        p->tile_watch = 1;
        p->tile_scrolled = (sy > 0 || scrolling) ? 1 : 0;
        p->tile_handoff = 0;
        p->tile_top_valid = (sy <= 0 && !scrolling) ? 1 : 0;
        p->tile_top_y = pt.y;
        p->tile_prev_y = pt.y;
        p->indev = indev;
        p->start_y = pt.y;
        p->start_pull = p->value;
        p->start_quick = ui_un(lv_obj_get_y(quick_menu_layer(p->p.quick)));
        p->start_tick = lv_tick_get();
        p->last_dy = 0;
        p->suppress_click = 0;
    } else if (code == LV_EVENT_PRESSING) {
        if (!p->tile_watch) return;
        lv_indev_t *indev = lv_event_get_indev(e);
        if (!indev) return;
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);
        if (abs(ui_un(pt.y - p->start_y)) >= PULL_TAP_SLOP) {
            p->suppress_click = 1;
        }
        int step_px = pt.y - p->tile_prev_y;
        int32_t sy = lv_obj_get_scroll_y(tiles);

        /* Still scrolled past the top: let LVGL keep scrolling the list. */
        if (sy > 0) {
            p->tile_scrolled = 1;
            p->tile_top_valid = 0;
            p->tile_prev_y = pt.y;
            return;
        }

        if (!p->tile_scrolled) {
            int dy = ui_un(pt.y - p->tile_top_y);
            if (dy < -PULL_DRAG_THRESHOLD) {
                /* Moving upward scrolls into the list; stay watching so a
                 * reversal back through scroll_y == 0 can hand off smoothly. */
                p->tile_scrolled = 1;
                p->tile_top_valid = 0;
                p->tile_prev_y = pt.y;
                return;
            }
            p->tile_prev_y = pt.y;
            if (dy >= PULL_TILE_DOWN_SLOP) {
                handoff_tile_to_pull(p, tiles, indev, pt.y, 0);
            }
            return;
        }

        /* Dragged back to scroll_y == 0 from a scrolled position. Require
         * extra downward travel past the top before handing off to pull. */
        if (step_px < 0) {
            p->tile_top_valid = 0;
            p->tile_prev_y = pt.y;
            return;
        }
        if (!p->tile_top_valid) {
            p->tile_top_valid = 1;
            p->tile_top_y = p->tile_prev_y;
        }
        int over = ui_un(pt.y - p->tile_top_y);
        p->tile_prev_y = pt.y;
        if (step_px > 0 && over >= PULL_HANDOFF_DEADZONE) {
            handoff_tile_to_pull(p, tiles, indev, pt.y, 1);
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        p->tile_watch = 0;
        p->tile_scrolled = 0;
        p->tile_top_valid = 0;
        if (!p->polling) p->indev = NULL;
    }
}

static void pull_content_cb(lv_event_t *e) {
    Pull *p = (Pull *)lv_event_get_user_data(e);
    if (!p) return;
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_PRESSED) {
        lv_obj_t *target = lv_event_get_target(e);
        lv_obj_t *tiles = quick_menu_tiles(p->p.quick);
        /* In mini, pull_tiles_cb owns presses inside the scrollable tiles. */
        if (tiles && lv_obj_has_flag(tiles, LV_OBJ_FLAG_SCROLLABLE) &&
            target_is_inside(target, tiles)) return;
        p->suppress_click = 0;
        p->armed = 0;
        p->dragging = 0;
        p->tile_handoff = 0;
        p->overflow_scroll = 0;
        p->scroll_vel_y = 0.0;
        p->last_dy = 0;
        if (target_is_interactive(p, target)) return;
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
        p->start_scroll_y = tiles ? ui_un((int)lv_obj_get_scroll_y(tiles)) : 0;
        p->start_tick = lv_tick_get();
        p->drag_prev_y = p->start_y;
        p->drag_prev_tick = p->start_tick;
        lv_anim_delete(p, pull_anim_cb);
        p->animating = 0;
    } else if (code == LV_EVENT_PRESSING) {
        if (!p->armed || p->polling) return;
        lv_indev_t *indev = lv_event_get_indev(e);
        if (!indev) return;
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);
        int dy = ui_un(pt.y - p->start_y);
        if (!p->dragging) {
            if (abs(dy) < PULL_DRAG_THRESHOLD) return;
            p->dragging = 1;
            p->suppress_click = 1;
        }
        apply_pull_drag(p, pt.y);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (p->polling || p->tile_watch) return;
        if (!p->armed && !p->dragging) return;
        if (p->dragging) finish_pull_release(p);
        p->armed = 0;
        p->dragging = 0;
        p->overflow_scroll = 0;
        p->scroll_vel_y = 0.0;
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
    lv_obj_add_event_cb(tiles, pull_tiles_cb, LV_EVENT_PRESSING, p);
    lv_obj_add_event_cb(tiles, pull_tiles_cb, LV_EVENT_RELEASED, p);
    lv_obj_add_event_cb(tiles, pull_tiles_cb, LV_EVENT_PRESS_LOST, p);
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
    p->animating = 0;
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
