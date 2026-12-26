/* page_nowplaying.c - see page_nowplaying.h. */
#include "frontends/lvgl/page/nowplaying.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Play modes, mirrored from ui.c: the repeat glyph depends on them. */
#define MODE_PAUSE   0
#define MODE_SEQ     1
#define MODE_SHUFFLE 2
#define MODE_ONE     3

struct NowPlaying {
    lv_obj_t *layer;   /* the player layer this view lives in */

    /* metadata, compact column (right of the cover) */
    lv_obj_t *meta_compact;
    lv_obj_t *mc_album;
    lv_obj_t *mc_title;
    lv_obj_t *mc_title_view;
    lv_obj_t *mc_title_strip;
    lv_obj_t *mc_title_dup;
    lv_obj_t *mc_mask[2];
    lv_obj_t *mc_artist;
    lv_obj_t *mc_format;

    /* metadata, expanded sheet (under the cover) */
    lv_obj_t *meta_expanded;
    lv_obj_t *me_album;
    lv_obj_t *me_title;
    lv_obj_t *me_title_view;
    lv_obj_t *me_title_strip;
    lv_obj_t *me_title_dup;
    lv_obj_t *me_mask[2];
    lv_obj_t *me_artist;

    /* transport */
    lv_obj_t *transport;
    lv_obj_t *controls;
    lv_obj_t *elapsed_label;
    lv_obj_t *total_label;
    lv_obj_t *format_expanded;
    lv_obj_t *progress_bar;
    lv_obj_t *progress_thumb;
    lv_obj_t *seek_area;
    lv_obj_t *btn_shuffle;
    lv_obj_t *shuffle_icon;
    lv_obj_t *btn_prev;
    lv_obj_t *btn_play;
    lv_obj_t *play_icon;
    lv_obj_t *btn_next;
    lv_obj_t *btn_repeat;
    lv_obj_t *repeat_icon;
    lv_obj_t *repeat_badge;

    int playing_cache;   /* marquee masks depend on it */

    const UiFonts *fonts;
    NowPlayingHooks hooks;
};

/* ------------------------------------------------------------------ */
/* marquee                                                             */
/* ------------------------------------------------------------------ */

static void marquee_x_cb(void *var, int32_t value) {
    lv_obj_set_x((lv_obj_t *)var, value);
}

static lv_obj_t *make_mask_group(lv_obj_t *parent, int x, int w, int h, int right) {
    lv_obj_t *m = ui_obj_new(parent, x, 0, w, h);
    lv_obj_set_style_bg_color(m, C_BG, 0);
    lv_obj_set_style_bg_grad_color(m, C_BG, 0);
    lv_obj_set_style_bg_grad_dir(m, LV_GRAD_DIR_HOR, 0);
    lv_obj_set_style_bg_grad_stop(m, 255, 0);
    if (right) {
        lv_obj_set_style_bg_opa(m, 0, 0);
        lv_obj_set_style_bg_grad_opa(m, 255, 0);
    } else {
        lv_obj_set_style_bg_opa(m, 255, 0);
        lv_obj_set_style_bg_grad_opa(m, 0, 0);
    }
    ui_set_hidden(m, 1);
    return m;
}

static void make_marquee(const UiFonts *fonts, lv_obj_t *parent, int x, int y,
                         int w, int h, lv_obj_t **view_out, lv_obj_t **strip_out,
                         lv_obj_t **label_out, lv_obj_t **dup_out, lv_obj_t **masks) {
    lv_obj_t *view = ui_obj_new(parent, x, y, w, h);
    lv_obj_set_overflow_visible(view, false);
    lv_obj_set_style_clip_corner(view, true, 0);
    lv_obj_t *strip = ui_obj_new(view, 0, 2, w, h);
    lv_obj_t *l1 = ui_label_new_overflow(strip, "", fonts->text_xl, C_TEXT_STRONG, 0, 0);
    lv_obj_t *l2 = ui_label_new_overflow(strip, "", fonts->text_xl, C_TEXT_STRONG, 0, 0);
    /* Keep glyph overflow on the labels so descenders are not clipped by the
     * label box. The viewport below clips the marquee horizontally. */
    lv_obj_set_height(l1, h - 2);
    lv_obj_set_height(l2, h - 2);
    ui_set_hidden(l2, 1);
    lv_obj_t *ml = make_mask_group(view, 0, 24, h, 0);
    lv_obj_t *mr = make_mask_group(view, w - 24, 24, h, 1);
    if (view_out) *view_out = view;
    if (strip_out) *strip_out = strip;
    if (label_out) *label_out = l1;
    if (dup_out) *dup_out = l2;
    if (masks) { masks[0] = ml; masks[1] = mr; }
}

