/* visualizer/controls.c - what a tap brings out: a bar with the way back and
 * the three views, the position in the song, and the playback buttons.
 *
 * Without them the song line still stands at the bottom of the upright views.
 * The cassette is for a player on its side, so there both bars are turned.
 */
#include "frontends/lvgl/visualizer/internal.h"
#include "frontends/lvgl/page/nowplaying.h"
#include "shared/i18n.h"

#include <stdio.h>
#include <string.h>

#define BAR_Y    72         /* in the song line */
#define BAR_H    5
#define THUMB    18
#define SEEK_H   52
#define KEYS_W   430        /* the buttons of the turned bar */
#define TIME_W   64

void vis_time_text(char *out, size_t cap, int seconds, int left) {
    if (seconds < 0) seconds = 0;
    const char *sign = left && seconds ? "\xE2\x88\x92" : "";
    if (seconds >= 3600)
        snprintf(out, cap, "%s%d:%02d:%02d", sign, seconds / 3600,
                 seconds % 3600 / 60, seconds % 60);
    else
        snprintf(out, cap, "%s%d:%02d", sign, seconds / 60, seconds % 60);
}

static const int ORDER[VIS_MODE_COUNT] = { VIS_MODE_FFT, VIS_MODE_SCOPE, VIS_MODE_TAPE };

static void back_cb(lv_event_t *e) { vis_leave(lv_event_get_user_data(e), 1); }

static void pick_cb(lv_event_t *e) {
    Visualizer *v = lv_event_get_user_data(e);
    int mode = ORDER[(int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e))];
    if (mode != v->mode) vis_show(v, mode);
}

static void seek_cb(lv_event_t *e) {
    Visualizer *v = lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (v->held) vis_seek(v, vis_progress(v), 1);
        return;
    }
    lv_indev_t *in = lv_event_get_indev(e);
    if (!in) return;
    lv_obj_t *area = lv_event_get_current_target_obj(e);
    lv_point_t p;
    lv_indev_get_point(in, &p);
    lv_obj_transform_point(area, &p, LV_OBJ_POINT_TRANSFORM_FLAG_INVERSE_RECURSIVE);
    lv_area_t a;
    lv_obj_get_coords(area, &a);
    int w = lv_area_get_width(&a), x = p.x - a.x1;
    vis_seek(v, w > 0 ? (double)x / w : 0, 0);
}

