/* browser_sheets.c - the m3u long-press drawer and directory action sheets.
 *
 * Split out of browser.c (ADR-0092 D4-2).  These are modal LVGL sheets that
 * float above the browser page: rename/delete for an m3u playlist, and the
 * folder statistics / play / ignore / delete drawer.  They own their own
 * scrim, GPU surface handoff and confirmation rows; browser.c keeps the page
 * stack and the row pool.
 */
#define _GNU_SOURCE
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/pathcfg.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/ui/gpu_scene.h"
#include "frontends/lvgl/ui/gpu_browser.h"
#include "frontends/lvgl/ui/gpu_panel.h"
#include "frontends/lvgl/ui/cover_thumbs.h"
#include "frontends/lvgl/ui/overlay_tex.h"
#include "frontends/lvgl/ui/ui_input.h"
#include "frontends/lvgl/app/display_lvgl.h"
#include "musicos_platform/present.h"

#include <ctype.h>
#include <dirent.h>
#include <ftw.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

static void m3u_name_clean(const char *in, char *out, size_t cap) {
    snprintf(out, cap, "%s", in ? in : "");
    size_t n = strlen(out);
    if (n >= 4 && !strcasecmp(out + n - 4, ".m3u")) out[n - 4] = 0;
    ui_trim(out);
}

static int m3u_name_valid(const char *name) {
    if (!name || !name[0]) return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        if (*p < 0x20 || *p > 0x7e) return 0;
        if (*p == '/' || *p == '\\') return 0;
    }
    return 1;
}

static void m3u_rebuild(BrowserUI *b) {
    if (!b || b->page.type != BP_M3U) return;
    build_page(b);
    refresh_list(b);
}

static void m3u_gpu_close(BrowserUI *b) {
    if (!b || !b->drawer_gpu) return;
    gpu_panel_close();
    display_set_gpu_render(0);
    gpu_scene_release(GPU_SCENE_PANEL);
    display_force_redraw();
    b->drawer_gpu = 0;
}

static void m3u_gpu_open(BrowserUI *b) {
    if (!b || !b->drawer_scrim || b->drawer_gpu || !b->gpu) return;
    if (gpu_scene_claim(GPU_SCENE_PANEL) != 0) return;
    if (gpu_panel_open_sheet(b->drawer_scrim, NULL, b->fonts, 0) != 0) {
        gpu_scene_release(GPU_SCENE_PANEL);
        return;
    }
    display_set_gpu_render(1);
    b->drawer_gpu = 1;
}

void m3u_menu_close(BrowserUI *b) {
    if (!b) return;
    m3u_gpu_close(b);
    if (b->textpad) ui_textpad_close(b->textpad);
    if (b->drawer) {
        lv_obj_delete(b->drawer);
        b->drawer = NULL;
    }
    if (b->drawer_scrim) {
        lv_obj_delete(b->drawer_scrim);
        b->drawer_scrim = NULL;
    }
    b->drawer_open = 0;
    ui_list_invalidate(&b->list);
    refresh_list(b);
    display_force_redraw();
}

static void m3u_scrim_cb(lv_event_t *e) {
    m3u_menu_close((BrowserUI *)lv_event_get_user_data(e));
}

static void m3u_delete_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b || !b->drawer_path[0]) return;
    char path[512];
    snprintf(path, sizeof(path), "%s", b->drawer_path);
    if (unlink(path) != 0) {
        char msg[160];
        snprintf(msg, sizeof(msg), TR(STR_BR_ERR_DELETE_FMT), strerror(errno));
        browser_toast(b, msg);
        return;
    }
    ui_lib_playlist_forget(path);
    char msg[160];
    snprintf(msg, sizeof(msg), TR(STR_BR_M3U_DELETED_FMT), b->drawer_name);
    m3u_menu_close(b);
    m3u_rebuild(b);
    browser_toast(b, msg);
}