static void set_marquee_title(NowPlaying *v, int expanded, const char *text) {
    lv_obj_t *view = expanded ? v->me_title_view : v->mc_title_view;
    lv_obj_t *strip = expanded ? v->me_title_strip : v->mc_title_strip;
    lv_obj_t *l1 = expanded ? v->me_title : v->mc_title;
    lv_obj_t *l2 = expanded ? v->me_title_dup : v->mc_title_dup;
    lv_obj_t **masks = expanded ? v->me_mask : v->mc_mask;
    if (!view || !strip || !l1 || !l2 || !text) return;

    lv_anim_delete(strip, marquee_x_cb);
    lv_obj_set_pos(strip, 0, 2);
    lv_label_set_text(l1, text);
    lv_label_set_text(l2, text);
    lv_obj_set_pos(l1, 0, 0);
    lv_obj_update_layout(l1);
    /* LVGL reports display units; the layout below and every setter work in
     * design units, so convert once here. */
    int tw = ui_un((int)lv_obj_get_self_width(l1));
    int vw = ui_un((int)lv_obj_get_width(view));
    if (tw <= vw) {
        ui_set_hidden(l2, 1);
        ui_set_hidden(masks[0], 1);
        ui_set_hidden(masks[1], 1);
        lv_obj_set_width(strip, vw);
        /* The expanded layout centers its title; don't inherit the compact
         * marquee's left origin. */
        lv_obj_set_pos(l1, expanded ? (vw - tw) / 2 : 0, 0);
        lv_obj_set_pos(l2, 0, 0);
        return;
    }

    const int gap = 30;
    int total = tw + gap;
    lv_obj_set_width(strip, 2 * tw + gap);
    lv_obj_set_pos(l1, 0, 0);
    lv_obj_set_pos(l2, total, 0);
    ui_set_hidden(l2, 0);
    /* Both edges fade whenever the title overflows.  The left mask used to
     * follow the play state, which left a hard left edge while paused (the
     * marquee still animates then). */
    ui_set_hidden(masks[0], 0);
    ui_set_hidden(masks[1], 0);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, strip);
    lv_anim_set_exec_cb(&a, marquee_x_cb);
    lv_anim_set_values(&a, 0, -total);
    int duration = total * 1000 / 40; /* 40 px/s */
    if (duration < 2500) duration = 2500;
    lv_anim_set_duration(&a, duration);
    lv_anim_set_delay(&a, 1000);
    lv_anim_set_repeat_delay(&a, 1000);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_start(&a);
}

/* ------------------------------------------------------------------ */
/* builders                                                            */
/* ------------------------------------------------------------------ */

static void cb_toggle(lv_event_t *e) {
    NowPlaying *v = (NowPlaying *)lv_event_get_user_data(e);
    if (v && v->hooks.on_toggle) v->hooks.on_toggle(v->hooks.ctx);
}

static void cb_prev(lv_event_t *e) {
    NowPlaying *v = (NowPlaying *)lv_event_get_user_data(e);
    if (v && v->hooks.on_prev) v->hooks.on_prev(v->hooks.ctx);
}

static void cb_next(lv_event_t *e) {
    NowPlaying *v = (NowPlaying *)lv_event_get_user_data(e);
    if (v && v->hooks.on_next) v->hooks.on_next(v->hooks.ctx);
}

static void cb_list(lv_event_t *e) {
    NowPlaying *v = (NowPlaying *)lv_event_get_user_data(e);
    if (v && v->hooks.on_list) v->hooks.on_list(v->hooks.ctx);
}

static void cb_mode(lv_event_t *e) {
    NowPlaying *v = (NowPlaying *)lv_event_get_user_data(e);
    if (v && v->hooks.on_mode) v->hooks.on_mode(v->hooks.ctx);
}

