/* page_nowplaying.c - see page_nowplaying.h. */
#include "frontends/lvgl/page/nowplaying.h"
#include "frontends/lvgl/ui/gpu_home.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_transport.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Widths of the text beside the cover: in the middle, and with the two
 * buttons of the mini row at the right edge. */
#define META_W       (UI_SCREEN_W - 2 * UI_MARGIN - UI_COVER_COMPACT - META_GAP)
#define META_W_MINI  200
#define META_GAP     20
#define WIDE         (UI_SCREEN_W - 2 * UI_MARGIN)

/* Inside the transport block: the bar, the times under it, then the buttons. */
#define BAR_Y        20
#define BAR_H        5
#define TIMES_Y      (BAR_Y + 16)
#define THUMB        18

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
    lv_obj_t *me_title;
    lv_obj_t *me_title_view;
    lv_obj_t *me_title_strip;
    lv_obj_t *me_title_dup;
    lv_obj_t *me_mask[2];
    lv_obj_t *me_sub;           /* artist and album */

    /* transport */
    lv_obj_t *transport;
    lv_obj_t *elapsed_label;
    lv_obj_t *total_label;
    lv_obj_t *format_expanded;
    lv_obj_t *format_tap;       /* over it; the line itself is too low */
    lv_obj_t *progress_bar;
    lv_obj_t *progress_thumb;
    lv_obj_t *seek_area;
    UiTransport buttons;
    UiTransportHooks keys;

    /* A long title only scrolls while playing on a lit screen. */
    int playing_cache;
    int dimmed;
    int narrow;             /* the compact text makes room for the buttons */
    int marquee_total[2];   /* px per loop, compact/expanded; 0 = title fits */
    int marquee_running[2];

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
    /* Not bg_opa: LVGL skips a background whose own opacity is 0. */
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_main_opa(m, right ? 0 : 255, 0);
    lv_obj_set_style_bg_grad_opa(m, right ? 255 : 0, 0);
    ui_set_hidden(m, 1);
    return m;
}