static int m3u_rename_validate(void *ctx, const char *text, char *err,
                               size_t errn) {
    (void)ctx;
    char name[128];
    m3u_name_clean(text, name, sizeof(name));
    if (!m3u_name_valid(name)) {
        snprintf(err, errn, "%s", TR(STR_BR_M3U_ERR_ASCII));
        return 1;
    }
    return 0;
}

static int m3u_rename_confirm(void *ctx, const char *text, char *err,
                              size_t errn) {
    BrowserUI *b = (BrowserUI *)ctx;
    if (!b || !b->drawer_path[0]) return -1;
    char name[128], dir[512], new_path[512];
    m3u_name_clean(text, name, sizeof(name));
    if (!m3u_name_valid(name)) {
        snprintf(err, errn, "%s", TR(STR_BR_M3U_ERR_ASCII));
        return -1;
    }
    ui_path_dirname(b->drawer_path, dir, sizeof(dir));
    int n = snprintf(new_path, sizeof(new_path), "%s/%s.m3u", dir, name);
    if (n < 0 || (size_t)n >= sizeof(new_path)) {
        snprintf(err, errn, "%s", TR(STR_BR_M3U_ERR_PATH_LONG));
        return -1;
    }
    if (strcmp(new_path, b->drawer_path) != 0 && access(new_path, F_OK) == 0) {
        snprintf(err, errn, "%s", TR(STR_BR_M3U_ERR_EXISTS));
        return -1;
    }
    int moved = strcmp(new_path, b->drawer_path) != 0;
    if (rename(b->drawer_path, new_path) != 0) {
        snprintf(err, errn, TR(STR_BR_M3U_ERR_RENAME_FMT), strerror(errno));
        return -1;
    }
    /* Insert the new path first; if parsing fails the old row still exists
     * until the next scan instead of losing the playlist entirely. */
    ui_lib_playlist_refresh(new_path);
    if (moved) ui_lib_playlist_forget(b->drawer_path);
    char msg[160];
    snprintf(msg, sizeof(msg), TR(STR_BR_M3U_RENAMED_FMT), name);
    snprintf(b->drawer_name, sizeof(b->drawer_name), "%s", name);
    snprintf(b->drawer_path, sizeof(b->drawer_path), "%s", new_path);
    m3u_menu_close(b);
    m3u_rebuild(b);
    browser_toast(b, msg);
    return 0;
}

static void m3u_rename_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b || !b->textpad) return;
    m3u_gpu_close(b);
    UiTextPadConfig cfg = {
        .title = TR(STR_BR_M3U_RENAME_TITLE),
        .placeholder = TR(STR_BR_M3U_ASCII_HINT),
        .initial = b->drawer_name,
        .max_len = 48,
        .validate = m3u_rename_validate,
        .on_confirm = m3u_rename_confirm,
        .ctx = b,
    };
    ui_textpad_open(b->textpad, &cfg);
}

