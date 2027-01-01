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
    int tile_watch;          /* press started inside scrollable tiles in mini */
    int tile_scrolled;       /* list was scrolled (scroll_y > 0 or coasting) */
    int tile_handoff;        /* current pull drag was handed off from list scroll */
    int tile_top_valid;      /* 1 once tile_top_y is anchored at scroll_y <= 0 */
    int tile_top_y;          /* physical y where scroll_y reached 0 (or press y) */
    int tile_prev_y;         /* previous physical y while tile_watch is active */
    uint32_t tile_prev_tick; /* tick of last tile_watch movement */
    double tile_vel_y;       /* smoothed upward finger vel during tile_watch */
    int tile_vel_valid;      /* 1 once tile_vel_y has a real movement sample */

    /* Momentum carry-over when a fast downward fling in tiles lifts before
     * scroll_y reaches 0 and coasts into the top edge at high speed. */
    int throw_carry;         /* 1 while watching a fast scroll-to-top throw */
    int32_t throw_prev_sy;   /* previous physical scroll_y during throw */
    uint32_t throw_prev_tick;/* tick of throw_prev_sy */
    double throw_vel_px;     /* residual downward speed toward top (design px/ms) */
    lv_indev_t *throw_indev; /* indev driving the throw, reset on carry-over */

    /* Seamless upward continuation from 3-stage pull into tile list scroll
     * and velocity-inheriting snap animation state. */
    int start_scroll_y;      /* design-unit tiles scroll_y when pull started */
    int overflow_scroll;     /* 1 while drag is past mini scrolling tiles */
    int drag_prev_y;         /* previous physical y for release velocity */
    uint32_t drag_prev_tick; /* tick of last drag movement sample */
    double scroll_vel_y;     /* smoothed upward finger vel (design px/ms) */
    int vel_valid;           /* 1 once scroll_vel_y has a real movement sample */

    /* Cubic Hermite snap curve: x(u) from anim_x0 to anim_x1 with initial
     * tangent anim_m0 = v0 * T (u in [0, 1]). */
    double anim_x0;
    double anim_x1;
    double anim_m0;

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

static void vel_sample_update(double *vel, int *valid, int *prev_y,
                              uint32_t *prev_tick, int cur_y, uint32_t now) {
    uint32_t dt = now - *prev_tick;
    if (cur_y != *prev_y) {
        if (dt > 0) {
            /* Positive vel means finger moving upward (increasing scroll_y). */
            double inst = (double)ui_un(*prev_y - cur_y) / (double)dt;
            if (!*valid) {
                *vel = inst;
                *valid = 1;
            } else {
                *vel = *vel * 0.4 + inst * 0.6;
            }
            *prev_y = cur_y;
            *prev_tick = now;
        }
    } else if (dt >= 50) {
        /* Finger paused in place: clear stale velocity without letting a
         * single duplicate touch frame right before lift halve momentum. */
        *vel = 0.0;
        *valid = 0;
    }
}

static void pull_anim_cb(void *var, int32_t t_scaled) {
    Pull *p = (Pull *)var;
    double u = (double)t_scaled / 10000.0;
    if (u < 0.0) u = 0.0;
    if (u > 1.0) u = 1.0;
    double u2 = u * u;
    double u3 = u2 * u;
    double val = (2.0 * u3 - 3.0 * u2 + 1.0) * p->anim_x0
               + (u3 - 2.0 * u2 + u) * p->anim_m0
               + (-2.0 * u3 + 3.0 * u2) * p->anim_x1;
    if (val < -1.0) val = -1.0;
    if (val > 1.0) val = 1.0;
    p->value = val;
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
    p->value = p->anim_x1;
    pull_relayout(p);
}

/* Convert a downward design-px/ms finger velocity into pull-space velocity
 * (pull-units / ms) at the current pull position. */