static void cb_seek(lv_event_t *e) {
    NowPlaying *v = (NowPlaying *)lv_event_get_user_data(e);
    if (!v) return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_RELEASED) {
        if (v->hooks.on_seek_commit) v->hooks.on_seek_commit(v->hooks.ctx);
        return;
    }
    lv_indev_t *indev = lv_event_get_indev(e);
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_area_t a;
    lv_obj_get_coords(v->seek_area, &a);
    int w = lv_area_get_width(&a);
    if (w <= 0) return;
    int x = p.x - a.x1;
    if (x < 0) x = 0;
    if (x > w) x = w;
    if (v->hooks.on_seek_preview)
        v->hooks.on_seek_preview(v->hooks.ctx, x, w);
}

static void make_meta_compact(NowPlaying *v) {
    lv_obj_t *m = ui_obj_new(v->layer, 200, 16, 264, 168);
    v->meta_compact = m;

    v->mc_album = ui_label_new_overflow(m, "", v->fonts->text_sm, C_MUTED, 0, 8);
    ui_label_dot_overflow(v->mc_album, 264, 22, LV_TEXT_ALIGN_LEFT);
    make_marquee(v->fonts, m, 0, 32, 264, 64,
                 &v->mc_title_view, &v->mc_title_strip, &v->mc_title, &v->mc_title_dup,
                 v->mc_mask);
    v->mc_artist = ui_label_new_overflow(m, "", v->fonts->text_md, C_MUTED, 0, 98);
    ui_label_dot_overflow(v->mc_artist, 264, 26, LV_TEXT_ALIGN_LEFT);
    v->mc_format = ui_label_new_overflow(m, "", v->fonts->text_xs, C_DIM, 0, 136);
    lv_label_set_recolor(v->mc_format, true);
    ui_label_dot_overflow(v->mc_format, 264, 24, LV_TEXT_ALIGN_LEFT);
}

static void make_meta_expanded(NowPlaying *v) {
    lv_obj_t *m = ui_obj_new(v->layer, 16, 216, 448, 98);
    v->meta_expanded = m;

    v->me_album = ui_label_new_overflow(m, "", v->fonts->text_xs, C_MUTED, 0, 0);
    ui_label_dot_overflow(v->me_album, 448, 22, LV_TEXT_ALIGN_CENTER);
    make_marquee(v->fonts, m, 0, 18, 448, 64,
                 &v->me_title_view, &v->me_title_strip, &v->me_title, &v->me_title_dup,
                 v->me_mask);
    v->me_artist = ui_label_new_overflow(m, "", v->fonts->text_base, C_MUTED, 0, 65);
    ui_label_dot_overflow(v->me_artist, 448, 24, LV_TEXT_ALIGN_CENTER);
}