void m3u_menu_open(BrowserUI *b, const char *path, const char *name) {
    if (!b || !path || !path[0]) return;
    m3u_menu_close(b);
    b->drawer_open = 1;
    browser_gpu_stop(b);
    snprintf(b->drawer_path, sizeof(b->drawer_path), "%s", path);
    snprintf(b->drawer_name, sizeof(b->drawer_name), "%s", name ? name : "");

    b->drawer_scrim = ui_obj_new(b->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(b->drawer_scrim, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(b->drawer_scrim, LV_OPA_70, 0);
    lv_obj_add_flag(b->drawer_scrim, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(b->drawer_scrim);
    lv_obj_add_event_cb(b->drawer_scrim, m3u_scrim_cb, LV_EVENT_CLICKED, b);

    b->drawer = ui_obj_new(b->overlay, 24, UI_FROM_BOTTOM(196), 432, 196);
    lv_obj_add_flag(b->drawer, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(b->drawer, C_ELEV, 0);
    lv_obj_set_style_bg_opa(b->drawer, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b->drawer, 16, 0);
    lv_obj_set_style_border_width(b->drawer, 1, 0);
    lv_obj_set_style_border_color(b->drawer, C_LINE, 0);
    lv_obj_set_style_border_opa(b->drawer, LV_OPA_COVER, 0);

    ui_label_new(b->drawer, TR(STR_BR_PLAYLISTS), b->fonts->text_sm, C_DIM, 20, 16);
    lv_obj_t *n = ui_label_new(b->drawer, b->drawer_name, b->fonts->text_lg,
                               C_STRONG, 20, 42);
    ui_label_dot(n, 392, 34, LV_TEXT_ALIGN_LEFT);
    ui_button(b->drawer, 20, 112, 190, 56, TR(STR_BR_RENAME),
              b->fonts->text_base, UI_BTN_OUTLINE, m3u_rename_cb, b);
    ui_button(b->drawer, 222, 112, 190, 56, TR(STR_DELETE),
              b->fonts->text_base, UI_BTN_DANGER, m3u_delete_cb, b);

    lv_obj_move_foreground(b->drawer_scrim);
    lv_obj_move_foreground(b->drawer);
    m3u_gpu_open(b);
}

/* ---- folder action / statistics sheet ------------------------------- */

static void folder_gpu_close(BrowserUI *b) {
    if (!b || !b->folder_gpu) return;
    gpu_panel_close();
    display_set_gpu_render(0);
    gpu_scene_release(GPU_SCENE_PANEL);
    display_force_redraw();
    b->folder_gpu = 0;
}

static void folder_gpu_open(BrowserUI *b) {
    if (!b || !b->folder_sheet || !b->folder_body || b->folder_gpu) return;
    if (!b->gpu) return;
    if (gpu_scene_claim(GPU_SCENE_PANEL) != 0) return;
    if (gpu_panel_open_sheet(b->folder_scrim, b->folder_body, b->fonts, 1) != 0) {
        gpu_scene_release(GPU_SCENE_PANEL);
        return;
    }
    display_set_gpu_render(1);
    b->folder_gpu = 1;
}

static void folder_picker_close(BrowserUI *b) {
    if (!b || !b->folder_picker) return;
    lv_obj_delete(b->folder_picker);
    b->folder_picker = NULL;
}

static void folder_confirm_close(BrowserUI *b) {
    if (!b || !b->folder_confirm) return;
    lv_obj_delete(b->folder_confirm);
    b->folder_confirm = NULL;
}

void folder_sheet_close(BrowserUI *b) {
    if (!b) return;
    b->folder_open = 0;
    folder_gpu_close(b);
    folder_picker_close(b);
    folder_confirm_close(b);
    if (b->folder_sheet) {
        lv_obj_delete(b->folder_sheet);
        b->folder_sheet = NULL;
    }
    if (b->folder_scrim) {
        lv_obj_delete(b->folder_scrim);
        b->folder_scrim = NULL;
    }
    b->folder_path[0] = 0;
    b->folder_name[0] = 0;
    b->folder_item = -1;
    b->folder_tracks = 0;
    b->folder_ignored = 0;
    b->folder_own_ignored = 0;
    if (b->visible) {
        ui_list_invalidate(&b->list);
        refresh_list(b);
        display_force_redraw();
    }
}

typedef struct {
    int tracks;
    long long bytes;
    int duration;
    int ignored;
    int own_ignored;
    char formats[160];
} FolderInfo;

static int folder_path_under(const char *path, const char *dir) {
    if (!path || !dir || !dir[0]) return 0;
    size_t n = strlen(dir);
    return !strncmp(path, dir, n) && (path[n] == 0 || path[n] == '/');
}

static void folder_info_load(const char *path, FolderInfo *fi) {
    memset(fi, 0, sizeof(*fi));
    fi->ignored = ui_lib_dir_ignored(path);
    fi->own_ignored = ui_dirconfig_own_ignore(path);

    struct { char name[24]; int count; } fmt[8];
    int nf = 0;
    int n = ui_lib_count();
    for (int i = 0; i < n; i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (!t || !folder_path_under(t->path, path)) continue;
        fi->tracks++;
        fi->bytes += t->file_size;
        fi->duration += (int)(t->duration_ms / 1000);
        const char *codec = t->codec[0] ? t->codec : "AUDIO";
        int found = -1;
        for (int k = 0; k < nf; k++)
            if (!strcasecmp(fmt[k].name, codec)) { found = k; break; }
        if (found >= 0) fmt[found].count++;
        else if (nf < 8) {
            snprintf(fmt[nf].name, sizeof(fmt[nf].name), "%s", codec);
            fmt[nf].count = 1;
            nf++;
        }
    }
    for (int i = 0; i < nf; i++)
        for (int j = i + 1; j < nf; j++)
            if (fmt[j].count > fmt[i].count) {
                typeof(fmt[0]) tmp = fmt[i];
                fmt[i] = fmt[j];
                fmt[j] = tmp;
            }
    size_t used = 0;
    for (int i = 0; i < nf && i < 3 && used + 1 < sizeof(fi->formats); i++) {
        int w = snprintf(fi->formats + used, sizeof(fi->formats) - used,
                         "%s%s %d", i ? " · " : "", fmt[i].name, fmt[i].count);
        if (w < 0) break;
        used += (size_t)w;
    }
    if (!fi->formats[0]) snprintf(fi->formats, sizeof(fi->formats), "—");
}

static int folder_collect(const char *path, int *out, int max) {
    int n = ui_lib_count(), k = 0;
    for (int i = 0; i < n && k < max; i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (t && folder_path_under(t->path, path)) out[k++] = i;
    }
    return k;
}

static void folder_fmt_duration(int seconds, char *out, size_t cap) {
    if (seconds <= 0) { snprintf(out, cap, "—"); return; }
    if (seconds >= 3600)
        snprintf(out, cap, "%d:%02d:%02d", seconds / 3600,
                 (seconds % 3600) / 60, seconds % 60);
    else
        snprintf(out, cap, "%d:%02d", seconds / 60, seconds % 60);
}

static int folder_add_section(BrowserUI *b, lv_obj_t *body, int y,
                              const char *text) {
    lv_obj_t *l = ui_label_new(body, text, b->fonts->text_sm, C_DIM, 24, y + 10);
    lv_obj_set_width(l, 432);
    return y + 40;
}

static void folder_add_sep(lv_obj_t *parent, int y) {
    lv_obj_t *line = ui_obj_new(parent, 24, y, 432, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
}

static int folder_add_action(BrowserUI *b, lv_obj_t *body, int y,
                             const char *label, int danger,
                             lv_event_cb_t cb) {
    lv_obj_t *row = ui_obj_new(body, 0, y, UI_SCREEN_W, 56);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(row);
    ui_style_pressed(row, C_HOVER);
    lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, b);
    lv_obj_t *l = ui_label_new(row, label, b->fonts->text_base,
                               danger ? C_WARN : C_TEXT, 24, 14);
    ui_label_dot(l, 360, 28, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *chev = ui_label_new(row, LV_SYMBOL_RIGHT, ui_icon(24),
                                  danger ? C_WARN : C_CHEVRON, 440, 16);
    (void)chev;
    folder_add_sep(body, y + 55);
    return y + 56;
}

static int folder_add_stat(BrowserUI *b, lv_obj_t *body, int y,
                           const char *label, const char *value) {
    lv_obj_t *l = ui_label_new(body, label, b->fonts->text_base, C_DIM, 24, y + 14);
    ui_label_dot(l, 100, 28, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *v = ui_label_new(body, value, b->fonts->text_base, C_TEXT, 132, y + 14);
    ui_label_dot(v, 324, 28, LV_TEXT_ALIGN_LEFT);
    folder_add_sep(body, y + 55);
    return y + 56;
}

static int folder_m3u_append(const char *playlist, const char *track) {
    if (!playlist || !playlist[0] || !track || !track[0]) return -1;
    FILE *f = fopen(playlist, "a+e");
    if (!f) return -1;
    int need_nl = 0;
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz > 0 && fseek(f, sz - 1, SEEK_SET) == 0) {
            int c = fgetc(f);
            if (c != '\n' && c != '\r') need_nl = 1;
        }
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    if (need_nl) fputc('\n', f);
    int ok = fprintf(f, "%s\n", track) > 0;
    if (fflush(f) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}

static void folder_play_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b || !b->folder_path[0]) return;
    int n = folder_collect(b->folder_path, b->queue_buf, UI_LIB_MAX_TRACKS);
    if (n <= 0) {
        browser_toast(b, TR(STR_BR_FOLDER_NO_PLAYABLE));
        return;
    }
    UiQueueOrigin origin = current_origin(b, b->folder_item);
    if (browser_lib_stale(b)) return;
    if (!b->hooks.set_queue ||
        b->hooks.set_queue(b->hooks.ctx, b->queue_buf, n, 0,
                           b->folder_name, &origin) <= 0) {
        browser_toast(b, TR(STR_BR_FOLDER_CANNOT_PLAY));
        return;
    }
    folder_sheet_close(b);
    browser_ui_close(b);
}

static void folder_picker_scrim_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    folder_picker_close(b);
    if (b && b->folder_open && !b->folder_confirm) folder_gpu_open(b);
}

static void folder_picker_cancel_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    folder_picker_close(b);
    if (b && b->folder_open && !b->folder_confirm) folder_gpu_open(b);
}

static void folder_picker_row_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    if (idx < 0 || idx >= b->folder_playlist_count) return;
    int added = 0;
    int n = ui_lib_count();
    for (int i = 0; i < n; i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (!t || !folder_path_under(t->path, b->folder_path)) continue;
        if (folder_m3u_append(b->folder_playlist_paths[idx], t->path) == 0)
            added++;
    }
    if (added <= 0) {
        browser_toast(b, TR(STR_BR_FOLDER_NO_ADDABLE));
        return;
    }
    ui_lib_playlist_refresh(b->folder_playlist_paths[idx]);
    char msg[192];
    snprintf(msg, sizeof(msg), TR(STR_BR_FOLDER_ADDED_FMT), added,
             b->folder_playlist_names[idx]);
    folder_picker_close(b);
    folder_sheet_close(b);
    browser_toast(b, msg);
}

static void folder_card_cb(lv_event_t *e) {
    lv_event_stop_bubbling(e);
}

static void folder_playlist_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b || !b->folder_path[0]) return;
    folder_gpu_close(b);
    folder_picker_close(b);
    b->folder_playlist_count = 0;
    int total = ui_lib_playlist_count();
    for (int i = 0; i < total && b->folder_playlist_count < 32; i++) {
        MfPlaylistInfo p;
        if (!ui_lib_playlist_at(i, &p)) continue;
        int k = b->folder_playlist_count++;
        snprintf(b->folder_playlist_paths[k], sizeof(b->folder_playlist_paths[k]),
                 "%s", p.path);
        snprintf(b->folder_playlist_names[k], sizeof(b->folder_playlist_names[k]),
                 "%s", p.name);
    }

    lv_obj_t *ov = ui_obj_new(b->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(ov);
    lv_obj_add_event_cb(ov, folder_picker_scrim_cb, LV_EVENT_CLICKED, b);

    lv_obj_t *card = ui_obj_new(ov, 24, UI_FROM_BOTTOM(420), 432, 420);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(card);
    lv_obj_add_event_cb(card, folder_card_cb, LV_EVENT_CLICKED, b);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    ui_label_new(card, TR(STR_BR_ADD_TO_PLAYLIST), b->fonts->text_lg, C_STRONG, 20, 18);

    lv_obj_t *list = ui_obj_new(card, 0, 58, 432, 278);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    if (b->folder_playlist_count == 0) {
        lv_obj_t *empty = ui_label_new(list, TR(STR_BR_NO_AVAILABLE_M3U),
                                       b->fonts->text_base, C_DIM, 0, 90);
        lv_obj_set_width(empty, 432);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
    } else {
        for (int i = 0; i < b->folder_playlist_count; i++) {
            lv_obj_t *row = ui_obj_new(list, 20, i * 64, 392, 64);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            ui_mark_interactive(row);
            ui_style_pressed(row, C_HOVER);
            lv_obj_set_user_data(row, (void *)(intptr_t)i);
            lv_obj_add_event_cb(row, folder_picker_row_cb, LV_EVENT_CLICKED, b);
            lv_obj_t *name = ui_label_new(row, b->folder_playlist_names[i],
                                          b->fonts->text_base, C_TEXT, 12, 9);
            ui_label_dot(name, 330, 26, LV_TEXT_ALIGN_LEFT);
            lv_obj_t *sub = ui_label_new(row,
                music_path_is_sd(b->folder_playlist_paths[i])
                    ? TR(STR_BR_M3U_SD) : TR(STR_BR_M3U_INTERNAL),
                b->fonts->text_xs, C_DIM, 12, 36);
            (void)sub;
            ui_label_new(row, LV_SYMBOL_RIGHT, ui_icon(24), C_CHEVRON, 360, 20);
            if (i + 1 < b->folder_playlist_count) {
                lv_obj_t *line = ui_obj_new(row, 12, 63, 368, 1);
                lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
                lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
            }
        }
    }
    ui_button(card, 20, 352, 392, 48, TR(STR_CANCEL), b->fonts->text_base,
              UI_BTN_OUTLINE, folder_picker_cancel_cb, b);
    b->folder_picker = ov;
    lv_obj_move_foreground(ov);
}