static double pull_vel_from_px(double pull, int target, double v_px) {
    if (pull < 0.0 || (pull == 0.0 && target < 0)) {
        return v_px / (double)UI_QUICK_SPAN_MINI;
    }
    double s = sqrt(pull > 0.0 ? pull : 0.0);
    if (s < 0.45) s = 0.45;
    return v_px / (1.5 * (double)UI_QUICK_SPAN_EXPANDED * s);
}

static void snap_pull_to_vel(Pull *p, int target, double v_px) {
    if (target < -1) target = -1;
    if (target > 1) target = 1;
    lv_anim_delete(p, pull_anim_cb);
    p->animating = 0;
    LOG_I("ui", "snap pull=%.2f target=%d v=%.2f\n", p->value, target, v_px);
    lv_obj_t *tiles = quick_menu_tiles(p->p.quick);
    if (target >= 0 && tiles && lv_obj_get_scroll_y(tiles) != 0) {
        lv_obj_scroll_to_y(tiles, 0, LV_ANIM_ON);
    }
    double x0 = p->value;
    double x1 = (double)target;
    double D = x1 - x0;
    if (fabs(D) < 0.001) {
        p->value = x1;
        pull_relayout(p);
        return;
    }

    double dist = fabs(D);
    double v0 = pull_vel_from_px(x0, target, v_px);
    double t_max = 160.0 + 120.0 * (dist < 1.0 ? dist : 1.0);
    double dur_ms = t_max;
    /* Hermite tangent m0 = 3 * D reduces identically to cubic ease-out
     * (1 - (1-u)^3) * D with zero overshoot for any m0 in [0, 3*D]. */
    double m0 = 3.0 * D;

    if (v0 * D > 0.0 && fabs(v0) > 1e-4) {
        /* Pick duration so initial tangent matches finger velocity with a
         * smooth ease-out landing (k = 2.6 keeps zero overshoot <= 3.0). */
        double ideal_ms = 2.6 * dist / fabs(v0);
        if (ideal_ms < 75.0) ideal_ms = 75.0;
        if (ideal_ms > t_max) ideal_ms = t_max;
        dur_ms = ideal_ms;
        double raw_m0 = v0 * dur_ms;
        double max_m0 = 3.0 * dist;
        if (fabs(raw_m0) > max_m0) raw_m0 = D > 0.0 ? max_m0 : -max_m0;
        /* Blend smoothly from ease-out (3*D) when stationary to exact finger
         * velocity once speed >= 0.20 px/ms. */
        double speed = fabs(v_px);
        if (speed >= 0.20) {
            m0 = raw_m0;
        } else {
            double alpha = speed / 0.20;
            m0 = (3.0 * D) * (1.0 - alpha) + raw_m0 * alpha;
        }
    }

    p->anim_x0 = x0;
    p->anim_x1 = x1;
    p->anim_m0 = m0;

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, p);
    lv_anim_set_exec_cb(&a, pull_anim_cb);
    lv_anim_set_values(&a, 0, 10000);
    lv_anim_set_duration(&a, (uint32_t)(dur_ms + 0.5));
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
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
    vel_sample_update(&p->scroll_vel_y, &p->vel_valid, &p->drag_prev_y,
                      &p->drag_prev_tick, cur_y, lv_tick_get());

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
        int32_t cur_sy_px = lv_obj_get_scroll_y(tiles);
        int32_t max_sy_px = cur_sy_px + lv_obj_get_scroll_bottom(tiles);
        if (max_sy_px < 0) max_sy_px = 0;
        int32_t want_sy_px = ui_sz(want_sy);
        if (max_sy_px == 0) {
            /* No scrollable overflow (e.g. More): clamp cleanly at 0. */
            if (cur_sy_px != 0) lv_obj_scroll_to_y(tiles, 0, LV_ANIM_OFF);
            if (want_sy_px > 0) p->start_y -= want_sy_px;
        } else if (want_sy_px <= max_sy_px) {
            lv_obj_scroll_by(tiles, 0, cur_sy_px - want_sy_px, LV_ANIM_OFF);
        } else {
            /* Elastic bottom overscroll (1/4 resistance, matching LVGL). */
            int32_t max_over_px = ui_sz(100);
            int32_t raw_over = want_sy_px - max_sy_px;
            if (raw_over > max_over_px * 4) {
                /* Pull start_y along once elastic stretch saturates so
                 * reversing downward responds immediately without dead travel. */
                p->start_y -= (raw_over - max_over_px * 4);
                raw_over = max_over_px * 4;
            }
            int32_t over_px = raw_over / 4;
            lv_obj_scroll_by(tiles, 0, cur_sy_px - (max_sy_px + over_px), LV_ANIM_OFF);
        }
        p->overflow_scroll = 1;
    } else if (p->overflow_scroll) {
        /* Reversed downward out of upward overflow back into pull range. */
        lv_obj_scroll_to_y(tiles, ui_sz(p->start_scroll_y), LV_ANIM_OFF);
        p->overflow_scroll = 0;
    }
}