static void make_marquee(const lv_font_t *font, lv_obj_t *parent, int x, int y,
                         int w, int h, lv_obj_t **view_out, lv_obj_t **strip_out,
                         lv_obj_t **label_out, lv_obj_t **dup_out, lv_obj_t **masks) {
    lv_obj_t *view = ui_obj_new(parent, x, y, w, h);
    lv_obj_set_overflow_visible(view, false);
    lv_obj_set_style_clip_corner(view, true, 0);
    lv_obj_t *strip = ui_obj_new(view, 0, 2, w, h);
    lv_obj_t *l1 = ui_label_new_overflow(strip, "", font, C_TEXT_STRONG, 0, 0);
    lv_obj_t *l2 = ui_label_new_overflow(strip, "", font, C_TEXT_STRONG, 0, 0);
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

/* An endless animation keeps the GPU home page drawing at 60 fps, so stop it
 * while nobody is following the title.  Stopped, the title rests at its start,
 * where a left edge fade would only hide the first letters. */
static void marquee_apply(NowPlaying *v, int expanded) {
    lv_obj_t *strip = expanded ? v->me_title_strip : v->mc_title_strip;
    lv_obj_t **masks = expanded ? v->me_mask : v->mc_mask;
    int total = v->marquee_total[expanded];
    int run = total > 0 && v->playing_cache && !v->dimmed;
    if (!strip || run == v->marquee_running[expanded]) return;
    v->marquee_running[expanded] = run;
    ui_set_hidden(masks[0], !run);
    if (!run) {
        lv_anim_delete(strip, marquee_x_cb);
        lv_obj_set_x(strip, 0);
        return;
    }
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

static void set_marquee_title(NowPlaying *v, int expanded, const char *text) {
    lv_obj_t *view = expanded ? v->me_title_view : v->mc_title_view;
    lv_obj_t *strip = expanded ? v->me_title_strip : v->mc_title_strip;
    lv_obj_t *l1 = expanded ? v->me_title : v->mc_title;
    lv_obj_t *l2 = expanded ? v->me_title_dup : v->mc_title_dup;
    lv_obj_t **masks = expanded ? v->me_mask : v->mc_mask;
    if (!view || !strip || !l1 || !l2 || !text) return;

    lv_anim_delete(strip, marquee_x_cb);
    v->marquee_running[expanded] = 0;
    v->marquee_total[expanded] = 0;
    lv_obj_set_pos(strip, 0, 2);
    lv_label_set_text(l1, text);
    lv_label_set_text(l2, text);
    lv_obj_set_pos(l1, 0, 0);
    lv_obj_update_layout(l1);
    /* LVGL reports display units; the layout below and every setter work in
     * design units, so convert once here. */
    int tw = ui_un((int)lv_obj_get_self_width(l1));
    int vw = expanded ? WIDE : v->narrow ? META_W_MINI : META_W;
    if (tw <= vw) {
        ui_set_hidden(l2, 1);
        ui_set_hidden(masks[0], 1);
        ui_set_hidden(masks[1], 1);
        lv_obj_set_width(strip, vw);
        lv_obj_set_pos(l1, 0, 0);
        lv_obj_set_pos(l2, 0, 0);
        return;
    }

    const int gap = 30;
    int total = tw + gap;
    lv_obj_set_width(strip, 2 * tw + gap);
    lv_obj_set_pos(l1, 0, 0);
    lv_obj_set_pos(l2, total, 0);
    ui_set_hidden(l2, 0);
    ui_set_hidden(masks[0], 1);
    ui_set_hidden(masks[1], 0);
    v->marquee_total[expanded] = total;
    marquee_apply(v, expanded);
}

/* 1:17, and "−2:17" for what is left. */
static void set_time(lv_obj_t *label, int s, int left) {
    if (s < 0) s = 0;
    lv_label_set_text_fmt(label, "%s%d:%02d", left && s ? "\xE2\x88\x92" : "",
                          s / 60, s % 60);
}

/* ------------------------------------------------------------------ */
/* builders                                                            */
/* ------------------------------------------------------------------ */

static void place_thumb(NowPlaying *v, int per_mille) {
    lv_obj_set_pos(v->progress_thumb,
                   UI_MARGIN + WIDE * per_mille / 1000 - THUMB / 2,
                   BAR_Y + (BAR_H - THUMB) / 2);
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

/* Title, artist and album from the top of the cover, the format on its bottom
 * edge. */
static void cb_format(lv_event_t *e) {
    NowPlaying *v = lv_event_get_user_data(e);
    if (v->hooks.on_format) v->hooks.on_format(v->hooks.ctx);
}

static lv_obj_t *format_tap(NowPlaying *v, lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = ui_obj_new(parent, x, y, w, h);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(o);
    lv_obj_add_event_cb(o, cb_format, LV_EVENT_CLICKED, v);
    return o;
}

static void make_meta_compact(NowPlaying *v) {
    const UiFonts *f = v->fonts;
    lv_obj_t *m = ui_obj_new(v->layer, UI_MARGIN + UI_COVER_COMPACT + META_GAP,
                             8, META_W, UI_COVER_COMPACT);
    v->meta_compact = m;
    make_marquee(f->text_lg, m, 0, 0, META_W, 42,
                 &v->mc_title_view, &v->mc_title_strip, &v->mc_title, &v->mc_title_dup,
                 v->mc_mask);
    v->mc_artist = ui_label_new_overflow(m, "", f->text_sm, C_MUTED, 0, 40);
    ui_label_dot_overflow(v->mc_artist, META_W, 27, LV_TEXT_ALIGN_LEFT);
    v->mc_album = ui_label_new_overflow(m, "", f->text_sm, C_DIM, 0, 68);
    ui_label_dot_overflow(v->mc_album, META_W, 27, LV_TEXT_ALIGN_LEFT);
    v->mc_format = ui_label_new_overflow(m, "", f->text_xs, C_MUTED, 0,
                                         UI_COVER_COMPACT - 22);
    ui_label_dot_overflow(v->mc_format, META_W, 25, LV_TEXT_ALIGN_LEFT);
    (void)format_tap(v, m, 0, UI_COVER_COMPACT - 48, META_W, 48);
}

static void make_meta_expanded(NowPlaying *v) {
    lv_obj_t *m = ui_obj_new(v->layer, UI_MARGIN, 0, WIDE, 84);
    v->meta_expanded = m;
    make_marquee(v->fonts->text_xl, m, 0, 0, WIDE, 50,
                 &v->me_title_view, &v->me_title_strip, &v->me_title, &v->me_title_dup,
                 v->me_mask);
    v->me_sub = ui_label_new_overflow(m, "", v->fonts->text_base, C_MUTED, 0, 50);
    ui_label_dot_overflow(v->me_sub, WIDE, 29, LV_TEXT_ALIGN_LEFT);
}

static void make_transport(NowPlaying *v) {
    const UiFonts *f = v->fonts;
    lv_obj_t *tr = ui_obj_new(v->layer, 0, 0, UI_SCREEN_W, 200);
    v->transport = tr;

    v->elapsed_label = ui_label_new_overflow(tr, "0:00", f->text_xs, C_DIM,
                                             UI_MARGIN, TIMES_Y);
    v->total_label = ui_label_new_overflow(tr, "0:00", f->text_xs, C_DIM, 0, 0);
    lv_obj_align(v->total_label, LV_ALIGN_TOP_RIGHT, -UI_MARGIN, TIMES_Y);
    v->format_expanded = ui_label_new_overflow(tr, "", f->text_xs, C_MUTED, 0, 0);
    lv_label_set_long_mode(v->format_expanded, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(v->format_expanded, 270);
    lv_obj_set_style_text_align(v->format_expanded, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(v->format_expanded, LV_ALIGN_TOP_MID, 0, TIMES_Y);
    ui_set_hidden(v->format_expanded, 1);

    v->progress_bar = ui_progress(tr, UI_MARGIN, BAR_Y, WIDE, 0);
    v->progress_thumb = ui_obj_new(tr, 0, 0, THUMB, THUMB);
    lv_obj_set_style_radius(v->progress_thumb, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(v->progress_thumb, C_STRONG, 0);
    lv_obj_set_style_bg_opa(v->progress_thumb, LV_OPA_COVER, 0);
    place_thumb(v, 0);

    v->seek_area = ui_obj_new(tr, UI_MARGIN, 0, WIDE, 52);
    lv_obj_add_flag(v->seek_area, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(v->seek_area);
    lv_obj_add_event_cb(v->seek_area, cb_seek, LV_EVENT_PRESSED, v);
    lv_obj_add_event_cb(v->seek_area, cb_seek, LV_EVENT_PRESSING, v);
    lv_obj_add_event_cb(v->seek_area, cb_seek, LV_EVENT_RELEASED, v);

    /* On top of the lower part of the seek area, only while it is shown. */
    v->format_tap = format_tap(v, tr, (UI_SCREEN_W - 270) / 2, TIMES_Y - 2, 270, 38);
    ui_set_hidden(v->format_tap, 1);

    v->keys = (UiTransportHooks){
        .on_list = v->hooks.on_list, .on_prev = v->hooks.on_prev,
        .on_toggle = v->hooks.on_toggle, .on_next = v->hooks.on_next,
        .on_mode = v->hooks.on_mode, .ctx = v->hooks.ctx,
    };
    ui_transport(&v->buttons, tr, 14, 0, UI_TRANSPORT_W, &v->keys);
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
                          const char *artist, const char *codec,
                          const char *format, int duration_s) {
    if (!v) return;
    const char *t = title ? title : "";
    char line[512];

    set_marquee_title(v, 0, t);
    set_marquee_title(v, 1, t);
    lv_label_set_text(v->mc_artist, artist ? artist : "");
    lv_label_set_text(v->mc_album, album ? album : "");
    nowplaying_credit(line, sizeof(line), artist, album);
    lv_label_set_text(v->me_sub, line);

    lv_label_set_text(v->mc_format, format ? format : "");
    snprintf(line, sizeof(line), "%s %s", codec ? codec : "", format ? format : "");
    lv_label_set_text(v->format_expanded, line);
    set_time(v->total_label, duration_s, 1);
}

void nowplaying_credit(char *buf, size_t cap, const char *artist,
                       const char *album) {
    const int both = artist && artist[0] && album && album[0];
    snprintf(buf, cap, "%s%s%s", artist ? artist : "", both ? " · " : "",
             album ? album : "");
}

void nowplaying_clear(NowPlaying *v) {
    if (!v) return;
    nowplaying_set_track(v, "", "", "", "", "", 0);
    lv_label_set_text(v->elapsed_label, "-:--");
    lv_label_set_text(v->total_label, "-:--");
}

void nowplaying_set_playing(NowPlaying *v, int playing) {
    if (!v) return;
    v->playing_cache = playing;
    ui_transport_set_playing(&v->buttons, playing);
    marquee_apply(v, 0);
    marquee_apply(v, 1);
}

void nowplaying_set_dimmed(NowPlaying *v, int dimmed) {
    if (!v || v->dimmed == dimmed) return;
    v->dimmed = dimmed;
    marquee_apply(v, 0);
    marquee_apply(v, 1);
}

void nowplaying_set_progress(NowPlaying *v, int elapsed_s, int duration_s) {
    if (!v || duration_s <= 0) return;

    int pct = (int)((int64_t)elapsed_s * 1000 / duration_s);
    if (pct < 0) pct = 0;
    if (pct > 1000) pct = 1000;

    lv_bar_set_value(v->progress_bar, pct, LV_ANIM_OFF);
    set_time(v->elapsed_label, elapsed_s, 0);
    set_time(v->total_label, duration_s - elapsed_s, 1);
    place_thumb(v, pct);
}

void nowplaying_set_mode(NowPlaying *v, int play_mode) {
    if (v) ui_transport_set_mode(&v->buttons, play_mode);
}

/* `opa` 0..1 on one object of the home scene. */
static void fade(lv_obj_t *o, double opa) {
    opa = opa < 0 ? 0 : opa > 1 ? 1 : opa;
    ui_set_layered_opa(o, (lv_opa_t)(opa * 255));
    ui_set_hidden(o, opa < 0.01);
}

/* The two buttons of the mini row stand where a long artist or title ends.
 * Both are shortened when the buttons start to appear. */
static void set_narrow(NowPlaying *v, int narrow) {
    if (v->narrow == narrow) return;
    v->narrow = narrow;
    const int w = narrow ? META_W_MINI : META_W;
    lv_obj_set_width(v->mc_title_view, w);
    lv_obj_set_x(v->mc_mask[1], w - 24);
    lv_obj_set_width(v->mc_artist, w);
    /* A title that fits, or that scrolls either way, stays as it is. */
    const int tw = ui_un((int)lv_obj_get_self_width(v->mc_title));
    if ((tw > w) != (v->marquee_total[0] > 0)) {
        char *t = lv_strdup(lv_label_get_text(v->mc_title));
        if (t) set_marquee_title(v, 0, t);
        lv_free(t);
    }
    gpu_home_mark_dirty(GPU_HOME_DIRTY_META);
}

void nowplaying_set_pull(NowPlaying *v, double pull, int cover_size,
                         int cover_y) {
    if (!v) return;
    /* The same two numbers as in page/pull.c. */
    const double down = pull > 0 ? pow(pull, 1.5) : 0;
    const double m = pull < 0 ? -pull : 0;

    /* Beside the cover.  It gives way to the growing cover, and keeps only the
     * title and the artist in the mini row. */
    lv_obj_set_pos(v->meta_compact,
                   UI_MARGIN + cover_size + META_GAP - (int)(6.0 * m + 0.5),
                   cover_y);
    fade(v->meta_compact, 1.0 - 4.0 * down);
    lv_obj_set_y(v->mc_title_view, (int)(4.0 * m + 0.5));
    lv_obj_set_y(v->mc_artist, 40 + (int)(4.0 * m + 0.5));
    fade(v->mc_album, 1.0 - 3.0 * m);
    fade(v->mc_format, 1.0 - 3.0 * m);
    set_narrow(v, m > 0.5);

    /* Under the large cover. */
    const double wide = (down - 0.8) * 5.0;
    const int extra = (int)(UI_PANEL_EXTRA * down + 0.5);
    lv_obj_set_y(v->meta_expanded, 174 + (int)(280.0 * down + 0.5) + extra / 2);
    fade(v->meta_expanded, wide);
    fade(v->format_expanded, wide);
    ui_set_hidden(v->format_tap, wide < 1.0);

    /* Bar, times and buttons. */
    lv_obj_set_y(v->transport,
                 172 - BAR_Y + (int)(379.0 * down - 86.0 * m + 0.5) + extra);
    lv_obj_set_y(v->buttons.row, BAR_Y + 42 + (int)(11.0 * down - 34.0 * m + 0.5));
    fade(v->buttons.row, 1.0 - 2.0 * m);
    fade(v->progress_thumb, 1.0 - 2.0 * m);
    fade(v->elapsed_label, 1.0 - 4.0 * m);
    fade(v->total_label, 1.0 - 4.0 * m);
    ui_set_hidden(v->seek_area, m > 0.1);
}

lv_obj_t *nowplaying_compact_obj(const NowPlaying *v) { return v ? v->meta_compact : NULL; }

lv_obj_t *nowplaying_expanded_obj(const NowPlaying *v) { return v ? v->meta_expanded : NULL; }

lv_obj_t *nowplaying_transport_obj(const NowPlaying *v) { return v ? v->transport : NULL; }

void nowplaying_gpu_parts(const NowPlaying *v, NowPlayingGpuParts *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!v) return;
    out->controls = v->buttons.row;
    out->elapsed = v->elapsed_label;
    out->total = v->total_label;
    out->format = v->format_expanded;
    out->progress = v->progress_bar;
    out->thumb = v->progress_thumb;
    out->compact_album = v->mc_album;
    out->compact_artist = v->mc_artist;
    out->compact_format = v->mc_format;
    out->expanded_sub = v->me_sub;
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