static void folder_ignore_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b || !b->folder_path[0]) return;
    int on = b->folder_own_ignored ? 0 : 1;
    char name[128];
    snprintf(name, sizeof(name), "%s", b->folder_name);
    if (ui_lib_set_dir_ignored(b->folder_path, on) != 0) {
        browser_toast(b, TR(STR_BR_FOLDER_IGNORE_ERR));
        return;
    }
    int still = ui_lib_dir_ignored(b->folder_path);
    folder_sheet_close(b);
    build_page(b);
    refresh_list(b);
    char msg[192];
    if (on)
        snprintf(msg, sizeof(msg), TR(STR_BR_FOLDER_IGNORED_FMT), name);
    else if (still)
        snprintf(msg, sizeof(msg), "%s", TR(STR_BR_FOLDER_UNIGNORED_PARENT));
    else
        snprintf(msg, sizeof(msg), TR(STR_BR_FOLDER_RESTORED_FMT), name);
    browser_toast(b, msg);
}

/* Resolve `path` and require it to be a real folder strictly inside a music
 * root; on success `out` holds the canonical path.  The browser lists
 * directories with stat() (symlinks followed), so the old string-prefix test
 * accepted "/music/link/x" while the real target was "/data/x" - and nftw's
 * FTW_PHYS only refuses links met during the walk, not the ancestors of the
 * start path.  Deleting the canonical path closes both holes. */
