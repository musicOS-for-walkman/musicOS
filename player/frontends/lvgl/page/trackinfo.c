/* page_trackinfo.c - see page_trackinfo.h.
 *
 * A small settings-style sheet built at open time.  The row helpers are local
 * on purpose: settings' add_row() is tied to SettingsUI and its fixed value
 * column, while this sheet needs a stacked path row and clickable index rows.
 */
#include "frontends/lvgl/page/trackinfo.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "shared/pathcfg.h"
#include "shared/display_config.h"
#include "frontends/lvgl/ui/gpu_panel.h"
#include "frontends/lvgl/ui/gpu_scene.h"
#include "frontends/lvgl/app/display_lvgl.h"

#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/ui/ui_motion.h"
#include "frontends/lvgl/ui/ui_pick.h"
#include "frontends/lvgl/ui/ui_rows.h"
#include "frontends/lvgl/ui/ui_sheet.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define SHEET_H       UI_SHEET_MAX
#define SHEET_HEADER  UI_SHEET_HEAD
#define LINK_MAX      (MF_MAX_TRACK_ARTISTS + 4)
#define PICK_MAX      32

enum {
    LINK_NONE = -1,
    LINK_ARTIST = 0,
    LINK_ALBUM,
    LINK_FILE,
};

typedef struct {
    TrackInfoSheet *sheet;
    int kind;
    char value[128];
    char album_artist[128];
} TrackInfoLink;

typedef struct {
    char path[512];
    char name[128];
} PickerPlaylist;

struct TrackInfoSheet {
    const UiFonts *fonts;
    TrackInfoHooks hooks;

    lv_obj_t *overlay;
    lv_obj_t *sheet;
    lv_obj_t *body;

    int open;
    int animating;
    int gpu_active;
    int content_h;
    uint32_t interaction_until;
    int link_count;
    TrackInfoLink links[LINK_MAX];

    /* "Add to playlist" shortcut.  The picker is a modal child of overlay so
     * it can sit above the sheet without touching page_depth. */
    char track_path[512];
    char track_title[128];
    lv_obj_t *last_value_label, *lufs_label;
    lv_timer_t *lufs_timer;
    int lufs_requested;
    lv_obj_t *picker;
    lv_obj_t *picker_list;
    int picker_gpu;
    PickerPlaylist playlists[PICK_MAX];
    int playlist_count;
};

/* ------------------------------------------------------------------ */
/* formatting                                                          */
/* ------------------------------------------------------------------ */

static void fmt_rate(int rate, char *out, size_t cap) {
    if (rate <= 0) { out[0] = 0; return; }
    if (rate % 1000 == 0)
        snprintf(out, cap, "%d kHz", rate / 1000);
    else
        snprintf(out, cap, "%.1f kHz", rate / 1000.0);
}

static int parse_rate(const MfTrackInfo *t) {
    if (t->sample_rate > 0) return t->sample_rate;
    const char *p = strstr(t->format, "kHz");
    if (!p) return 0;
    char *end = NULL;
    double khz = strtod(t->format, &end);
    if (end == t->format || khz <= 0) return 0;
    return (int)(khz * 1000.0 + 0.5);
}

static int parse_bit_depth(const MfTrackInfo *t) {
    if (t->bit_depth > 0) return t->bit_depth;
    const char *p = strstr(t->format, "bit");
    if (!p) return 0;
    const char *end = p;
    while (end > t->format && end[-1] == ' ') end--;
    const char *start = end;
    while (start > t->format && isdigit((unsigned char)start[-1])) start--;
    if (start == end) return 0;
    return atoi(start);
}