static void make_transport(NowPlaying *v) {
    lv_obj_t *tr = ui_obj_new(v->layer, 16, 214, 448, 132);
    v->transport = tr;

    v->elapsed_label = ui_label_new_overflow(tr, "01:42", v->fonts->text_xs, C_MUTED, 0, 0);
    v->total_label = ui_label_new_overflow(tr, "04:18", v->fonts->text_xs, C_DIM, 0, 0);
    lv_obj_align(v->total_label, LV_ALIGN_TOP_RIGHT, 0, 0);

    v->format_expanded = ui_label_new_overflow(tr, "", v->fonts->text_xs, C_DIM, 0, 0);
    lv_label_set_recolor(v->format_expanded, true);
    lv_label_set_long_mode(v->format_expanded, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(v->format_expanded, 280);
    lv_obj_set_style_text_align(v->format_expanded, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(v->format_expanded, LV_ALIGN_TOP_MID, 0, 0);
    ui_set_hidden(v->format_expanded, 1);

    v->progress_bar = lv_bar_create(tr);
    lv_obj_set_pos(v->progress_bar, 0, 28);
    lv_obj_set_size(v->progress_bar, 448, 2);
    lv_bar_set_range(v->progress_bar, 0, 1000);
    lv_bar_set_value(v->progress_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(v->progress_bar, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(v->progress_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(v->progress_bar, 1, LV_PART_MAIN);
    lv_obj_set_style_bg_color(v->progress_bar, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(v->progress_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(v->progress_bar, 1, LV_PART_INDICATOR);

    v->progress_thumb = ui_obj_new(tr, 160, 25, 8, 8);
    lv_obj_set_style_radius(v->progress_thumb, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(v->progress_thumb, C_TEXT, 0);
    lv_obj_set_style_bg_opa(v->progress_thumb, LV_OPA_COVER, 0);

    v->seek_area = ui_obj_new(tr, 0, 18, 448, 26);
    lv_obj_add_flag(v->seek_area, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(v->seek_area);
    lv_obj_add_event_cb(v->seek_area, cb_seek, LV_EVENT_PRESSED, v);
    lv_obj_add_event_cb(v->seek_area, cb_seek, LV_EVENT_PRESSING, v);
    lv_obj_add_event_cb(v->seek_area, cb_seek, LV_EVENT_RELEASED, v);

    lv_obj_t *controls = ui_obj_new(tr, 8, 60, 432, 72);
    v->controls = controls;
    lv_obj_set_flex_flow(controls, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(controls, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(controls, 0, 0);

    v->btn_shuffle = ui_obj_new(controls, 0, 0, 48, 48);
    lv_obj_add_flag(v->btn_shuffle, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(v->btn_shuffle, LV_RADIUS_CIRCLE, 0);
    ui_mark_interactive(v->btn_shuffle);
    lv_obj_add_event_cb(v->btn_shuffle, cb_list, LV_EVENT_CLICKED, v);
    v->shuffle_icon = ui_label_new_overflow(v->btn_shuffle, LV_SYMBOL_LIST,
                                            v->fonts->icon_lg, C_DIM, 0, 0);
    lv_obj_center(v->shuffle_icon);

    v->btn_prev = ui_obj_new(controls, 0, 0, 56, 56);
    lv_obj_add_flag(v->btn_prev, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(v->btn_prev, LV_RADIUS_CIRCLE, 0);
    ui_mark_interactive(v->btn_prev);
    lv_obj_add_event_cb(v->btn_prev, cb_prev, LV_EVENT_CLICKED, v);
    lv_obj_t *prev_icon = ui_label_new_overflow(v->btn_prev, LV_SYMBOL_PREV,
                                                v->fonts->icon_xl, C_TEXT, 0, 0);
    lv_obj_center(prev_icon);

    v->btn_play = ui_obj_new(controls, 0, 0, 72, 72);
    lv_obj_add_flag(v->btn_play, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(v->btn_play, LV_RADIUS_CIRCLE, 0);
    ui_mark_interactive(v->btn_play);
    lv_obj_add_event_cb(v->btn_play, cb_toggle, LV_EVENT_CLICKED, v);
    v->play_icon = ui_label_new_overflow(v->btn_play, LV_SYMBOL_PAUSE,
                                         v->fonts->icon_3xl, C_ACCENT, 0, 0);
    lv_obj_center(v->play_icon);

    v->btn_next = ui_obj_new(controls, 0, 0, 56, 56);
    lv_obj_add_flag(v->btn_next, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(v->btn_next, LV_RADIUS_CIRCLE, 0);
    ui_mark_interactive(v->btn_next);
    lv_obj_add_event_cb(v->btn_next, cb_next, LV_EVENT_CLICKED, v);
    lv_obj_t *next_icon = ui_label_new_overflow(v->btn_next, LV_SYMBOL_NEXT,
                                                v->fonts->icon_xl, C_TEXT, 0, 0);
    lv_obj_center(next_icon);

    v->btn_repeat = ui_obj_new(controls, 0, 0, 48, 48);
    lv_obj_add_flag(v->btn_repeat, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(v->btn_repeat, LV_RADIUS_CIRCLE, 0);
    ui_mark_interactive(v->btn_repeat);
    lv_obj_add_event_cb(v->btn_repeat, cb_mode, LV_EVENT_CLICKED, v);
    v->repeat_icon = ui_label_new_overflow(v->btn_repeat, LV_SYMBOL_LOOP,
                                           v->fonts->icon_lg, C_DIM, 0, 0);
    lv_obj_center(v->repeat_icon);
    v->repeat_badge = ui_label_new_overflow(v->btn_repeat, "×",
                                            ui_icon(14), C_DIM, 0, 0);
    lv_obj_align(v->repeat_badge, LV_ALIGN_BOTTOM_RIGHT, -2, 0);
    ui_set_hidden(v->repeat_badge, 0);
}

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

NowPlaying *nowplaying_create(lv_obj_t *parent, const UiFonts *fonts,
                              const NowPlayingHooks *hooks) {
    if (!parent || !fonts) return NULL;
    NowPlaying *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->layer = parent;
    v->fonts = fonts;
    if (hooks) v->hooks = *hooks;

    make_meta_compact(v);
    make_meta_expanded(v);
    make_transport(v);
    return v;
}

void nowplaying_set_track(NowPlaying *v, const char *album, const char *title,
                          const char *artist, const char *format_recolor,
                          int duration_s) {
    if (!v) return;
    const char *a = album ? album : "";
    const char *t = title ? title : "";
    const char *ar = artist ? artist : "";
    const char *fmt = format_recolor ? format_recolor : "";

    lv_label_set_text(v->mc_album, a);
    set_marquee_title(v, 0, t);
    lv_label_set_text(v->mc_artist, ar);
    lv_label_set_text(v->me_album, a);
    set_marquee_title(v, 1, t);
    lv_label_set_text(v->me_artist, ar);

    lv_label_set_text(v->mc_format, fmt);
    lv_label_set_text(v->format_expanded, fmt);
    lv_label_set_text_fmt(v->total_label, "%02d:%02d", duration_s / 60, duration_s % 60);
}

void nowplaying_clear(NowPlaying *v) {
    if (!v) return;
    nowplaying_set_track(v, "", "", "", "", 0);
    lv_label_set_text(v->elapsed_label, "--:--");
    lv_label_set_text(v->total_label, "--:--");
}

void nowplaying_set_playing(NowPlaying *v, int playing) {
    if (!v) return;
    v->playing_cache = playing;
    lv_label_set_text(v->play_icon, playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    /* Both edge fades stay on while the title overflows, independent of the
     * play state: the marquee keeps moving while paused. */
    if (v->mc_mask[0]) {
        int long_t = v->mc_title_dup &&
                     !lv_obj_is_hidden(v->mc_title_dup);
        ui_set_hidden(v->mc_mask[0], !long_t);
    }
    if (v->me_mask[0]) {
        int long_t = v->me_title_dup &&
                     !lv_obj_is_hidden(v->me_title_dup);
        ui_set_hidden(v->me_mask[0], !long_t);
    }
}

void nowplaying_set_progress(NowPlaying *v, int elapsed_s, int duration_s) {
    if (!v || duration_s <= 0) return;

    int pct = (int)((int64_t)elapsed_s * 1000 / duration_s);
    if (pct < 0) pct = 0;
    if (pct > 1000) pct = 1000;

    lv_bar_set_value(v->progress_bar, pct, LV_ANIM_OFF);
    lv_label_set_text_fmt(v->elapsed_label, "%02d:%02d", elapsed_s / 60, elapsed_s % 60);
    lv_label_set_text_fmt(v->total_label, "%02d:%02d", duration_s / 60, duration_s % 60);

    int tx = (int)((int64_t)448 * elapsed_s / duration_s);
    /* Keep the 8 px thumb fully inside the track at both ends. */
    if (tx < 4) tx = 4;
    if (tx > 444) tx = 444;
    int ty = ui_un((int)lv_obj_get_y(v->progress_bar)) - 3;
    lv_obj_set_pos(v->progress_thumb, tx - 4, ty);
}

void nowplaying_set_mode(NowPlaying *v, int play_mode) {
    if (!v) return;
    const char *icon = LV_SYMBOL_LOOP;
    const char *badge = NULL;
    lv_color_t color = C_DIM;
    switch (play_mode) {
    case MODE_PAUSE:
        icon = LV_SYMBOL_LOOP;
        badge = "×";
        color = C_DIM;
        break;
    case MODE_SEQ:
        icon = LV_SYMBOL_RIGHT;
        color = C_TEXT;
        break;
    case MODE_SHUFFLE:
        icon = LV_SYMBOL_SHUFFLE;
        color = C_ACCENT;
        break;
    case MODE_ONE:
        icon = LV_SYMBOL_LOOP;
        badge = "1";
        color = C_ACCENT;
        break;
    }
    lv_label_set_text(v->repeat_icon, icon);
    lv_obj_set_style_text_color(v->repeat_icon, color, 0);
    if (badge) {
        lv_label_set_text(v->repeat_badge, badge);
        lv_obj_set_style_text_color(v->repeat_badge, color, 0);
        ui_set_hidden(v->repeat_badge, 0);
    } else {
        ui_set_hidden(v->repeat_badge, 1);
    }
}

void nowplaying_set_pull(NowPlaying *v, double pull, int cover_size) {
    if (!v) return;
    double e = pull > 0 ? pull : 0;
    double ease = pow(e, 1.5);

    /* Transport row travels down as the sheet expands and keeps its 2 px
     * gap under the expanded menu sheet, whatever the panel height is. */
    int transport_top = 200 +
        (int)((double)(UI_QUICK_TOP_EXPANDED - 134 - 200) * ease);
    lv_obj_set_pos(v->transport, 16, transport_top);

    /* Compact metadata slides right with the growing cover and fades out. */
    int mx = 200 + (cover_size - 168);
    lv_obj_set_pos(v->meta_compact, mx, 16);
    double compact_opa = 1.0 - (e > 0.45 ? (e - 0.45) * 2.86 : 0);
    if (compact_opa < 0) compact_opa = 0;
    ui_set_layered_opa(v->meta_compact, (lv_opa_t)(compact_opa * 255));
    ui_set_hidden(v->meta_compact, compact_opa < 0.01);

    /* Expanded metadata sits under the cover.  Album keeps its position;
     * title and artist are evenly distributed between the album and the
     * times/format row, which stays on the progress bar's line. */
    int meta_top = 16 + cover_size + 16;
    lv_obj_set_pos(v->meta_expanded, 16, meta_top);
    int meta_h = 98 + (int)(18.0 * ease);
    lv_obj_set_height(v->meta_expanded, meta_h);
    /* me_title is inside the marquee strip; move the viewport instead. */
    lv_obj_set_y(v->me_title_view, 18 + (int)(5.0 * ease));
    lv_obj_set_y(v->me_artist, 63 + (int)(18.0 * ease));

    int tr_shift = (int)(18.0 * ease);
    lv_obj_set_y(v->elapsed_label, tr_shift);
    lv_obj_set_y(v->total_label, tr_shift);
    lv_obj_set_y(v->format_expanded, tr_shift);
    lv_obj_set_y(v->progress_bar, 28 + tr_shift);
    lv_obj_set_y(v->progress_thumb, 25 + tr_shift);
    lv_obj_set_y(v->seek_area, 18 + tr_shift);
    lv_obj_set_height(v->seek_area, 26 - (int)(4.0 * ease));

    double exp_opa = e * 5.56 - 4.56;
    if (exp_opa < 0) exp_opa = 0;
    if (exp_opa > 1) exp_opa = 1;
    lv_opa_t expo = (lv_opa_t)(exp_opa * 255);
    ui_set_layered_opa(v->meta_expanded, expo);
    ui_set_hidden(v->meta_expanded, exp_opa < 0.01);
    ui_set_layered_opa(v->format_expanded, expo);
    ui_set_hidden(v->format_expanded, exp_opa < 0.01);
}

lv_obj_t *nowplaying_compact_obj(const NowPlaying *v) { return v ? v->meta_compact : NULL; }

lv_obj_t *nowplaying_expanded_obj(const NowPlaying *v) { return v ? v->meta_expanded : NULL; }

lv_obj_t *nowplaying_transport_obj(const NowPlaying *v) { return v ? v->transport : NULL; }

void nowplaying_gpu_parts(const NowPlaying *v, NowPlayingGpuParts *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!v) return;
    out->controls = v->controls;
    out->elapsed = v->elapsed_label;
    out->total = v->total_label;
    out->format = v->format_expanded;
    out->progress = v->progress_bar;
    out->thumb = v->progress_thumb;
    out->compact_album = v->mc_album;
    out->compact_artist = v->mc_artist;
    out->compact_format = v->mc_format;
    out->expanded_album = v->me_album;
    out->expanded_artist = v->me_artist;
}

void nowplaying_gpu_title(const NowPlaying *v, int expanded, NowPlayingTitle *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!v) return;
    if (expanded) {
        out->view = v->me_title_view;
        out->strip = v->me_title_strip;
        out->label = v->me_title;
        out->dup = v->me_title_dup;
        out->mask_left = v->me_mask[0];
        out->mask_right = v->me_mask[1];
    } else {
        out->view = v->mc_title_view;
        out->strip = v->mc_title_strip;
        out->label = v->mc_title;
        out->dup = v->mc_title_dup;
        out->mask_left = v->mc_mask[0];
        out->mask_right = v->mc_mask[1];
    }
}

void nowplaying_destroy(NowPlaying *v) {
    if (!v) return;
    /* Widgets are children of the player layer, which ui.c deletes. */
    free(v);
}