static void finish_pull_release(Pull *p) {
    uint32_t now = lv_tick_get();
    uint32_t dt = now - p->start_tick;
    int dy = p->last_dy;
    double vel = dt ? fabs((double)dy) / (double)dt : 0; /* px/ms */
    /* Fresh downward release velocity in design px/ms (negative = upward). */
    double v_px = (p->vel_valid && now - p->drag_prev_tick <= 80)
                  ? -p->scroll_vel_y : 0.0;
    int target = nearest_breakpoint(p->value);
    lv_obj_t *tiles = quick_menu_tiles(p->p.quick);

    if (p->overflow_scroll) {
        target = -1;
    } else if (p->tile_handoff) {
        /* Handoff from a scrolled list: let gentle scroll-to-top overshoots
         * return to mini, while a fast downward fling (>= 1.20 px/ms, even
         * right after crossing scroll_y == 0) or a deliberate continuous pull
         * carries smoothly into compact or expanded. */
        if (p->value >= 0.5 || (p->value >= 0.15 && v_px >= 0.90)) target = 1;
        else if (p->value >= -0.60 || v_px >= 1.20) target = 0;
        else target = -1;
    } else if (dt <= 350 && abs(dy) >= 10 && vel >= 0.10) {
        /* Use raw finger travel for flick detection: the pull mapping is
         * nonlinear and compresses movement near the expanded endpoint. */
        int start_bp = nearest_breakpoint(p->start_pull);
        int flick_target = start_bp + (dy < 0 ? -1 : 1);
        /* If a fast drag already crossed compact (0) and is still moving in
         * the same direction, continue to the outer stage instead of snapping
         * back to compact. */
        if (dy > 0 && p->value > 0.05 && v_px >= 0.25) flick_target = 1;
        else if (dy < 0 && p->value < -0.05 && v_px <= -0.25) flick_target = -1;
        if (flick_target < -1) flick_target = -1;
        if (flick_target > 1) flick_target = 1;
        /* Never let a flick pull back against a drag that already crossed
         * more than one breakpoint in the same direction. */
        if ((dy < 0 && flick_target < target) || (dy > 0 && flick_target > target)) {
            target = flick_target;
        }
        LOG_I("ui", "flick dt=%ums dy=%d vel=%.2f v_px=%.2f start=%d target=%d\n",
                (unsigned)dt, dy, vel, v_px, start_bp, target);
    }
    LOG_I("ui", "release pull=%.2f dt=%ums dy=%d vel=%.2f v_px=%.2f target=%d\n",
            p->value, (unsigned)dt, dy, vel, v_px, target);
    snap_pull_to_vel(p, target, v_px);

    /* Carry recent velocity into the tile list when releasing out of a
     * continuous upward pull-to-scroll drag, or bounce back from elastic
     * bottom overscroll. */
    if (p->overflow_scroll && tiles) {
        int32_t sb_px = lv_obj_get_scroll_bottom(tiles);
        if (sb_px < 0) {
            lv_obj_scroll_by(tiles, 0, -sb_px, LV_ANIM_ON);
        } else if (p->vel_valid && now - p->drag_prev_tick <= 80 &&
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
}

static void handoff_tile_to_pull(Pull *p, lv_obj_t *tiles, lv_indev_t *indev,
                                 int cur_y, int from_scroll) {
    uint32_t now = lv_tick_get();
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
        /* Anchor at the end of the deadzone (not cur_y) so a fast frame that
         * crossed well past the deadzone advances pull immediately instead of
         * freezing at -1.00 for one frame. */
        int anchor_y = p->tile_top_y + ui_sz(PULL_HANDOFF_DEADZONE);
        p->start_y = anchor_y < cur_y ? anchor_y : cur_y;
        p->start_tick = now;
    } else {
        p->start_y = p->tile_top_y;
    }
    p->throw_carry = 0;
    p->throw_indev = NULL;
    /* Inherit finger velocity across the tiles -> pull handoff instead of
     * resetting momentum to zero. */
    p->drag_prev_y = cur_y;
    p->drag_prev_tick = p->tile_vel_valid ? p->tile_prev_tick : now;
    p->scroll_vel_y = p->tile_vel_valid ? p->tile_vel_y : 0.0;
    p->vel_valid = p->tile_vel_valid;
    p->tile_vel_y = 0.0;
    p->tile_vel_valid = 0;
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
        p->vel_valid = 0;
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

    if (code == LV_EVENT_SCROLL) {
        /* Suppress top elastic rubber-banding so the top edge belongs to the
         * 3-stage pull sheet, while keeping LVGL's bottom elastic bounce. */
        int32_t sy = lv_obj_get_scroll_y(tiles);
        if (p->throw_carry && !p->tile_watch && !p->dragging && !p->animating) {
            uint32_t now = lv_tick_get();
            uint32_t dt = now - p->throw_prev_tick;
            if (dt > 0 && sy != p->throw_prev_sy) {
                double inst = (double)ui_un(p->throw_prev_sy - sy) / (double)dt;
                p->throw_vel_px = p->throw_vel_px * 0.4 + inst * 0.6;
                p->throw_prev_sy = sy;
                p->throw_prev_tick = now;
            }
            if (sy <= 0) {
                double carry_v = p->throw_vel_px;
                lv_indev_t *t_indev = p->throw_indev;
                p->throw_carry = 0;
                p->throw_indev = NULL;
                if (sy < 0) lv_obj_scroll_by(tiles, 0, sy, LV_ANIM_OFF);
                if (carry_v >= 1.20 && p->value <= -0.5) {
                    /* Fast downward fling coasted into the top edge with high
                     * residual speed: carry momentum smoothly into Compact. */
                    lv_obj_stop_scroll_anim(tiles);
                    quick_menu_set_scrollable(p->p.quick, 0);
                    if (t_indev) lv_indev_reset(t_indev, NULL);
                    LOG_I("ui", "throw carry-over v=%.2f -> target=0\n", carry_v);
                    snap_pull_to_vel(p, 0, carry_v);
                }
                return;
            }
        }
        if (sy < 0) {
            lv_obj_scroll_by(tiles, 0, sy, LV_ANIM_OFF);
        }
        return;
    }

    if (code == LV_EVENT_PRESSED) {
        p->throw_carry = 0;
        p->throw_indev = NULL;
        if (p->polling || p->dragging || p->animating) return;
        if (p->value > -0.5) return;
        if (!lv_obj_has_flag(tiles, LV_OBJ_FLAG_SCROLLABLE)) return;
        lv_indev_t *indev = lv_event_get_indev(e);
        if (!indev) return;
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);

        int32_t sy = lv_obj_get_scroll_y(tiles);
        if (sy < 0) {
            lv_obj_scroll_by(tiles, 0, sy, LV_ANIM_OFF);
            sy = 0;
        }
        /* Treat sy == 0 as top-of-list even if a clamped top throw is still
         * decaying inside LVGL so a downward drag from the top is immediate. */
        int scrolling = (sy > 0 && lv_obj_is_scrolling(tiles)) ? 1 : 0;
        uint32_t now = lv_tick_get();

        p->tile_watch = 1;
        p->tile_scrolled = (sy > 0 || scrolling) ? 1 : 0;
        p->tile_handoff = 0;
        p->tile_top_valid = (sy <= 0) ? 1 : 0;
        p->tile_top_y = pt.y;
        p->tile_prev_y = pt.y;
        p->tile_prev_tick = now;
        p->tile_vel_y = 0.0;
        p->tile_vel_valid = 0;
        p->indev = indev;
        p->start_y = pt.y;
        p->start_pull = p->value;
        p->start_quick = ui_un(lv_obj_get_y(quick_menu_layer(p->p.quick)));
        p->start_tick = now;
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
        int prev_y = p->tile_prev_y;
        int step_px = pt.y - prev_y;
        vel_sample_update(&p->tile_vel_y, &p->tile_vel_valid, &p->tile_prev_y,
                          &p->tile_prev_tick, pt.y, lv_tick_get());
        int32_t sy = lv_obj_get_scroll_y(tiles);
        if (sy < 0) {
            lv_obj_scroll_by(tiles, 0, sy, LV_ANIM_OFF);
            sy = 0;
        }

        /* Still scrolled past the top: let LVGL keep scrolling the list. */
        if (sy > 0) {
            p->tile_scrolled = 1;
            p->tile_top_valid = 0;
            return;
        }

        if (!p->tile_scrolled) {
            int dy = ui_un(pt.y - p->tile_top_y);
            if (dy < -PULL_DRAG_THRESHOLD) {
                /* Moving upward scrolls into the list; stay watching so a
                 * reversal back through scroll_y == 0 can hand off smoothly. */
                p->tile_scrolled = 1;
                p->tile_top_valid = 0;
                return;
            }
            if (dy >= PULL_TILE_DOWN_SLOP) {
                handoff_tile_to_pull(p, tiles, indev, pt.y, 0);
            }
            return;
        }

        /* Dragged back to scroll_y == 0 from a scrolled position. Require
         * extra downward travel past the top before handing off to pull. */
        if (step_px < 0) {
            p->tile_top_valid = 0;
            return;
        }
        if (!p->tile_top_valid) {
            p->tile_top_valid = 1;
            p->tile_top_y = prev_y;
        }
        int over = ui_un(pt.y - p->tile_top_y);
        if (step_px > 0 && over >= PULL_HANDOFF_DEADZONE) {
            handoff_tile_to_pull(p, tiles, indev, pt.y, 1);
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        int32_t sy = lv_obj_get_scroll_y(tiles);
        uint32_t now = lv_tick_get();
        double rel_down_v = (p->tile_vel_valid && now - p->tile_prev_tick <= 80)
                            ? -p->tile_vel_y : 0.0;
        if (p->tile_watch && !p->polling && sy > 0 && rel_down_v >= 1.20) {
            p->throw_carry = 1;
            p->throw_prev_sy = sy;
            p->throw_prev_tick = now;
            p->throw_vel_px = rel_down_v;
            p->throw_indev = lv_event_get_indev(e);
        } else {
            p->throw_carry = 0;
            p->throw_indev = NULL;
        }
        p->tile_watch = 0;
        p->tile_scrolled = 0;
        p->tile_top_valid = 0;
        p->tile_vel_y = 0.0;
        p->tile_vel_valid = 0;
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
        p->throw_carry = 0;
        p->throw_indev = NULL;
        p->overflow_scroll = 0;
        p->scroll_vel_y = 0.0;
        p->vel_valid = 0;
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
        p->vel_valid = 0;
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
    lv_obj_add_event_cb(tiles, pull_tiles_cb, LV_EVENT_SCROLL, p);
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