static int folder_delete_target(const char *path, char *out, size_t cap) {
    if (!path || !path[0] || !strcmp(path, "/")) return 0;
    const char *roots[2] = { music_root(), music_sd_root() };
    for (int i = 0; i < 2; i++) {
        const char *root = roots[i];
        if (!root || !root[0]) continue;
        if (fsutil_path_within(path, root, out, cap)) return 1;
    }
    return 0;
}

static int folder_remove_cb(const char *path, const struct stat *st,
                            int flag, struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw;
    if (remove(path) != 0) {
        LOG_I("browser", "delete %s: %s\n", path, strerror(errno));
        return 1;
    }
    return 0;
}

static void folder_confirm_delete_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b || !b->folder_path[0]) return;
    char path[PATH_MAX], name[128];
    snprintf(name, sizeof(name), "%s", b->folder_name);
    if (!folder_delete_target(b->folder_path, path, sizeof(path))) {
        browser_toast(b, TR(STR_BR_FOLDER_CANNOT_DELETE));
        return;
    }
    if (nftw(path, folder_remove_cb, 16, FTW_DEPTH | FTW_PHYS) != 0) {
        char msg[192];
        snprintf(msg, sizeof(msg), TR(STR_BR_ERR_DELETE_FMT), strerror(errno));
        browser_toast(b, msg);
        return;
    }
    folder_sheet_close(b);
    build_page(b);
    refresh_list(b);
    ui_lib_rescan();
    char msg[192];
    snprintf(msg, sizeof(msg), TR(STR_BR_FOLDER_DELETED_FMT), name);
    browser_toast(b, msg);
}

