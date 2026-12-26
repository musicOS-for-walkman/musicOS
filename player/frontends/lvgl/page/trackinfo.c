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

#define SHEET_H       620
#define SHEET_HEADER  84
#define ROW_H         56
#define LINK_MAX      (MF_MAX_TRACK_ARTISTS + 4)
#define PICK_MAX      32
#define PICK_ROW_H    64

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
    lv_obj_t *scrim;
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

static int add_section(TrackInfoSheet *s, int y, const char *text) {
    lv_obj_t *l = ui_label_new(s->body, text, s->fonts->text_sm, C_DIM, 24, y + 10);
    lv_obj_set_width(l, 432);
    return y + 40;
}

static void add_separator(lv_obj_t *parent, int y) {
    lv_obj_t *line = ui_obj_new(parent, 24, y, 432, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
}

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

    lv_obj_t *host = s->body;
    if (link != LINK_NONE && s->link_count < LINK_MAX) {
        host = ui_obj_new(s->body, 0, y, UI_SCREEN_W, ROW_H);
        lv_obj_set_clickable(host, true);
        ui_mark_interactive(host);
        ui_style_pressed(host, C_HOVER);

        TrackInfoLink *l = &s->links[s->link_count++];
        l->sheet = s;
        l->kind = link;
        snprintf(l->value, sizeof(l->value), "%s", value);
        if (album_artist)
            snprintf(l->album_artist, sizeof(l->album_artist), "%s", album_artist);
        lv_obj_add_event_cb(host, link_cb, LV_EVENT_CLICKED, l);
    }

    int linkable = host != s->body;
    int row_y = linkable ? 0 : y;
    if (label && label[0]) {
        lv_obj_t *l = ui_label_new(host, label, s->fonts->text_base, C_DIM, 24,
                                   row_y + 14);
        ui_label_dot(l, 100, 28, LV_TEXT_ALIGN_LEFT);
    }

    int value_w = linkable ? 292 : 324;
    char vloc[256];
    lv_obj_t *v = ui_label_new(host, i18n_localize(value, vloc, sizeof(vloc)),
                               s->fonts->text_base, C_TEXT, 132, row_y + 14);
    ui_label_dot(v, value_w, 28, LV_TEXT_ALIGN_LEFT);
    s->last_value_label = v;

    if (linkable) {
        lv_obj_t *chevron = ui_label_new(host, LV_SYMBOL_RIGHT,
                                         ui_icon(24), C_CHEVRON, 440,
                                         row_y + 16);
        (void)chevron;
    }

    add_separator(host, row_y + ROW_H - 1);
    return y + ROW_H;
}

static int add_path_row(TrackInfoSheet *s, int y, const char *path) {
    if (!path || !path[0]) return y;
    lv_obj_t *label = ui_label_new(s->body, TR(STR_PAGE_TI_PATH), s->fonts->text_base, C_DIM, 24, y + 8);
    lv_obj_set_width(label, 432);
    /* Paths are long and have no spaces.  Give them two lines at the small
     * face; the second line clips rather than pushing the rows below it. */
    lv_obj_t *value = ui_label_new(s->body, path, s->fonts->text_xs, C_TEXT, 24, y + 34);
    lv_label_set_long_mode(value, LV_LABEL_LONG_WRAP);
    lv_obj_set_size(value, 432, 42);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_overflow_visible(value, false);
    add_separator(s->body, y + 79);
    return y + 80;
}

/* ------------------------------------------------------------------ */
/* add-to-playlist picker                                              */
/* ------------------------------------------------------------------ */

static int m3u_append_track(const char *playlist, const char *track) {
    if (!playlist || !playlist[0] || !track || !track[0]) return -1;
    FILE *f = fopen(playlist, "a+e");
    if (!f) return -1;
    int need_nl = 0;
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz > 0) {
            if (fseek(f, sz - 1, SEEK_SET) == 0) {
                int c = fgetc(f);
                if (c != '\n' && c != '\r') need_nl = 1;
            }
        }
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    if (need_nl) fputc('\n', f);
    int ok = fprintf(f, "%s\n", track) > 0;
    if (fflush(f) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}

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