static int fmt_lufs(TrackInfoSheet *s, const char *path, char *out, size_t cap) {
    if (!path || !*path) { snprintf(out, cap, "—"); return 0; }
    double lufs = 0.0;
    int rc = ui_loudness_lookup(path, &lufs);
    if (rc == 0) { snprintf(out, cap, "%.1f LUFS", lufs); return 0; }
    snprintf(out, cap, "%s", TR(STR_PAGE_TI_UNANALYZED));
    /* Queue analysis only once loudness.get confirms missing (rc < 0). */
    if (rc < 0 && s && !s->lufs_requested) {
        s->lufs_requested = 1;
        ui_loudness_request(path);
    }
    return 1;
}

static void lufs_timer_cb(lv_timer_t *t) {
    TrackInfoSheet *s = (TrackInfoSheet *)lv_timer_get_user_data(t);
    if (!s || !s->open || !s->lufs_label || !s->track_path[0]) { lv_timer_pause(t); return; }
    char buf[48];
    if (!fmt_lufs(s, s->track_path, buf, sizeof(buf))) {
        lv_label_set_text(s->lufs_label, buf);
        if (s->gpu_active) gpu_panel_invalidate();
        lv_timer_pause(t);
    }
}

static void fmt_duration(int seconds, char *out, size_t cap) {
    if (seconds <= 0) { out[0] = 0; return; }
    if (seconds >= 3600)
        snprintf(out, cap, "%d:%02d:%02d", seconds / 3600,
                 (seconds % 3600) / 60, seconds % 60);
    else
        snprintf(out, cap, "%d:%02d", seconds / 60, seconds % 60);
}