static lv_obj_t *bar(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = ui_obj_new(parent, x, y, w, h);
    lv_obj_set_style_bg_color(o, C_BG, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

/* A strip at the left or right edge; what is in it reads from above when the
 * player lies on its side. */
static lv_obj_t *turned_bar(lv_obj_t *parent, lv_obj_t **strip) {
    *strip = bar(parent, 0, 0, VIS_BAR_H, UI_SCREEN_H);
    lv_obj_t *in = ui_obj_new(*strip, VIS_BAR_H, 0, UI_SCREEN_H, VIS_BAR_H);
    lv_obj_set_style_transform_pivot_x(in, 0, 0);
    lv_obj_set_style_transform_pivot_y(in, 0, 0);
    lv_obj_set_style_transform_rotation(in, 900, 0);
    lv_obj_remove_flag(in, LV_OBJ_FLAG_CLICKABLE);
    return in;
}

static void fill_top(Visualizer *v, lv_obj_t *in, int w) {
    const char *names[VIS_MODE_COUNT] = { TR(STR_VIS_MODE_FFT), TR(STR_VIS_SCOPE_SHORT),
                                          TR(STR_VIS_MODE_TAPE) };
    ui_icon_button(in, 0, 0, UI_TOUCH, VIS_BAR_H, LV_SYMBOL_LEFT, 32, C_STRONG,
                   back_cb, v);
    UiSegmented seg;
    ui_segmented(&seg, in, UI_TOUCH, (VIS_BAR_H - UI_TOUCH) / 2,
                 w - UI_TOUCH - UI_MARGIN, UI_TOUCH, names, VIS_MODE_COUNT,
                 v->fonts->text_base, pick_cb, v);
    for (int i = 0; i < VIS_MODE_COUNT; i++)
        if (ORDER[i] == v->mode) ui_segmented_select(&seg, i);
}

/* Track, filled part and knob; the touch target is taller than what shows. */
static void make_seek(Visualizer *v, lv_obj_t *in, int x, int y, int w) {
    VisControls *c = &v->controls;
    c->seek_w = w;
    c->fill = ui_progress(in, x, y, w, 0);
    c->thumb = ui_obj_new(in, 0, y + (BAR_H - THUMB) / 2, THUMB, THUMB);
    lv_obj_set_style_radius(c->thumb, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(c->thumb, C_STRONG, 0);
    lv_obj_set_style_bg_opa(c->thumb, LV_OPA_COVER, 0);
    c->seek = ui_obj_new(in, x, y + (BAR_H - SEEK_H) / 2, w, SEEK_H);
    lv_obj_add_flag(c->seek, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(c->seek);
    lv_obj_add_event_cb(c->seek, seek_cb, LV_EVENT_PRESSED, v);
    lv_obj_add_event_cb(c->seek, seek_cb, LV_EVENT_PRESSING, v);
    lv_obj_add_event_cb(c->seek, seek_cb, LV_EVENT_RELEASED, v);
    lv_obj_add_event_cb(c->seek, seek_cb, LV_EVENT_PRESS_LOST, v);
}

static lv_obj_t *time_label(Visualizer *v, lv_obj_t *in, int x, int y,
                            lv_text_align_t align) {
    lv_obj_t *l = ui_label_new_overflow(in, "", v->fonts->text_xs, C_DIM, x, y);
    ui_label_dot_overflow(l, TIME_W, 24, align);
    return l;
}

static void build_upright(Visualizer *v) {
    VisControls *c = &v->controls;
    const UiFonts *f = v->fonts;
    c->song = ui_obj_new(v->full, 0, VIS_SONG_Y, UI_SCREEN_W, VIS_SONG_H);
    lv_obj_remove_flag(c->song, LV_OBJ_FLAG_CLICKABLE);
    c->title = ui_label_new_overflow(c->song, "", f->text_lg, C_STRONG, UI_MARGIN, 0);
    ui_label_dot_overflow(c->title, VIS_WIDE, 38, LV_TEXT_ALIGN_LEFT);
    c->credit = ui_label_new_overflow(c->song, "", f->text_sm, C_MUTED, UI_MARGIN, 37);
    ui_label_dot_overflow(c->credit, VIS_WIDE, 27, LV_TEXT_ALIGN_LEFT);
    make_seek(v, c->song, UI_MARGIN, BAR_Y, VIS_WIDE);
    c->now = time_label(v, c->song, UI_MARGIN, BAR_Y + 15, LV_TEXT_ALIGN_LEFT);
    c->left = time_label(v, c->song, UI_SCREEN_W - UI_MARGIN - TIME_W, BAR_Y + 15,
                         LV_TEXT_ALIGN_RIGHT);
    c->buttons = ui_obj_new(v->full, 0, 0, UI_SCREEN_W, UI_TRANSPORT_H);
    lv_obj_remove_flag(c->buttons, LV_OBJ_FLAG_CLICKABLE);
    ui_transport(&c->transport, c->buttons, 14, 0, UI_TRANSPORT_W, &v->keys);
    c->top = bar(v->full, 0, 0, UI_SCREEN_W, VIS_BAR_H);
    fill_top(v, c->top, UI_SCREEN_W);
}

static void build_turned(Visualizer *v) {
    VisControls *c = &v->controls;
    lv_obj_t *in = turned_bar(v->full, &c->top);
    fill_top(v, in, UI_SCREEN_H);
    in = turned_bar(v->full, &c->buttons);
    ui_transport(&c->transport, in, 14, 0, KEYS_W - 28, &v->keys);
    const int x = KEYS_W + 8, end = UI_SCREEN_H - 32;
    c->now = time_label(v, in, x, (VIS_BAR_H - 24) / 2, LV_TEXT_ALIGN_LEFT);
    c->left = time_label(v, in, end - TIME_W, (VIS_BAR_H - 24) / 2, LV_TEXT_ALIGN_RIGHT);
    make_seek(v, in, x + TIME_W, (VIS_BAR_H - BAR_H) / 2, end - x - 2 * TIME_W);
}

/* Everything that depends on how far the controls are out. */
static void layout(Visualizer *v) {
    VisControls *c = &v->controls;
    const int open = c->open, away = VIS_BAR_H - VIS_BAR_H * open / 1000;
    overlay_tex_moving(1);
    ui_set_hidden(c->top, !open);
    ui_set_hidden(c->buttons, !open);
    if (c->song) {
        const int y = VIS_SONG_Y - VIS_ROOM * open / 1000;
        lv_obj_set_y(c->top, -away);
        lv_obj_set_y(c->song, y);
        lv_obj_set_y(c->buttons, y + VIS_SONG_H);
    } else {
        lv_obj_set_x(c->top, UI_SCREEN_W - VIS_BAR_H + away);
        lv_obj_set_x(c->buttons, -away);
    }
    vis_view(v)->layout(v, (float)open / 1000.0f);
    lv_obj_update_layout(v->full);
    overlay_tex_moving(0);
    v->dirty = 1;
}

static void open_exec(void *var, int32_t value) {
    Visualizer *v = var;
    v->controls.open = value;
    layout(v);
}

static void shrink_exec(void *var, int32_t value) {
    Visualizer *v = var;
    v->controls.shrink = value;
    v->dirty = 1;
}

static void run(Visualizer *v, lv_anim_exec_xcb_t exec, int from, int to, int ms) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, v);
    lv_anim_set_exec_cb(&a, exec);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_path_cb(&a, UI_EASE_OUT);
    lv_anim_start(&a);
}

void vis_controls_show(Visualizer *v, int on, int animate) {
    VisControls *c = &v->controls;
    c->on = on;
    if (c->song) {
        /* The knob says that the line can be moved.  Not in layout(): there
         * only the place of a part changes, not its picture. */
        ui_set_hidden(c->thumb, !on);
        ui_set_hidden(c->seek, !on);
    }
    const int to = on ? 1000 : 0;
    lv_anim_delete(v, open_exec);
    lv_anim_delete(v, shrink_exec);
    if (animate) {
        run(v, open_exec, c->open, to, UI_T_BASE);
        run(v, shrink_exec, c->shrink, to, UI_T_SLOW);
    } else {
        c->open = c->shrink = to;
        layout(v);
    }
}

void vis_controls_build(Visualizer *v) {
    VisControls *c = &v->controls;
    memset(c, 0, sizeof *c);
    c->second = c->mode = c->playing = -1;
    if (v->mode == VIS_MODE_TAPE) build_turned(v);
    else build_upright(v);
    vis_add_part(v, c->song);
    vis_add_part(v, c->buttons);
    vis_add_part(v, c->top);
    vis_controls_show(v, 0, 0);
    vis_controls_tick(v);
}

void vis_controls_destroy(Visualizer *v) {
    lv_anim_delete(v, open_exec);
    lv_anim_delete(v, shrink_exec);
    memset(&v->controls, 0, sizeof v->controls);
}

static void show_position(Visualizer *v) {
    VisControls *c = &v->controls;
    const double at = vis_progress(v);
    const int second = (int)(at * v->info.duration + 0.01);
    if (second == c->second) return;
    c->second = second;
    char t[24];
    vis_time_text(t, sizeof t, second, 0);
    ui_label_set_if_changed(c->now, t);
    vis_time_text(t, sizeof t, v->info.duration - second, 1);
    ui_label_set_if_changed(c->left, t);
    lv_bar_set_value(c->fill, (int)(at * 1000), LV_ANIM_OFF);
    int x = c->song ? UI_MARGIN : KEYS_W + 8 + TIME_W;
    lv_obj_set_x(c->thumb, x + (int)(at * c->seek_w) - THUMB / 2);
    v->dirty = 1;
}

void vis_controls_tick(Visualizer *v) {
    VisControls *c = &v->controls;
    if (c->on && !v->demo && lv_display_get_inactive_time(NULL) >= UI_T_STAY)
        vis_controls_show(v, 0, 1);
    if (c->playing != v->info.playing) {
        c->playing = v->info.playing;
        ui_transport_set_playing(&c->transport, c->playing);
        v->dirty = 1;
    }
    if (c->mode != v->info.mode) {
        c->mode = v->info.mode;
        ui_transport_set_mode(&c->transport, c->mode);
        v->dirty = 1;
    }
    char key[sizeof c->shown], credit[300];
    nowplaying_credit(credit, sizeof credit, v->info.artist, v->info.album);
    snprintf(key, sizeof key, "%s\n%s%d", v->info.title, credit, v->info.duration);
    if (strcmp(key, c->shown)) {
        memcpy(c->shown, key, sizeof key);
        c->second = -1;
        if (c->song) {
            lv_label_set_text(c->title, v->info.title[0] ? v->info.title
                                                         : TR(STR_VIS_NOT_PLAYING));
            lv_label_set_text(c->credit, credit);
        }
        v->dirty = 1;
    }
    show_position(v);
}