static void picker_scrim_cb(lv_event_t *e) {
    TrackInfoSheet *s = (TrackInfoSheet *)lv_event_get_user_data(e);
    picker_close(s);
    trackinfo_gpu_open(s);
}

static void picker_cancel_cb(lv_event_t *e) {
    TrackInfoSheet *s = (TrackInfoSheet *)lv_event_get_user_data(e);
    picker_close(s);
    trackinfo_gpu_open(s);
}

static void picker_row_cb(lv_event_t *e) {
    TrackInfoSheet *s = (TrackInfoSheet *)lv_event_get_user_data(e);
    if (!s) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(
        lv_event_get_current_target_obj(e));
    if (idx < 0 || idx >= s->playlist_count) return;
    char msg[192];
    if (m3u_append_track(s->playlists[idx].path, s->track_path) != 0) {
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

    lv_obj_t *ov = ui_obj_new(s->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(ov);
    lv_obj_add_event_cb(ov, picker_scrim_cb, LV_EVENT_CLICKED, s);

    lv_obj_t *card = ui_obj_new(ov, 24, UI_FROM_BOTTOM(420), 432, 420);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    ui_label_new(card, TR(STR_PAGE_TI_ADD_TO_PLAYLIST), s->fonts->text_lg, C_STRONG, 20, 18);

    lv_obj_t *list = ui_obj_new(card, 0, 58, 432, 278);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);

    if (s->playlist_count == 0) {
        lv_obj_t *empty = ui_label_new(list, TR(STR_PAGE_TI_NO_PLAYLIST),
                                       s->fonts->text_base, C_DIM, 0, 90);
        lv_obj_set_width(empty, 432);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
    } else {
        for (int i = 0; i < s->playlist_count; i++) {
            lv_obj_t *row = ui_obj_new(list, 20, i * PICK_ROW_H, 392, PICK_ROW_H);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            ui_mark_interactive(row);
            ui_style_pressed(row, C_HOVER);
            lv_obj_set_user_data(row, (void *)(intptr_t)i);
            lv_obj_add_event_cb(row, picker_row_cb, LV_EVENT_CLICKED, s);
            lv_obj_t *name = ui_label_new(row, s->playlists[i].name,
                                          s->fonts->text_base, C_TEXT, 12, 9);
            ui_label_dot(name, 330, 26, LV_TEXT_ALIGN_LEFT);
            lv_obj_t *sub = ui_label_new(row,
                                         music_path_is_sd(s->playlists[i].path)
                                             ? TR(STR_PAGE_TI_SD_M3U) : TR(STR_PAGE_TI_INTERNAL_M3U),
                                         s->fonts->text_xs, C_DIM, 12, 36);
            (void)sub;
            ui_label_new(row, LV_SYMBOL_RIGHT, ui_icon(24), C_CHEVRON, 360, 20);
            if (i + 1 < s->playlist_count) {
                lv_obj_t *line = ui_obj_new(row, 12, PICK_ROW_H - 1, 368, 1);
                lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
                lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
            }
        }
    }
    ui_button(card, 20, 352, 392, 48, TR(STR_CANCEL), s->fonts->text_base,
              UI_BTN_OUTLINE, picker_cancel_cb, s);

    s->picker = ov;
    s->picker_list = list;
    lv_obj_move_foreground(ov);
    picker_gpu_open(s);
}

static void action_cb(lv_event_t *e) {
    picker_open((TrackInfoSheet *)lv_event_get_user_data(e));
}

static int add_action_row(TrackInfoSheet *s, int y, const char *label) {
    lv_obj_t *host = ui_obj_new(s->body, 0, y, UI_SCREEN_W, ROW_H);
    lv_obj_add_flag(host, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(host);
    ui_style_pressed(host, C_HOVER);
    lv_obj_add_event_cb(host, action_cb, LV_EVENT_CLICKED, s);
    lv_obj_t *l = ui_label_new(host, label, s->fonts->text_base, C_TEXT, 24, 14);
    ui_label_dot(l, 380, 28, LV_TEXT_ALIGN_LEFT);
    ui_label_new(host, LV_SYMBOL_RIGHT, ui_icon(24), C_CHEVRON, 440, 16);
    add_separator(host, ROW_H - 1);
    return y + ROW_H;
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

    y = add_section(s, y, TR(STR_PAGE_TI_SEC_ACTIONS));
    y = add_action_row(s, y, TR(STR_PAGE_TI_ADD_TO_PLAYLIST));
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

    y = add_section(s, y, TR(STR_PAGE_TI_SEC_BASIC));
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

    y = add_section(s, y, TR(STR_PAGE_TI_SEC_AUDIO));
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

    y = add_section(s, y, TR(STR_PAGE_TI_SEC_FILE));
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

static void scrim_cb(lv_event_t *e) {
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
    if (sheet_h < SHEET_HEADER + ROW_H) sheet_h = SHEET_HEADER + ROW_H;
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
    lv_anim_set_duration(&a, 220);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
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
    lv_anim_set_duration(&a, 180);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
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

    s->overlay = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_clickable(s->overlay, true);
    lv_obj_set_style_bg_opa(s->overlay, LV_OPA_TRANSP, 0);
    ui_mark_interactive(s->overlay);

    s->scrim = ui_obj_new(s->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(s->scrim, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(s->scrim, 190, 0);
    lv_obj_set_clickable(s->scrim, true);
    lv_obj_add_event_cb(s->scrim, scrim_cb, LV_EVENT_CLICKED, s);

    s->sheet = ui_obj_new(s->overlay, 0, UI_CONTENT_H, UI_SCREEN_W, SHEET_H);
    lv_obj_set_style_bg_color(s->sheet, C_ELEV, 0);
    lv_obj_set_style_bg_opa(s->sheet, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s->sheet, 18, 0);
    lv_obj_set_style_clip_corner(s->sheet, true, 0);
    lv_obj_set_style_border_width(s->sheet, 1, 0);
    lv_obj_set_style_border_color(s->sheet, C_LINE, 0);
    lv_obj_set_style_border_opa(s->sheet, LV_OPA_COVER, 0);
    lv_obj_set_clickable(s->sheet, true);

    lv_obj_t *handle = ui_obj_new(s->sheet, 222, 10, 36, 4);
    lv_obj_set_style_bg_color(handle, C_TRACK, 0);
    lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(handle, LV_RADIUS_CIRCLE, 0);

    lv_obj_t *title = ui_label_new(s->sheet, TR(STR_PAGE_TI_HEADER), fonts->text_lg, C_STRONG, 24, 26);
    (void)title;

    lv_obj_t *close = ui_obj_new(s->sheet, 420, 18, UI_HIT, UI_HIT);
    lv_obj_set_clickable(close, true);
    ui_mark_interactive(close);
    lv_obj_set_style_radius(close, LV_RADIUS_CIRCLE, 0);
    ui_style_pressed(close, C_HOVER);
    lv_obj_add_event_cb(close, scrim_cb, LV_EVENT_CLICKED, s);
    lv_obj_t *x = ui_label_new(close, LV_SYMBOL_CLOSE, fonts->icon_lg, C_MUTED, 0, 0);
    lv_obj_center(x);

    lv_obj_t *divider = ui_obj_new(s->sheet, 0, SHEET_HEADER - 1, UI_SCREEN_W, 1);
    lv_obj_set_style_bg_color(divider, C_LINE, 0);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);

    s->body = ui_obj_new(s->sheet, 0, SHEET_HEADER, UI_SCREEN_W,
                         SHEET_H - SHEET_HEADER);
    lv_obj_set_style_bg_opa(s->body, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollable(s->body, true);
    lv_obj_set_scroll_dir(s->body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s->body, LV_SCROLLBAR_MODE_OFF);
    /* Keep the sheet's native momentum/elastic feel.  Only chaining to the
     * page behind is disabled; the GPU panel follows the same scroll. */
    lv_obj_add_flag(s->body, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_add_flag(s->body, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_clear_flag(s->body, LV_OBJ_FLAG_SCROLL_CHAIN);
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