static void fmt_size(long long bytes, char *out, size_t cap) {
    if (bytes <= 0) { out[0] = 0; return; }
    if (bytes >= 1024LL * 1024 * 1024)
        snprintf(out, cap, "%.1f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    else if (bytes >= 1024 * 1024)
        snprintf(out, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024)
        snprintf(out, cap, "%.0f KB", (double)bytes / 1024.0);
    else
        snprintf(out, cap, "%lld B", bytes);
}

static void fmt_bitrate(const MfTrackInfo *t, char *out, size_t cap) {
    out[0] = 0;
    int duration = (int)(t->duration_ms / 1000);
    if (t->file_size <= 0 || duration <= 0) return;
    long long kbps = (t->file_size * 8) / (1000LL * duration);
    if (kbps <= 0) return;
    snprintf(out, cap, "%lld kbps", kbps);
}

/* ------------------------------------------------------------------ */
/* rows                                                                */
/* ------------------------------------------------------------------ */

/* Row callbacks need a stable pointer for the lifetime of the built sheet. */
static void link_cb(lv_event_t *e) {
    TrackInfoLink *l = (TrackInfoLink *)lv_event_get_user_data(e);
    if (!l || !l->sheet) return;
    TrackInfoSheet *s = l->sheet;

    track_info_close(s);
    if (l->kind == LINK_ARTIST && s->hooks.on_open_artist)
        s->hooks.on_open_artist(s->hooks.ctx, l->value);
    else if (l->kind == LINK_ALBUM && s->hooks.on_open_album)
        s->hooks.on_open_album(s->hooks.ctx, l->value, l->album_artist);
    else if (l->kind == LINK_FILE && s->hooks.on_open_file_dir)
        s->hooks.on_open_file_dir(s->hooks.ctx, s->track_path);
}

static int add_row(TrackInfoSheet *s, int y, const char *label, const char *value,
                   int link, const char *album_artist) {
    if (!value || !value[0]) return y;
    TrackInfoLink *l = NULL;
    if (link != LINK_NONE && s->link_count < LINK_MAX) {
        l = &s->links[s->link_count++];
        l->sheet = s;
        l->kind = link;
        snprintf(l->value, sizeof(l->value), "%s", value);
        if (album_artist)
            snprintf(l->album_artist, sizeof(l->album_artist), "%s", album_artist);
    }
    char vloc[256];
    UiRow r = ui_fact_row(s->body, y, s->fonts, label,
                          i18n_localize(value, vloc, sizeof(vloc)),
                          l ? link_cb : NULL, l);
    s->last_value_label = r.value;
    return y + r.h;
}

static int add_path_row(TrackInfoSheet *s, int y, const char *path) {
    if (!path || !path[0]) return y;
    const int h = UI_ROW_L + UI_GAP, w = UI_SCREEN_W - 2 * UI_MARGIN;
    lv_obj_t *row = ui_obj_new(s->body, 0, y, UI_SCREEN_W, h);
    ui_label_new(row, TR(STR_PAGE_TI_PATH), s->fonts->text_sm, C_DIM, UI_MARGIN, 12);
    /* Paths are long and have no spaces.  Give them two lines at the small
     * face; the second line clips rather than pushing the rows below it. */
    lv_obj_t *value = ui_label_new(row, path, s->fonts->text_xs, C_TEXT, UI_MARGIN, 42);
    lv_label_set_long_mode(value, LV_LABEL_LONG_WRAP);
    lv_obj_set_size(value, w, 50);
    lv_obj_set_overflow_visible(value, false);
    ui_line(row, UI_MARGIN, h - 1, w);
    return y + h;
}

/* ------------------------------------------------------------------ */
/* add-to-playlist picker                                              */
/* ------------------------------------------------------------------ */

static void trackinfo_gpu_close(TrackInfoSheet *s) {
    if (!s || !s->gpu_active) return;
    gpu_panel_close();
    display_set_gpu_render(0);
    gpu_scene_release(GPU_SCENE_PANEL);
    display_force_redraw();
    s->gpu_active = 0;
}

static void trackinfo_gpu_open(TrackInfoSheet *s) {
    if (!s || !s->open || s->gpu_active || !s->overlay || !s->body) return;
    /* The GPU master switch turns every scene off; a sheet built on top of the
     * panel scene must respect it too, or "GPU 关闭" still produced a GL
     * surface here (2026-11-24 review GPU-02). */
    if (!display_config_gpu_master()) return;
    if (gpu_scene_claim(GPU_SCENE_PANEL) != 0) return;
    if (gpu_panel_open_sheet(s->overlay, s->body, s->fonts, 1) != 0) {
        gpu_scene_release(GPU_SCENE_PANEL);
        return;
    }
    display_set_gpu_render(1);
    s->gpu_active = 1;
}

static void picker_gpu_close(TrackInfoSheet *s) {
    if (!s || !s->picker_gpu) return;
    gpu_panel_close();
    display_set_gpu_render(0);
    gpu_scene_release(GPU_SCENE_PANEL);
    display_force_redraw();
    s->picker_gpu = 0;
}

static void picker_gpu_open(TrackInfoSheet *s) {
    if (!s || !s->picker || !s->picker_list || s->picker_gpu) return;
    if (!display_config_gpu_master()) return;
    if (gpu_scene_claim(GPU_SCENE_PANEL) != 0) return;
    if (gpu_panel_open_sheet(s->picker, s->picker_list, s->fonts, 1) != 0) {
        gpu_scene_release(GPU_SCENE_PANEL);
        return;
    }
    display_set_gpu_render(1);
    s->picker_gpu = 1;
}

static void picker_close(TrackInfoSheet *s) {
    if (!s || !s->picker) return;
    picker_gpu_close(s);
    lv_obj_delete(s->picker);
    s->picker = NULL;
    s->picker_list = NULL;
}

static void picker_close_cb(lv_event_t *e) {
    TrackInfoSheet *s = (TrackInfoSheet *)lv_event_get_user_data(e);
    picker_close(s);
    trackinfo_gpu_open(s);
}

static const char *picker_name_at(void *user, int i) {
    return ((TrackInfoSheet *)user)->playlists[i].name;
}

static const char *picker_path_at(void *user, int i) {
    return ((TrackInfoSheet *)user)->playlists[i].path;
}

static void picker_row_cb(lv_event_t *e) {
    TrackInfoSheet *s = (TrackInfoSheet *)lv_event_get_user_data(e);
    if (!s) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(
        lv_event_get_current_target_obj(e));
    if (idx < 0 || idx >= s->playlist_count) return;
    char msg[192];
    if (ui_m3u_append(s->playlists[idx].path, s->track_path) != 0) {
        snprintf(msg, sizeof(msg), TR(STR_PAGE_TI_PLAYLIST_WRITE_ERR), strerror(errno));
        if (s->hooks.on_toast) s->hooks.on_toast(s->hooks.ctx, msg);
        return;
    }
    ui_lib_playlist_refresh(s->playlists[idx].path);
    snprintf(msg, sizeof(msg), TR(STR_PAGE_TI_ADDED_TO), s->playlists[idx].name);
    picker_close(s);
    trackinfo_gpu_open(s);
    if (s->hooks.on_toast) s->hooks.on_toast(s->hooks.ctx, msg);
}

static void picker_open(TrackInfoSheet *s) {
    if (!s || !s->overlay || !s->track_path[0]) return;
    trackinfo_gpu_close(s);
    picker_close(s);
    s->playlist_count = 0;
    int total = ui_lib_playlist_count();
    for (int i = 0; i < total && s->playlist_count < PICK_MAX; i++) {
        MfPlaylistInfo p;
        if (!ui_lib_playlist_at(i, &p)) continue;
        PickerPlaylist *dst = &s->playlists[s->playlist_count++];
        snprintf(dst->path, sizeof(dst->path), "%s", p.path);
        snprintf(dst->name, sizeof(dst->name), "%s", p.name);
    }

    UiPickParams p = {
        .count = s->playlist_count,
        .name_at = picker_name_at, .path_at = picker_path_at,
        .row_cb = picker_row_cb, .close_cb = picker_close_cb, .user = s,
    };
    UiSheet sh;
    ui_pick_playlist(&sh, s->overlay, s->fonts, &p);
    s->picker = sh.shade;
    s->picker_list = sh.body;
    picker_gpu_open(s);
}

static void action_cb(lv_event_t *e) {
    picker_open((TrackInfoSheet *)lv_event_get_user_data(e));
}

/* ------------------------------------------------------------------ */
/* data -> rows                                                        */
/* ------------------------------------------------------------------ */

static int build_rows(TrackInfoSheet *s, const MfTrackInfo *t) {
    lv_obj_clean(s->body);
    s->link_count = 0;
    s->last_value_label = s->lufs_label = NULL;
    s->lufs_requested = 0;
    if (s->lufs_timer) lv_timer_pause(s->lufs_timer);
    snprintf(s->track_path, sizeof(s->track_path), "%s", t->path);
    snprintf(s->track_title, sizeof(s->track_title), "%s", t->title);
    int y = 0;

    y = ui_section_label(s->body, y, s->fonts, TR(STR_PAGE_TI_SEC_ACTIONS));
    UiRowParams add = {
        .icon = LV_SYMBOL_LIST, .title = TR(STR_PAGE_TI_ADD_TO_PLAYLIST),
        .chevron = 1, .cb = action_cb, .user = s,
    };
    y += ui_row(s->body, y, s->fonts, &add).h;
    const char *base = strrchr(t->path, '/');
    base = base ? base + 1 : t->path;
    y = add_row(s, y, TR(STR_PAGE_TI_FILENAME), base, LINK_FILE, NULL);

    char rate[32], depth[32], duration[32], size[32], bitrate[32], channels[32];
    fmt_rate(parse_rate(t), rate, sizeof(rate));
    int bits = parse_bit_depth(t);
    if (bits > 0) snprintf(depth, sizeof(depth), "%d bit", bits);
    else depth[0] = 0;
    fmt_duration((int)(t->duration_ms / 1000), duration, sizeof(duration));
    fmt_size(t->file_size, size, sizeof(size));
    fmt_bitrate(t, bitrate, sizeof(bitrate));
    if (t->channels == 1) snprintf(channels, sizeof(channels), "%s", TR(STR_PAGE_TI_MONO));
    else if (t->channels == 2) snprintf(channels, sizeof(channels), "%s", TR(STR_PAGE_TI_STEREO));
    else if (t->channels > 2) snprintf(channels, sizeof(channels), TR(STR_PAGE_TI_CHANNELS_FMT), t->channels);
    else channels[0] = 0;

    y = ui_section_label(s->body, y, s->fonts, TR(STR_PAGE_TI_SEC_BASIC));
    y = add_row(s, y, TR(STR_PAGE_TI_TITLE), t->title[0] ? t->title : "—", LINK_NONE, NULL);

    int artists = t->artist_count;
    if (artists > MF_MAX_TRACK_ARTISTS) artists = MF_MAX_TRACK_ARTISTS;
    if (artists == 0 && t->artist[0]) {
        int link = LINK_ARTIST;
        y = add_row(s, y, TR(STR_PAGE_TI_ARTIST), t->artist, link, NULL);
    }
    for (int i = 0; i < artists; i++) {
        if (!t->artists[i][0]) continue;
        int link = t->artist[0] ? LINK_ARTIST : LINK_NONE;
        y = add_row(s, y, i == 0 ? TR(STR_PAGE_TI_ARTIST) : "", t->artists[i], link, NULL);
    }

    const char *album = t->album[0] ? t->album : UI_LIB_UNKNOWN_ALBUM;
    y = add_row(s, y, TR(STR_PAGE_TI_ALBUM), album, t->album[0] ? LINK_ALBUM : LINK_NONE,
                t->album_artist);

    if (t->album_artist[0]) {
        int link = ui_lib_has_track_artist(t->album_artist) ? LINK_ARTIST : LINK_NONE;
        y = add_row(s, y, TR(STR_PAGE_TI_ALBUM_ARTIST), t->album_artist, link, NULL);
    }
    if (t->track_no > 0) {
        char no[16];
        snprintf(no, sizeof(no), "%02d", t->track_no);
        y = add_row(s, y, TR(STR_PAGE_TI_TRACK_NO), no, LINK_NONE, NULL);
    }
    if (t->disc_no > 0) {
        char no[16];
        snprintf(no, sizeof(no), "%d", t->disc_no);
        y = add_row(s, y, TR(STR_PAGE_TI_DISC_NO), no, LINK_NONE, NULL);
    }

    y = ui_section_label(s->body, y, s->fonts, TR(STR_PAGE_TI_SEC_AUDIO));
    y = add_row(s, y, TR(STR_PAGE_TI_CODEC), t->codec[0] ? t->codec : "—", LINK_NONE, NULL);
    y = add_row(s, y, TR(STR_PAGE_TI_SAMPLE_RATE), rate, LINK_NONE, NULL);
    y = add_row(s, y, TR(STR_PAGE_TI_BIT_DEPTH), depth, LINK_NONE, NULL);
    int out_bits = s->hooks.output_bits ? s->hooks.output_bits() : 0;
    if (out_bits > 0) {
        /* Library metadata wins when present; a file opened directly (no
         * library row, so bits == 0) falls back to the live decoder depth.
         * Without either, omit the qualifier instead of claiming 原生. */
        int src_bits = bits;
        if (src_bits <= 0 && s->hooks.source_bits)
            src_bits = s->hooks.source_bits();
        const char *name = out_bits >= 32 ? "S32" : out_bits >= 24 ? "S24" : "S16";
        char out[40];
        if (src_bits > 0 && src_bits > out_bits)
            snprintf(out, sizeof(out), TR(STR_PAGE_TI_OUT_DOWN_FMT), name, src_bits);
        else if (src_bits > 0 && out_bits > src_bits)
            snprintf(out, sizeof(out), TR(STR_PAGE_TI_OUT_UP_FMT), name, src_bits);
        else if (src_bits > 0)
            snprintf(out, sizeof(out), TR(STR_PAGE_TI_OUT_NATIVE_FMT), name);
        else
            snprintf(out, sizeof(out), "%s", name);
        y = add_row(s, y, TR(STR_PAGE_TI_OUTPUT_FMT), out, LINK_NONE, NULL);
    }
    y = add_row(s, y, TR(STR_PAGE_TI_BITRATE), bitrate, LINK_NONE, NULL);
    y = add_row(s, y, TR(STR_PAGE_TI_CHANNELS), channels, LINK_NONE, NULL);
    char lufs[48];
    int lufs_pending = fmt_lufs(s, t->path, lufs, sizeof(lufs));
    y = add_row(s, y, TR(STR_PAGE_TI_LOUDNESS), lufs, LINK_NONE, NULL);
    s->lufs_label = s->last_value_label;
    if (lufs_pending) {
        if (!s->lufs_timer) s->lufs_timer = lv_timer_create(lufs_timer_cb, 100, s);
        else lv_timer_resume(s->lufs_timer);
    }
    y = add_row(s, y, TR(STR_PAGE_TI_DURATION), duration, LINK_NONE, NULL);

    y = ui_section_label(s->body, y, s->fonts, TR(STR_PAGE_TI_SEC_FILE));
    y = add_path_row(s, y, t->path);
    y = add_row(s, y, TR(STR_PAGE_TI_SIZE), size, LINK_NONE, NULL);

    /* A little breathing room after the last row (the body scrolls). */
    ui_obj_new(s->body, 0, y, UI_SCREEN_W, 16);
    return y + 16;
}

/* ------------------------------------------------------------------ */
/* open / close                                                         */
/* ------------------------------------------------------------------ */

static void sheet_y_anim_cb(void *var, int32_t value) {
    lv_obj_set_y((lv_obj_t *)var, value);
}

static void sheet_activity_cb(lv_event_t *e) {
    TrackInfoSheet *s = (TrackInfoSheet *)lv_event_get_user_data(e);
    if (s) s->interaction_until = lv_tick_get() + 400u;
}

#ifndef MUSICOS_HOST
static void open_anim_done_cb(lv_anim_t *a) {
    TrackInfoSheet *s = (TrackInfoSheet *)lv_anim_get_user_data(a);
    if (s && s->open) {
        s->animating = 0;
        trackinfo_gpu_open(s);
    }
}

static void close_anim_done_cb(lv_anim_t *a) {
    TrackInfoSheet *s = (TrackInfoSheet *)lv_anim_get_user_data(a);
    if (s) {
        s->animating = 0;
        if (!s->open) ui_set_hidden(s->overlay, 1);
    }
}
#endif

static void close_cb(lv_event_t *e) {
    track_info_close((TrackInfoSheet *)lv_event_get_user_data(e));
}

void track_info_open(TrackInfoSheet *s, const MfTrackInfo *t) {
    if (!s || !t) return;
    picker_close(s);
    s->content_h = build_rows(s, t);
    s->open = 1;
    lv_anim_delete(s->sheet, sheet_y_anim_cb);
    ui_set_hidden(s->overlay, 0);
    lv_obj_move_foreground(s->overlay);
    lv_obj_scroll_to_y(s->body, 0, LV_ANIM_OFF);

    int sheet_h = SHEET_HEADER + s->content_h;
    if (sheet_h > SHEET_H) sheet_h = SHEET_H;
    if (sheet_h < SHEET_HEADER + UI_ROW_S) sheet_h = SHEET_HEADER + UI_ROW_S;
    lv_obj_set_height(s->sheet, sheet_h);
    lv_obj_set_height(s->body, sheet_h - SHEET_HEADER);
    int top = UI_CONTENT_H - sheet_h;
    s->animating = 1;
    s->interaction_until = lv_tick_get() + 250u;
#ifdef MUSICOS_HOST
    lv_obj_set_y(s->sheet, top);
    s->animating = 0;
    trackinfo_gpu_open(s);
#else
    lv_obj_set_y(s->sheet, UI_CONTENT_H);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s->sheet);
    lv_anim_set_exec_cb(&a, sheet_y_anim_cb);
    lv_anim_set_values(&a, UI_CONTENT_H, top);
    lv_anim_set_duration(&a, UI_T_BASE);
    lv_anim_set_path_cb(&a, UI_EASE_OUT);
    lv_anim_set_user_data(&a, s);
    lv_anim_set_completed_cb(&a, open_anim_done_cb);
    lv_anim_start(&a);
#endif
    LOG_I("trackinfo", "open title=%s\n", t->title);
}