static void folder_confirm_scrim_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    folder_confirm_close(b);
    if (b && b->folder_open && !b->folder_picker) folder_gpu_open(b);
}

static void folder_delete_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b || !b->folder_path[0]) return;
    folder_gpu_close(b);
    folder_confirm_close(b);

    lv_obj_t *ov = ui_obj_new(b->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(ov);
    lv_obj_add_event_cb(ov, folder_confirm_scrim_cb, LV_EVENT_CLICKED, b);

    const int cw = 400, ch = 340;
    lv_obj_t *card = ui_obj_new(ov, (UI_SCREEN_W - cw) / 2,
                                UI_CENTER_Y(ch), cw, ch);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(card);
    lv_obj_add_event_cb(card, folder_card_cb, LV_EVENT_CLICKED, b);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 8, 0);

    ui_label_new(card, TR(STR_BR_FOLDER_DEL_TITLE), b->fonts->text_lg, C_STRONG, 24, 18);
    char body[640];
    if (b->folder_tracks > 0)
        snprintf(body, sizeof(body),
                 TR(STR_BR_FOLDER_DEL_BODY_TRACKS_FMT),
                 b->folder_name, b->folder_tracks);
    else
        snprintf(body, sizeof(body), TR(STR_BR_FOLDER_DEL_BODY_FMT),
                 b->folder_name);
    lv_obj_t *body_label = ui_label_new(card, body, b->fonts->text_base,
                                        C_TEXT, 24, 64);
    lv_obj_set_width(body_label, cw - 48);
    lv_label_set_long_mode(body_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(body_label, 6, 0);

    ui_button(card, 24, ch - 88, 164, 56, TR(STR_CANCEL), b->fonts->text_base,
              UI_BTN_OUTLINE, folder_confirm_scrim_cb, b);
    ui_button(card, 212, ch - 88, 164, 56, TR(STR_DELETE), b->fonts->text_base,
              UI_BTN_DANGER, folder_confirm_delete_cb, b);
    b->folder_confirm = ov;
    lv_obj_move_foreground(ov);
}