void track_info_close(TrackInfoSheet *s) {
    if (!s || !s->open) return;
    if (s->lufs_timer) lv_timer_pause(s->lufs_timer);
    trackinfo_gpu_close(s);
    picker_close(s);
    s->open = 0;
    s->animating = 1;
    s->interaction_until = lv_tick_get() + 250u;
    lv_anim_delete(s->sheet, sheet_y_anim_cb);
#ifdef MUSICOS_HOST
    ui_set_hidden(s->overlay, 1);
    s->animating = 0;
#else
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s->sheet);
    lv_anim_set_exec_cb(&a, sheet_y_anim_cb);
    /* Start from the live (physical) position expressed in design units; the
     * exec callback re-applies ui_sz() (P1-06). */
    lv_anim_set_values(&a, (int32_t)ui_un(lv_obj_get_y(s->sheet)), UI_CONTENT_H);
    lv_anim_set_duration(&a, UI_T_BASE);
    lv_anim_set_path_cb(&a, UI_EASE_OUT);
    lv_anim_set_user_data(&a, s);
    lv_anim_set_completed_cb(&a, close_anim_done_cb);
    lv_anim_start(&a);
#endif
    LOG_I("trackinfo", "close\n");
}

int track_info_is_open(const TrackInfoSheet *s) {
    return s ? s->open : 0;
}

int track_info_wants_fast_refresh(const TrackInfoSheet *s) {
    if (!s) return 0;
    if (s->animating) return 1;
    return (int32_t)(s->interaction_until - lv_tick_get()) > 0;
}

/* ------------------------------------------------------------------ */
/* lifecycle                                                           */
/* ------------------------------------------------------------------ */

TrackInfoSheet *track_info_create(lv_obj_t *parent, const UiFonts *fonts,
                                  const TrackInfoHooks *hooks) {
    if (!parent || !fonts) return NULL;
    TrackInfoSheet *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->fonts = fonts;
    if (hooks) s->hooks = *hooks;

    UiSheet sh;
    ui_sheet_open(&sh, parent, fonts, SHEET_H, TR(STR_PAGE_TI_HEADER), NULL,
                  close_cb, s);
    s->overlay = sh.shade;
    s->sheet = sh.sheet;
    s->body = sh.body;
    lv_obj_add_event_cb(s->body, sheet_activity_cb, LV_EVENT_PRESSED, s);
    lv_obj_add_event_cb(s->body, sheet_activity_cb, LV_EVENT_PRESSING, s);
    lv_obj_add_event_cb(s->body, sheet_activity_cb, LV_EVENT_SCROLL, s);
    lv_obj_add_event_cb(s->body, sheet_activity_cb, LV_EVENT_SCROLL_BEGIN, s);

    ui_set_hidden(s->overlay, 1);
    return s;
}

void track_info_destroy(TrackInfoSheet *s) {
    if (!s) return;
    if (s->lufs_timer) { lv_timer_delete(s->lufs_timer); s->lufs_timer = NULL; }
    trackinfo_gpu_close(s);
    picker_close(s);
    lv_anim_delete(s->sheet, sheet_y_anim_cb);
    if (s->overlay) lv_obj_delete(s->overlay);
    free(s);
}