static void folder_sheet_scrim_cb(lv_event_t *e) {
    folder_sheet_close((BrowserUI *)lv_event_get_user_data(e));
}

static void folder_sheet_close_cb(lv_event_t *e) {
    folder_sheet_close((BrowserUI *)lv_event_get_user_data(e));
}

void folder_sheet_open(BrowserUI *b, const char *path,
                       const char *name, int item) {
    if (!b || !path || !path[0]) return;
    folder_sheet_close(b);
    FolderInfo fi;
    folder_info_load(path, &fi);
    b->folder_open = 1;
    browser_gpu_stop(b);
    snprintf(b->folder_path, sizeof(b->folder_path), "%s", path);
    snprintf(b->folder_name, sizeof(b->folder_name), "%s", name ? name : "");
    b->folder_item = item;
    b->folder_tracks = fi.tracks;
    b->folder_ignored = fi.ignored;
    b->folder_own_ignored = fi.own_ignored;

    b->folder_scrim = ui_obj_new(b->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(b->folder_scrim, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(b->folder_scrim, LV_OPA_70, 0);
    lv_obj_add_flag(b->folder_scrim, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(b->folder_scrim);
    lv_obj_add_event_cb(b->folder_scrim, folder_sheet_scrim_cb, LV_EVENT_CLICKED, b);

    /* Full sheet height: the original 56 px rows and the whole statistics
     * block fit without scrolling.  This also keeps the GPU row snapshots
     * and the LVGL hit boxes at identical coordinates. */
    const int sh = 620;
    lv_obj_t *card = ui_obj_new(b->folder_scrim, 0, UI_CONTENT_H - sh,
                                UI_SCREEN_W, sh);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(card);
    lv_obj_add_event_cb(card, folder_card_cb, LV_EVENT_CLICKED, b);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_clip_corner(card, true, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    b->folder_sheet = card;

    lv_obj_t *handle = ui_obj_new(card, 222, 10, 36, 4);
    lv_obj_set_style_bg_color(handle, C_TRACK, 0);
    lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(handle, LV_RADIUS_CIRCLE, 0);
    ui_label_new(card, TR(STR_BR_FOLDER_INFO_TITLE), b->fonts->text_lg, C_STRONG, 24, 26);
    lv_obj_t *path_label = ui_label_new(card, path, b->fonts->text_xs,
                                        C_DIM, 24, 58);
    ui_label_dot(path_label, 400, 20, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *close = ui_obj_new(card, 420, 18, UI_HIT, UI_HIT);
    lv_obj_add_flag(close, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(close);
    lv_obj_set_style_radius(close, LV_RADIUS_CIRCLE, 0);
    ui_style_pressed(close, C_HOVER);
    lv_obj_add_event_cb(close, folder_sheet_close_cb, LV_EVENT_CLICKED, b);
    lv_obj_t *x = ui_label_new(close, LV_SYMBOL_CLOSE, b->fonts->icon_lg,
                               C_MUTED, 0, 0);
    lv_obj_center(x);
    lv_obj_t *divider = ui_obj_new(card, 0, 83, UI_SCREEN_W, 1);
    lv_obj_set_style_bg_color(divider, C_LINE, 0);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);

    lv_obj_t *body = ui_obj_new(card, 0, 84, UI_SCREEN_W, sh - 84);
    lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollable(body, true);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLL_CHAIN);
    b->folder_body = body;

    int y = 0;
    y = folder_add_section(b, body, y, TR(STR_BR_SECTION_ACTIONS));
    if (fi.tracks > 0) {
        y = folder_add_action(b, body, y, TR(STR_BR_ACTION_PLAY_ALL), 0, folder_play_cb);
        y = folder_add_action(b, body, y, TR(STR_BR_ADD_TO_PLAYLIST), 0,
                              folder_playlist_cb);
    }
    if (fi.own_ignored || !fi.ignored)
        y = folder_add_action(b, body, y,
                              fi.ignored ? TR(STR_BR_ACTION_RESTORE_LIB)
                                         : TR(STR_BR_ACTION_IGNORE_LIB),
                              0, folder_ignore_cb);
    y = folder_add_action(b, body, y, TR(STR_BR_ACTION_DELETE_FOLDER), 1,
                          folder_delete_cb);

    y = folder_add_section(b, body, y, TR(STR_BR_SECTION_STATS));
    char val[64], dur[32], size[32];
    snprintf(val, sizeof(val), TR(STR_BR_COUNT_TRACKS), fi.tracks);
    y = folder_add_stat(b, body, y, TR(STR_BR_STAT_TRACKS), val);
    if (fi.bytes > 0) ui_human_size(fi.bytes, size, sizeof(size));
    else snprintf(size, sizeof(size), "—");
    y = folder_add_stat(b, body, y, TR(STR_BR_STAT_SIZE), size);
    folder_fmt_duration(fi.duration, dur, sizeof(dur));
    y = folder_add_stat(b, body, y, TR(STR_BR_STAT_DURATION), dur);
    y = folder_add_stat(b, body, y, TR(STR_BR_STAT_FORMATS), fi.formats);
    const char *status = fi.ignored
                             ? (fi.own_ignored ? TR(STR_BR_STATUS_IGNORED)
                                               : TR(STR_BR_STATUS_IGNORED_INHERITED))
                             : TR(STR_BR_STATUS_NORMAL);
    y = folder_add_stat(b, body, y, TR(STR_BR_STAT_STATUS), status);
    ui_obj_new(body, 0, y, UI_SCREEN_W, 16);

    lv_obj_move_foreground(b->folder_scrim);
    lv_obj_move_foreground(card);
    folder_gpu_open(b);
}

