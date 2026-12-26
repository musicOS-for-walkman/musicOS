/* browser.c - m3u / media-library / file browsers in the settings visual style.
 *
 * All three modes are full-content overlays under the player's `content`
 * layer.  The global status bar therefore stays visible and interactive, and
 * the page stack behaves like SettingsUI (back on sub-pages, close at root).
 *
 * Large pages (908 tracks, 268 artists, file directories) are virtualised:
 * page builders only fill BrowserItem data, and a fixed 14-row pool is
 * rebound on scroll.  This keeps opening a library page below one second
 * instead of creating thousands of LVGL objects.
 */
#define _GNU_SOURCE
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_list.h"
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

#include <ftw.h>
#include "frontends/lvgl/app/display_lvgl.h"
#include "musicos_platform/present.h"

#include <ctype.h>
#include <dirent.h>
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



void browser_toast(BrowserUI *b, const char *text) {
    if (b && b->hooks.on_toast) b->hooks.on_toast(b->hooks.ctx, text);
}

void ui_trim(char *s) {
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
}

const char *ui_base_name(const char *path) {
    const char *p = strrchr(path, '/');
    return p ? p + 1 : path;
}

void ui_path_dirname(const char *path, char *out, size_t cap) {
    const char *p = strrchr(path, '/');
    if (!p) {
        snprintf(out, cap, ".");
        return;
    }
    size_t n = (size_t)(p - path);
    if (n == 0) n = 1;
    if (n >= cap) n = cap - 1;
    memcpy(out, path, n);
    out[n] = 0;
}

int ui_has_suffix(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && !strcasecmp(s + n - m, suffix);
}

/* One list for the whole player: ui_media_is_audio_path() decides, so the file
 * view can never offer a file the library cannot index (LIB-01). */
int ui_is_audio(const char *name) {
    return ui_media_is_audio_path(name);
}

void ui_human_size(long long bytes, char *out, size_t cap) {
    if (bytes >= 1024LL * 1024) snprintf(out, cap, "%.1f MB", bytes / 1048576.0);
    else if (bytes >= 1024) snprintf(out, cap, "%.0f KB", bytes / 1024.0);
    else snprintf(out, cap, "%lld B", bytes);
}

void set_section(BrowserUI *b, const char *text) {
    snprintf(b->section_text, sizeof(b->section_text), "%s", text ? text : "");
}

void set_empty(BrowserUI *b, const char *text) {
    snprintf(b->empty_text, sizeof(b->empty_text), "%s", text ? text : "");
}

void item_add(BrowserUI *b, int type, int index,
                     const char *path, const char *arg,
                     const char *icon, const char *title, const char *sub,
                     const char *value, int chevron) {
    if (b->item_count >= B_MAX_ITEMS) return;
    BrowserItem *it = &b->items[b->item_count++];
    memset(it, 0, sizeof(*it));
    it->type = type;
    it->index = index;
    it->chevron = chevron;
    if (path) snprintf(it->path, sizeof(it->path), "%s", path);
    if (arg) snprintf(it->arg, sizeof(it->arg), "%s", arg);
    if (icon) snprintf(it->icon, sizeof(it->icon), "%s", icon);
    if (title) snprintf(it->title, sizeof(it->title), "%s", title);
    if (sub) snprintf(it->sub, sizeof(it->sub), "%s", sub);
    if (value) snprintf(it->value, sizeof(it->value), "%s", value);
}

/* ------------------------------------------------------------------ */
/* m3u                                                                 */
/* ------------------------------------------------------------------ */


/* ------------------------------------------------------------------ */
/* library                                                             */
/* ------------------------------------------------------------------ */



/* ------------------------------------------------------------------ */
/* shell / pool                                                        */
/* ------------------------------------------------------------------ */

static void row_cb(lv_event_t *e);
static void row_long_cb(lv_event_t *e);
static void back_cb(lv_event_t *e);

static void make_shell(BrowserUI *b, lv_obj_t *parent) {
    UiShellParams p = {
        .title = "",
        .title_font = b->fonts->text_lg,
        .sub_font = b->fonts->text_sm,
        .icon_font = b->fonts->icon_xl,
        .back_cb = back_cb,
        .user = b,
    };
    UiShell sh;
    ui_shell_create(&sh, parent, &p);
    b->overlay = sh.overlay;
    b->header = sh.header;
    b->back_btn = sh.back_btn;
    b->title = sh.title;
    b->subtitle = sh.subtitle;
    b->host = sh.host;

    UiListParams lp = {
        .row_h = B_ROW_H,
        .list_top = B_LIST_TOP,
        .pool_size = B_POOL,
        .fonts = b->fonts,
        .row_cb = row_cb,
        .row_long_cb = row_long_cb,
        .row_ctx = b,
        .build_row = browser_build_row,
        .bind_row = browser_bind_row,
    };
    ui_list_create(&b->list, b->host, &lp);

    ui_set_hidden(b->overlay, 1);
}

void browser_build_row(UiList *l, int slot, lv_obj_t *row) {
    BrowserUI *b = l->p.row_ctx;
    PoolRow *r = &b->pool[slot];
    r->row = row;
    if (b->gpu_active) {
        /* Invisible hit box: LVGL keeps the scroll/hit logic, the GPU scene
         * paints the row. */
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        return;
    }
    /* Full-bleed, row-height art.  The text column shifts right by the art
     * width plus a 16 px gap; non-track rows centre their icon in the slot. */
    r->lead = ui_obj_new(row, 0, 0, B_ROW_H, B_ROW_H);
    /* A visible C_ART_BG tile makes the 92 px leading slot explicit for rows
     * without art (album/artist/folder/m3u); track rows cover it completely.
     * Media slots stay dark in both palettes, like the album art itself. */
    lv_obj_set_style_bg_color(r->lead, C_ART_BG, 0);
    lv_obj_set_style_bg_opa(r->lead, LV_OPA_COVER, 0);
    cover_thumb_create(&r->cover, r->lead, 0, 0, B_ROW_H);
    r->icon = ui_label_new(r->lead, "", b->fonts->icon_3xl, C_ART_INK, 0, 0);
    /* The folder glyph's ink sits ~1 px above its font box centre. */
    lv_obj_align(r->icon, LV_ALIGN_CENTER, 0, 1);
    r->title = ui_label_new(row, "", b->fonts->text_lg, C_STRONG, 108, 16);
    ui_label_dot(r->title, 216, 34, LV_TEXT_ALIGN_LEFT);
    r->sub = ui_label_new(row, "", b->fonts->text_base, C_DIM, 108, 52);
    /* Stop before the right-aligned count so a long album artist cannot run
     * under "N 首" now that the count is vertically centred. */
    ui_label_dot(r->sub, 222, 28, LV_TEXT_ALIGN_LEFT);
    r->value = ui_label_new(row, "", b->fonts->text_base, C_MUTED, 340, 32);
    ui_label_dot(r->value, 96, 28, LV_TEXT_ALIGN_RIGHT);
    r->chevron = ui_label_new(row, LV_SYMBOL_RIGHT, ui_icon(24),
                              C_CHEVRON, 440, 34);

    lv_obj_t *line = ui_obj_new(row, 108, B_ROW_H - 1, 348, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
}

void browser_bind_row(UiList *l, int slot, int index) {
    BrowserUI *b = l->p.row_ctx;
    /* Bind real widgets whenever the GPU scene is not the one painting: the
     * page transitions snapshot the old page and build the new one, and both
     * need row widgets with content. */
    if (b->gpu && b->gpu_active) return;
    PoolRow *r = &b->pool[slot];
    BrowserItem *it = &b->items[index];

    int track_index = -1;
    if (it->type == IT_PLAY_INDEX) track_index = it->index;
    else if (it->type == IT_PLAY_PATH) track_index = ui_lib_find_path(it->path);
    const MfTrackInfo *t = track_index >= 0 ? ui_lib_borrow(track_index) : NULL;
    if (t) {
        char group[256] = "";
        if (t->album[0]) {
            const char *aa = t->album_artist[0] ? t->album_artist : t->artist;
            cover_thumb_album_key(group, sizeof group, aa, t->album);
        }
        cover_thumb_show(&r->cover, 1);
        cover_thumb_set_track_group(&r->cover, group, t->cover, t->path);
        ui_set_hidden(r->icon, 1);
    } else {
        cover_thumb_show(&r->cover, 0);
        const char *old_icon = lv_label_get_text(r->icon);
        int icon_changed = !old_icon || strcmp(old_icon, it->icon) != 0;
        ui_label_set_if_changed(r->icon, it->icon);
        /* Glyph widths differ (folder/audio/list); recentre after the text
         * change instead of relying on the empty label's first geometry. */
        if (icon_changed) {
            lv_obj_update_layout(r->icon);
            lv_obj_align(r->icon, LV_ALIGN_CENTER, 0, 1);
        }
        ui_set_hidden(r->icon, it->icon[0] == 0);
    }

    ui_label_set_if_changed(r->title, it->title);
    /* Artist rows (and any other no-subtitle row) centre the title in the
     * 92 px row instead of leaving the old subtitle gap. */
    lv_obj_set_y(r->title, it->sub[0] ? 16 : 29);
    ui_label_set_if_changed(r->sub, it->sub);
    ui_set_hidden(r->sub, it->sub[0] == 0);
    ui_label_set_if_changed(r->value, it->value);
    ui_set_hidden(r->value, it->value[0] == 0);
    ui_set_hidden(r->chevron, !it->chevron);
}

/* ---- GPU row textures (library tracks page) ------------------------ */

void cover_thumb_album_key(char *dst, size_t cap, const char *a, const char *b) {
    if (!dst || cap == 0) return;
    size_t o = 0;
    int space = 0;
    const char *parts[2] = { a, b };
    for (int p = 0; p < 2 && o + 2 < cap; p++) {
        if (p) dst[o++] = '\x01';
        space = 0;
        for (const char *q = parts[p]; q && *q && o + 1 < cap; q++) {
            unsigned char c = (unsigned char)*q;
            if (c == ' ' || c == '\t') {
                if (o && dst[o - 1] != ' ' && dst[o - 1] != '\x01') space = 1;
                continue;
            }
            if (space && o + 1 < cap) { dst[o++] = ' '; space = 0; }
            dst[o++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
        }
        while (o && dst[o - 1] == ' ') o--;
    }
    dst[o] = 0;
}

static void gpu_row_provider(void *ctx, int index, GpuBrowserRow *out)
{
    BrowserUI *b = (BrowserUI *)ctx;
    if (!out || index < 0 || index >= b->item_count) return;
    BrowserItem *it = &b->items[index];
    snprintf(out->title, sizeof out->title, "%s", it->title);
    snprintf(out->sub, sizeof out->sub, "%s", it->sub);
    snprintf(out->value, sizeof out->value, "%s", it->value);
    snprintf(out->icon, sizeof out->icon, "%s", it->icon);
    out->chevron = it->chevron;

    int ti = -1;
    if (it->type == IT_PLAY_INDEX) ti = it->index;
    else if (it->type == IT_PLAY_PATH) ti = ui_lib_find_path(it->path);
    const MfTrackInfo *t = ti >= 0 ? ui_lib_borrow(ti) : NULL;
    if (getenv("COVER_DEBUG") && (!t || !t->album[0]))
        LOG_I("row", "idx=%d type=%d ti=%d title=%s album=%.40s\n",
                index, it->type, ti, it->title, t ? t->album : "(no track)");
    if (t) {
        snprintf(out->cover, sizeof out->cover, "%s", t->cover);
        snprintf(out->track, sizeof out->track, "%s", t->path);
        /* The library does not always record a sibling cover (and a
         * folder-wide embedded-art key can pick an art-less intro track as
         * its representative).  Prefer an actual cover.jpg/cover.png when
         * present. */
        const char *aa = t->album_artist[0] ? t->album_artist : t->artist;
        cover_thumb_album_key(out->group, sizeof out->group, aa, t->album);
        if (!out->cover[0]) {
            static const char *const names[] = { "cover.jpg", "cover.png" };
            const char *slash = strrchr(t->path, '/');
            if (slash) {
                for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
                    char cj[600];
                    snprintf(cj, sizeof cj, "%.*s/%s",
                             (int)(slash - t->path), t->path, names[i]);
                    if (access(cj, R_OK) == 0) {
                        snprintf(out->cover, sizeof out->cover, "%s", cj);
                        break;
                    }
                }
            }
        }
    }
}

/* GPU rows live in an atlas, so LVGL's pressed-style repaint never reaches
 * the screen.  Map the pressed pool row back to its item index; the scene
 * re-renders just that texture (press and release) for immediate feedback. */
static int gpu_row_pressed(void *ctx, int index)
{
    BrowserUI *b = (BrowserUI *)ctx;
    if (!b || index < 0 || b->list.first < 0) return 0;
    int slot = index - b->list.first;
    if (slot < 0 || slot >= b->list.pool_size) return 0;
    lv_obj_t *row = b->list.rows[slot];
    if (!row || lv_obj_has_flag(row, LV_OBJ_FLAG_HIDDEN)) return 0;
    return lv_obj_has_state(row, LV_STATE_PRESSED) ? 1 : 0;
}

/* GPU scene owns the list: hide the row widgets so LVGL stops rasterising
 * them.  Show them again when the scene is not painting (page transitions,
 * --dump, LVGL fallback). */
static void browser_rows_show(BrowserUI *b, int show)
{
    for (int i = 0; i < B_POOL; i++) {
        lv_obj_t *row = b->pool[i].row;
        if (!row) continue;
        uint32_t n = lv_obj_get_child_count(row);
        for (uint32_t k = 0; k < n; k++)
            ui_set_hidden(lv_obj_get_child(row, k), !show);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    }
}

static int browser_gpu_start(BrowserUI *b)
{
    lv_area_t a;
    lv_obj_get_coords(b->host, &a);
    /* Strip = status bar + shell header only.  The section-label band above
     * the rows must stay scrollable, so it cannot be part of a static strip;
     * the scene draws the section label itself (see `extras`). */
    int hdr_h = a.y1;
    if (hdr_h < 0) hdr_h = 0;
    if (hdr_h > UI_SCREEN_H) hdr_h = UI_SCREEN_H;
    const uint8_t *fb = display_fb();
    uint8_t *hdr = malloc((size_t)UI_SCREEN_W * 4 * (size_t)hdr_h);
    if (!fb || !hdr) { free(hdr); return -1; }
    memcpy(hdr, fb, (size_t)UI_SCREEN_W * 4 * (size_t)hdr_h);

    GpuBrowserSrc src = {
        .host = b->host,
        .row_h = B_ROW_H,
        .list_top = B_LIST_TOP,
        .count = b->item_count,
        .row = gpu_row_provider,
        .row_pressed = gpu_row_pressed,
        .ctx = b,
    };
    src.extras[0] = b->list.section;
    src.extras[1] = b->list.empty;
    src.extra_count = 2;
    if (gpu_scene_claim(GPU_SCENE_BROWSER) != 0) {
        free(hdr);
        return -1;
    }
    int rc = gpu_browser_open(&src, b->fonts, hdr, hdr_h);
    free(hdr);
    if (rc != 0) {
        gpu_scene_release(GPU_SCENE_BROWSER);
        return -1;
    }
    display_set_gpu_render(1);
    b->gpu_active = 1;
    browser_rows_show(b, 0);
    const char *sy = getenv("GPU_LIST_SCROLL_TO");
    if (sy && sy[0]) lv_obj_scroll_to_y(b->host, atoi(sy), LV_ANIM_OFF);
    return 0;
}

void browser_gpu_stop(BrowserUI *b)
{
    if (!b || !b->gpu_active) return;
    gpu_browser_close();
    b->gpu_active = 0;
    display_set_gpu_render(0);
    gpu_scene_release(GPU_SCENE_BROWSER);
    /* Give the rows back to LVGL: page transitions snapshot the old page and
     * build the new one while the scene is stopped. */
    browser_rows_show(b, 1);
    ui_list_invalidate(&b->list);
    refresh_list(b);
    /* Repaint immediately: the refresh timer may still be at the GPU scene's
     * 1 s cadence, which would leave the last GPU frame on screen. */
    display_force_redraw();
}

static void browser_gpu_sync(BrowserUI *b)
{
    if (!b) return;
    /* Every browser page is a row list (library root/tracks/albums/artists,
     * m3u, files), so the GPU row scene applies to all of them. */
    int want = b->gpu && b->visible && !ui_transition_busy() &&
               !b->modal && !b->drawer_open && !b->folder_open;
    if (want && !b->gpu_active) {
        if (browser_gpu_start(b) != 0) {
            /* No scene on this target (host / wasm): fall back to LVGL and
             * restore the row children that a previous scene hid. */
            b->gpu = 0;
            browser_rows_show(b, 1);
            ui_list_invalidate(&b->list);
            refresh_list(b);
        }
    } else if (!want && b->gpu_active) {
        browser_gpu_stop(b);
    }
}

void browser_ui_gpu_poll(BrowserUI *b)
{
    /* A mem suspend/resume destroyed the EGL context: this scene's program,
     * textures and atlas died with it.  Stop the scene so browser_gpu_sync()
     * re-opens it against the new context; otherwise the rows are never drawn
     * and display_gpu_render() keeps the LVGL presenter muted (black screen
     * until a page change). */
    if (b && b->gpu_active && gpu_browser_context_stale()) browser_gpu_stop(b);
    browser_gpu_sync(b);
}

void browser_ui_set_gpu(BrowserUI *b, int on)
{
    if (!b) return;
    b->gpu = on ? 1 : 0;
    if (!b->gpu) {
        browser_gpu_stop(b);
        return;
    }
    /* Rows are hidden by browser_gpu_start() once a scene is actually running;
     * hiding them here would leave an empty list on targets where the scene
     * cannot start (host, wasm). */
}

void browser_ui_sheet_gpu_abandoned(BrowserUI *b)
{
    if (!b) return;
    /* The GPU sheet itself lives in gpu_panel (already closed by the caller);
     * what the browser can still be holding is the row scene, and the rows must
     * go back to LVGL so the page behind the sheet repaints. */
    if (b->gpu_active) browser_gpu_stop(b);
}

void browser_ui_set_modal(BrowserUI *b, int on)
{
    if (!b) return;
    b->modal = on ? 1 : 0;
    if (b->modal && b->gpu_active) browser_gpu_stop(b);
}

int browser_ui_gpu_active(const BrowserUI *b)
{
    return b && b->gpu_active;
}

int browser_ui_gpu_frame(BrowserUI *b, double now_ms)
{
    if (!b || !b->gpu_active) return 0;
    static int autoscroll = -1;
    if (autoscroll < 0) {
        const char *e = getenv("GPU_LIST_AUTOSCROLL");
        autoscroll = (e && e[0] == '1') ? 1 : 0;
    }
    /* A decoded cover or a changed header must invalidate the cached row
     * textures; this is what backfills rows that were drawn before their
     * album's cover finished decoding. */
    static unsigned last_cv;
    static unsigned last_statusbar_ver;
    static double last_hdr;
    static int last_chrome_pressed;
    static int chrome_dirty;
    unsigned cv = cover_thumbs_version();
    if (cv != last_cv) {
        last_cv = cv;
        gpu_browser_invalidate();
    }
    /* Floating widgets (volume popover, toast) are snapshotted on their own
     * and drawn over the scene; the static strip capture must not bake them
     * in, so hide them for that one LVGL frame. */
    overlay_tex_update(now_ms);
    /* The scan spinner lives in the status bar, i.e. in the captured strip.
     * While it animates recapture at 30 Hz instead of 1 Hz, otherwise the
     * strip freezes the spinner at 1 fps.  Header/status-bar buttons are also
     * part of the strip: while one is pressed, recapture at 30 Hz and
     * invalidate the header (the usual 1 Hz path only repaints the status
     * bar, so the pressed C_HOVER style would never reach the texture). */
    lv_obj_t *sb = b->hooks.statusbar_obj
                       ? b->hooks.statusbar_obj(b->hooks.ctx) : NULL;
    if (b->hooks.statusbar_version) {
        unsigned ver = b->hooks.statusbar_version(b->hooks.ctx);
        if (ver != last_statusbar_ver) {
            last_statusbar_ver = ver;
            chrome_dirty = 1;
            last_hdr = 0;
        }
    }
    int chrome_pressed = (b->header && ui_obj_pressed_deep(b->header)) ||
                         (sb && ui_obj_pressed_deep(sb));
    if (chrome_pressed != last_chrome_pressed) {
        last_chrome_pressed = chrome_pressed;
        chrome_dirty = 1;
        last_hdr = 0;
    }
    int animating = b->hooks.status_animating
                        ? b->hooks.status_animating(b->hooks.ctx) : 0;
    double hdr_interval = (animating || chrome_pressed) ? 33.0 : 1000.0;
    if (last_hdr == 0 || now_ms - last_hdr >= hdr_interval) {
        last_hdr = now_ms;
        if (display_lv()) {
            overlay_tex_hide(1);
            if (chrome_dirty) {
                if (b->header) lv_obj_invalidate(b->header);
                chrome_dirty = 0;
            }
            /* Only the status bar has to be current; repainting the whole
             * page here cost ~13 ms every second. */
            lv_obj_invalidate(sb ? sb : lv_screen_active());
            lv_refr_now(display_lv());
            gpu_browser_refresh_header(display_fb());
            overlay_tex_hide(0);
        }
    }
    {
        static int popenv = -1;
        if (popenv < 0) {
            const char *e = getenv("GPU_LIST_VOLUME_POP");
            popenv = (e && e[0] == '1') ? 1 : 0;
        }
        if (popenv == 1) {
            popenv = 2;
            if (b->hooks.volume_pop_open) b->hooks.volume_pop_open(b->hooks.ctx);
        }
        static int toastenv = -1;
        if (toastenv < 0) {
            const char *e = getenv("GPU_LIST_TOAST");
            toastenv = (e && e[0] == '1') ? 1 : 0;
        }
        if (toastenv == 1) {
            toastenv = 2;
            if (b->hooks.toast_test) b->hooks.toast_test(b->hooks.ctx);
        }
        static int rescanenv = -1;
        if (rescanenv < 0) {
            const char *e = getenv("GPU_LIST_RESCAN");
            rescanenv = (e && e[0] == '1') ? 1 : 0;
        }
        if (rescanenv == 1) {
            rescanenv = 2;
            if (b->hooks.rescan_test) b->hooks.rescan_test(b->hooks.ctx);
        }
        static int powerenv = -1;
        if (powerenv < 0) {
            const char *e = getenv("GPU_LIST_POWER");
            powerenv = (e && e[0] == '1') ? 1 : 0;
        }
        if (powerenv == 1) {
            powerenv = 2;
            if (b->hooks.power_test) b->hooks.power_test(b->hooks.ctx);
        }
    }

    struct timespec g0, g1;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &g0);
    int drew = gpu_browser_frame(now_ms);
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &g1);
    double gpu_cpu = (g1.tv_sec - g0.tv_sec) * 1000.0 + (g1.tv_nsec - g0.tv_nsec) / 1e6;
    if (drew && autoscroll) lv_obj_scroll_by(b->host, 0, -15, LV_ANIM_OFF);

    static double t0, c0, gpu_acc;
    static unsigned frames;
    gpu_acc += gpu_cpu;
    static int stats = -1;
    if (stats < 0) {
        const char *e = getenv("GPU_LIST_STATS");
        stats = (e && e[0] == '1') ? 1 : 0;
    }
    if (stats) {
        if (t0 == 0) {
            t0 = now_ms;
            struct timespec ts;
            clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
            c0 = ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
        }
        if (drew) frames++;
        if (now_ms - t0 > 2000.0) {
            struct timespec ts;
            clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
            double c1 = ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
            double wall = (now_ms - t0) / 1000.0;
            LOG_D("gpu-list", "fps=%.1f cpu=%.0f%% frames=%u scroll=%d draw=%.2f swap=%.2f gpu=%.2fms\n",
                    frames / wall, (c1 - c0) / (wall * 1000.0) * 100.0, frames,
                    (int)lv_obj_get_scroll_y(b->host), present_t_draw, present_t_swap,
                    frames ? gpu_acc / frames : 0.0);
            t0 = now_ms;
            c0 = c1;
            frames = 0;
        }
    }
    return drew;
}

void refresh_list(BrowserUI *b) {
    if (!b) return;
    ui_list_set_section(&b->list, b->section_text);
    ui_list_set_empty(&b->list, b->empty_text);
    ui_list_refresh(&b->list, b->item_count);
}

void browser_ui_tick(BrowserUI *b) {
    if (!b || !b->visible) return;
    browser_gpu_sync(b);
    unsigned version = cover_thumbs_version();
    if (version == b->cover_version) return;
    b->cover_version = version;
    /* A completed thumbnail only changes image sources; rebinding the visible
     * rows is the cheapest way to apply it through the shared row pool. */
    ui_list_invalidate(&b->list);
    refresh_list(b);
}

static void scroll_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b) return;
    refresh_list(b);
}

/* ------------------------------------------------------------------ */
/* page building                                                       */
/* ------------------------------------------------------------------ */

static const char *page_title(BrowserUI *b) {
    switch (b->page.type) {
    case BP_M3U: return TR(STR_BR_PLAYLISTS);
    case BP_M3U_TRACKS: {
        static char name[128];
        snprintf(name, sizeof(name), "%s", ui_base_name(b->page.arg));
        char *dot = strrchr(name, '.');
        if (dot) *dot = 0;
        return name;
    }
    case BP_LIB_ROOT: return TR(STR_BR_LIBRARY);
    case BP_LIB_TRACKS: return TR(STR_BR_ALL_TRACKS);
    case BP_LIB_ALBUMS: return TR(STR_BR_ALBUMS);
    case BP_LIB_ARTISTS: return TR(STR_BR_ARTISTS);
    case BP_LIB_HIRES: return "Hi-Res";
    case BP_LIB_HIRES_TRACKS: return TR(STR_BR_HIRES_ALL);
    case BP_LIB_HIRES_ALBUMS: return TR(STR_BR_HIRES_ALBUMS);
    case BP_LIB_HIRES_ARTISTS: return TR(STR_BR_HIRES_ARTISTS);
    case BP_LIB_ALBUM:
    case BP_LIB_ARTIST:
    case BP_LIB_HIRES_ALBUM:
    case BP_LIB_HIRES_ARTIST: {
        static char title_buf[128];
        return i18n_localize(b->page.arg, title_buf, sizeof(title_buf));
    }
    case BP_FILES_ROOT: return TR(STR_BR_FILES);
    case BP_FILES_DIR: return ui_base_name(b->page.arg);
    default: return TR(STR_BR_BROWSE);
    }
}

static const char *page_sub(BrowserUI *b) {
    switch (b->page.type) {
    case BP_FILES_DIR: return b->page.arg;
    default: return "";
    }
}

void build_page(BrowserUI *b) {
    if (!b) return;
    b->lib_gen = ui_lib_generation();
    b->item_count = 0;
    b->section_text[0] = 0;
    b->empty_text[0] = 0;
    /* Forget the window so the new page always rebinds. */
    b->list.first = -1;
    b->list.last_count = -1;

    const char *sub = page_sub(b);
    int no_sub = (!sub || !sub[0]);
    lv_label_set_text(b->title, page_title(b));
    lv_label_set_text(b->subtitle, no_sub ? "" : sub);
    lv_obj_set_x(b->title, 60);
    lv_obj_set_x(b->subtitle, 60);
    lv_obj_set_y(b->title, no_sub ? 26 : 10);
    ui_set_hidden(b->subtitle, no_sub);
    ui_set_hidden(b->back_btn, 0);

    switch (b->page.type) {
    case BP_M3U_TRACKS: build_m3u_tracks(b); break;
    case BP_M3U: {
        /* The scanner indexes m3u files into SQLite; opening the page is a
         * small indexed query instead of a full filesystem walk. */
        b->m3u_count = 0;
        int total = ui_lib_playlist_count();
        for (int i = 0; i < total && b->m3u_count < B_MAX_M3U; i++) {
            MfPlaylistInfo p;
            if (!ui_lib_playlist_at(i, &p)) continue;
            M3UEntry *e = &b->m3u[b->m3u_count++];
            snprintf(e->path, sizeof(e->path), "%s", p.path);
            snprintf(e->name, sizeof(e->name), "%s", p.name);
            e->count = p.track_count;
        }
        char sec[64];
        snprintf(sec, sizeof(sec), TR(STR_BR_COUNT_FILES), b->m3u_count);
        set_section(b, sec);
        for (int i = 0; i < b->m3u_count; i++) {
            M3UEntry *e = &b->m3u[i];
            char count[48];
            snprintf(count, sizeof(count), TR(STR_BR_COUNT_TRACKS), e->count);
            const char *src = music_path_is_sd(e->path)
                                  ? TR(STR_BR_M3U_SD) : TR(STR_BR_M3U_INTERNAL);
            item_add(b, IT_M3U, 0, e->path, NULL, LV_SYMBOL_LIST,
                     e->name, src, count, 1);
        }
        if (b->m3u_count == 0) set_empty(b, TR(STR_BR_EMPTY_NO_M3U));
        break;
    }
    case BP_LIB_ROOT: build_lib_root(b); break;
    case BP_LIB_TRACKS: build_lib_tracks(b); break;
    case BP_LIB_ALBUMS: build_lib_albums(b); break;
    case BP_LIB_ARTISTS: build_lib_artists(b); break;
    case BP_LIB_HIRES: build_lib_hires_root(b); break;
    case BP_LIB_HIRES_TRACKS: build_lib_hires_tracks(b); break;
    case BP_LIB_HIRES_ALBUMS: build_lib_hires_albums(b); break;
    case BP_LIB_HIRES_ARTISTS: build_lib_hires_artists(b); break;
    case BP_LIB_ALBUM: build_lib_filter(b, 1, 0); break;
    case BP_LIB_ARTIST: build_lib_filter(b, 0, 0); break;
    case BP_LIB_HIRES_ALBUM: build_lib_filter(b, 1, 1); break;
    case BP_LIB_HIRES_ARTIST: build_lib_filter(b, 0, 1); break;
    case BP_FILES_ROOT: build_files_root(b); break;
    case BP_FILES_DIR: build_files_dir(b); break;
    default: set_empty(b, TR(STR_BR_EMPTY_NO_CONTENT)); break;
    }

    /* Leaf pages get a fixed "Shuffle" first row: it plays every track in the
     * page's scope (album/artist/playlist/folder) in random order. */
    browser_page_add_shuffle(b);

    lv_obj_update_layout(b->host);
    /* The spacer still has the previous page's height.  Refresh once to give
     * the target page its correct scroll extent before restoring the offset;
     * otherwise lv_obj_scroll_to_y() clamps against the old, shorter list and
     * a 908-track page snaps back near the top. */
    refresh_list(b);
    /* lv_obj_set_height(spacer, ...) only marks layout; apply it before the
     * scroll call or the extent is still the previous page's. */
    lv_obj_update_layout(b->host);
    /* Pages that were left remember their offset; a newly pushed page has 0. */
    lv_obj_scroll_to_y(b->host, b->page.scroll_y, LV_ANIM_OFF);
    ui_list_invalidate(&b->list);
    refresh_list(b);
    LOG_I("browser", "restore page=%d target=%d actual=%d\n",
            b->page.type, b->page.scroll_y,
            (int)lv_obj_get_scroll_y(b->host));
    b->cover_version = cover_thumbs_version();
}

/* ------------------------------------------------------------------ */
/* interaction                                                         */
/* ------------------------------------------------------------------ */

static void browser_build_cb(void *ctx) {
    build_page((BrowserUI *)ctx);
}

static void browser_close_now(void *ctx) {
    BrowserUI *b = (BrowserUI *)ctx;
    if (!b || !b->visible) return;
    folder_sheet_close(b);
    /* Tear the scene down before hiding the page, then repaint the page
     * underneath in the same call: hiding first leaves the last GPU frame on
     * the scanout until the next poll. */
    browser_gpu_stop(b);
    b->visible = 0;
    ui_set_hidden(b->overlay, 1);
    display_force_redraw();
    LOG_I("browser", "close\n");
    if (b->hooks.on_close) b->hooks.on_close(b->hooks.ctx);
}

static void browser_transition(BrowserUI *b, int direction) {
    /* The slide snapshots the current page and rebuilds the next one with
     * LVGL; stop the GPU scene first so both have real row widgets. */
    browser_gpu_stop(b);
    if (!ui_transition_page(b->overlay, b->host, direction,
                            browser_build_cb, b, NULL, NULL))
        build_page(b);
}

static void back_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b || ui_transition_busy()) return;
    LOG_I("browser", "back depth=%d page=%d\n", b->depth, b->page.type);
    if (b->depth > 0) {
        b->page = b->stack[--b->depth];
        browser_transition(b, -1);
    } else {
        /* With a GPU scene owning the surface the close animation's snapshot
         * image can outlive the transition and leave the page on screen; the
         * scene is torn down anyway, so close synchronously. */
        if (browser_ui_gpu_active(b) ||
            !ui_transition_close(b->overlay, browser_close_now, b))
            browser_close_now(b);
    }
}

static void page_push2(BrowserUI *b, int type, const char *arg,
                       const char *arg2) {
    if (b->depth >= B_STACK_MAX) {
        browser_toast(b, TR(STR_BR_TOAST_TOO_DEEP));
        return;
    }
    b->page.scroll_y = (int)lv_obj_get_scroll_y(b->host);
    LOG_I("browser", "save scroll=%d page=%d depth=%d\n",
            b->page.scroll_y, b->page.type, b->depth);
    b->stack[b->depth++] = b->page;
    b->page.type = type;
    snprintf(b->page.arg, sizeof(b->page.arg), "%s", arg ? arg : "");
    snprintf(b->page.arg2, sizeof(b->page.arg2), "%s", arg2 ? arg2 : "");
    b->page.scroll_y = 0;
    LOG_I("browser", "push page=%d depth=%d arg=%s arg2=%s\n",
            type, b->depth, b->page.arg, b->page.arg2);
}

static void page_push(BrowserUI *b, int type, const char *arg) {
    page_push2(b, type, arg, NULL);
}

static const char *page_queue_label(BrowserUI *b) {
    switch (b->page.type) {
    case BP_LIB_ALBUM:
    case BP_LIB_ARTIST:
    case BP_LIB_HIRES_ALBUM:
    case BP_LIB_HIRES_ARTIST: {
        static char label_buf[128];
        return i18n_localize(b->page.arg, label_buf, sizeof(label_buf));
    }
    case BP_LIB_TRACKS:
        return TR(STR_BR_ALL_TRACKS);
    case BP_LIB_HIRES_TRACKS:
        return TR(STR_BR_HIRES_ALL_TRACKS);
    case BP_M3U_TRACKS:
        return page_title(b);
    case BP_FILES_DIR:
        if (!strcmp(b->page.arg, music_root())) return TR(STR_INTERNAL_STORAGE);
        if (!strcmp(b->page.arg, music_sd_root())) return TR(STR_SD_CARD);
        return ui_base_name(b->page.arg);
    default:
        return NULL;
    }
}

UiQueueOrigin current_origin(BrowserUI *b, int item) {
    UiQueueOrigin o;
    memset(&o, 0, sizeof(o));
    o.scroll_y = (int)lv_obj_get_scroll_y(b->host);
    o.parent_scroll_y = b->depth > 0 ? b->stack[b->depth - 1].scroll_y : 0;
    o.focus = item;
    switch (b->page.type) {
    case BP_LIB_TRACKS:
        o.kind = UI_QUEUE_ORIGIN_LIB_TRACKS;
        break;
    case BP_LIB_ALBUM:
        o.kind = UI_QUEUE_ORIGIN_LIB_ALBUM;
        snprintf(o.arg, sizeof(o.arg), "%s", b->page.arg);
        snprintf(o.arg2, sizeof(o.arg2), "%s", b->page.arg2);
        break;
    case BP_LIB_ARTIST:
        o.kind = UI_QUEUE_ORIGIN_LIB_ARTIST;
        snprintf(o.arg, sizeof(o.arg), "%s", b->page.arg);
        break;
    case BP_LIB_HIRES_TRACKS:
        o.kind = UI_QUEUE_ORIGIN_LIB_HIRES_TRACKS;
        break;
    case BP_LIB_HIRES_ALBUM:
        o.kind = UI_QUEUE_ORIGIN_LIB_HIRES_ALBUM;
        snprintf(o.arg, sizeof(o.arg), "%s", b->page.arg);
        snprintf(o.arg2, sizeof(o.arg2), "%s", b->page.arg2);
        break;
    case BP_LIB_HIRES_ARTIST:
        o.kind = UI_QUEUE_ORIGIN_LIB_HIRES_ARTIST;
        snprintf(o.arg, sizeof(o.arg), "%s", b->page.arg);
        break;
    case BP_FILES_DIR:
        o.kind = UI_QUEUE_ORIGIN_FILES_DIR;
        snprintf(o.arg, sizeof(o.arg), "%s", b->page.arg);
        break;
    case BP_M3U_TRACKS:
        o.kind = UI_QUEUE_ORIGIN_M3U;
        snprintf(o.arg, sizeof(o.arg), "%s", b->page.arg);
        break;
    default:
        return o;
    }
    return o;
}

/* Build a temporary playlist from the rows on this page and start `clicked`.
 * The browser never plays a bare index any more: the queue is always the list
 * the user was looking at (ADR-0039). */
int browser_lib_stale(BrowserUI *b) {
    unsigned g = ui_lib_generation();
    if (!b || !g || !b->lib_gen || g == b->lib_gen) return 0;
    browser_toast(b, TR(STR_BR_TOAST_LIB_UPDATED));
    build_page(b);
    refresh_list(b);
    return 1;
}

static int play_page_queue(BrowserUI *b, int clicked, int from_paths) {
    if (!b->hooks.set_queue || browser_lib_stale(b)) return 0;
    int start = 0;
    int n = browser_queue_from_items(b->items, b->item_count, clicked,
                                     from_paths, b->queue_buf,
                                     UI_LIB_MAX_TRACKS, &start);
    if (n <= 0) return 0;
    UiQueueOrigin origin = current_origin(b, clicked);
    return b->hooks.set_queue(b->hooks.ctx, b->queue_buf, n, start,
                              page_queue_label(b), &origin) > 0;
}

/* The "Shuffle" row: the whole page becomes the queue, the player picks the
 * first track and switches to random mode. */
static int shuffle_page_queue(BrowserUI *b) {
    if (!b || !b->hooks.set_queue_shuffled || browser_lib_stale(b)) return 0;
    int from_paths = b->page.type == BP_FILES_DIR;
    int n = browser_queue_all_from_items(b->items, b->item_count, from_paths,
                                         b->queue_buf, UI_LIB_MAX_TRACKS);
    if (n <= 0) return 0;
    UiQueueOrigin origin = current_origin(b, 0);
    return b->hooks.set_queue_shuffled(b->hooks.ctx, b->queue_buf, n,
                                       page_queue_label(b), &origin) > 0;
}

/* ---- m3u long-press drawer ----------------------------------------- */

static void row_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b) return;
    if (b->suppress_click && lv_tick_elaps(b->suppress_click) < 800) {
        b->suppress_click = 0;
        return;
    }
    b->suppress_click = 0;
    int item = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    if (item < 0 || item >= b->item_count) return;
    BrowserItem *it = &b->items[item];
    LOG_I("browser", "row page=%d item=%d type=%d idx=%d\n",
            b->page.type, item, it->type, it->index);

    if (ui_transition_busy()) return;

    /* The library root's three rows reuse IT_DIR as a page selector. */
    if (b->page.type == BP_LIB_ROOT) {
        int which = it->index;
        if (which == 1) page_push(b, BP_LIB_ALBUMS, NULL);
        else if (which == 2) page_push(b, BP_LIB_ARTISTS, NULL);
        else if (which == 3) page_push(b, BP_LIB_HIRES, NULL);
        else page_push(b, BP_LIB_TRACKS, NULL);
        browser_transition(b, +1);
        return;
    }
    if (b->page.type == BP_LIB_HIRES) {
        int which = it->index;
        if (which == 1) page_push(b, BP_LIB_HIRES_ALBUMS, NULL);
        else if (which == 2) page_push(b, BP_LIB_HIRES_ARTISTS, NULL);
        else page_push(b, BP_LIB_HIRES_TRACKS, NULL);
        browser_transition(b, +1);
        return;
    }

    switch (it->type) {
    case IT_SHUFFLE:
        if (shuffle_page_queue(b))
            browser_ui_close(b);
        else
            browser_toast(b, TR(STR_BR_TOAST_NO_PLAYABLE));
        break;
    case IT_PLAY_INDEX:
        if (play_page_queue(b, item, 0))
            browser_ui_close(b);
        else
            browser_toast(b, TR(STR_BR_TOAST_CANNOT_PLAY));
        break;
    case IT_PLAY_PATH:
        if (ui_lib_find_path(it->path) < 0) {
            browser_toast(b, TR(STR_BR_TOAST_NOT_IN_LIB));
            break;
        }
        if (play_page_queue(b, item, 1))
            browser_ui_close(b);
        else
            browser_toast(b, TR(STR_BR_TOAST_CANNOT_PLAY));
        break;
    case IT_M3U:
        page_push(b, BP_M3U_TRACKS, it->path);
        browser_transition(b, +1);
        break;
    case IT_ALBUM:
        page_push2(b, b->page.type == BP_LIB_HIRES_ALBUMS
                          ? BP_LIB_HIRES_ALBUM : BP_LIB_ALBUM,
                   it->arg, it->arg2);
        browser_transition(b, +1);
        break;
    case IT_ARTIST:
        page_push2(b, b->page.type == BP_LIB_HIRES_ARTISTS
                          ? BP_LIB_HIRES_ARTIST : BP_LIB_ARTIST,
                   it->arg, it->arg2);
        browser_transition(b, +1);
        break;
    case IT_DIR:
        if (it->path[0] && access(it->path, R_OK) == 0) {
            page_push(b, BP_FILES_DIR, it->path);
            browser_transition(b, +1);
        } else {
            browser_toast(b, TR(STR_BR_TOAST_DIR_INACCESSIBLE));
        }
        break;
    default:
        break;
    }
}

static void row_long_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b) return;
    b->suppress_click = lv_tick_get();
    int item = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    if (item < 0 || item >= b->item_count) return;
    BrowserItem *it = &b->items[item];
    if (it->type == IT_M3U) {
        m3u_menu_open(b, it->path, it->title);
        return;
    }
    if (it->type == IT_DIR) {
        if (b->page.type == BP_FILES_ROOT) {
            browser_toast(b, TR(STR_BR_TOAST_ENTER_DIR_FIRST));
            return;
        }
        folder_sheet_open(b, it->path, it->title, item);
        return;
    }
    int ti = -1;
    if (it->type == IT_PLAY_INDEX) ti = it->index;
    else if (it->type == IT_PLAY_PATH) ti = ui_lib_find_path(it->path);
    if (ti >= 0 && b->hooks.on_track_info)
        b->hooks.on_track_info(b->hooks.ctx, ti);
}

/* ------------------------------------------------------------------ */
/* lifecycle                                                           */
/* ------------------------------------------------------------------ */

static BrowserPageType page_from_name(const char *kind, const char *page,
                                      char *arg, size_t arg_cap) {
    arg[0] = 0;
    if (!kind || !strcmp(kind, "m3u") || !strcmp(kind, "playlists")) {
        if (page && page[0] == '/' && ui_has_suffix(page, ".m3u")) {
            snprintf(arg, arg_cap, "%s", page);
            return BP_M3U_TRACKS;
        }
        return BP_M3U;
    }
    if (!strcmp(kind, "library")) {
        if (!page || !strcmp(page, "root")) return BP_LIB_ROOT;
        if (!strcmp(page, "tracks") || !strcmp(page, "library-tracks"))
            return BP_LIB_TRACKS;
        if (!strcmp(page, "albums") || !strcmp(page, "library-albums"))
            return BP_LIB_ALBUMS;
        if (!strcmp(page, "artists") || !strcmp(page, "library-artists"))
            return BP_LIB_ARTISTS;
        if (!strcmp(page, "hires")) return BP_LIB_HIRES;
        if (!strcmp(page, "hires-tracks")) return BP_LIB_HIRES_TRACKS;
        if (!strcmp(page, "hires-albums")) return BP_LIB_HIRES_ALBUMS;
        if (!strcmp(page, "hires-artists")) return BP_LIB_HIRES_ARTISTS;
        return BP_LIB_ROOT;
    }
    if (!strcmp(kind, "files")) {
        if (!page || !strcmp(page, "root")) return BP_FILES_ROOT;
        if (!strcmp(page, "internal") || !strcmp(page, "files-internal")) {
            snprintf(arg, arg_cap, "%s", music_root());
            return BP_FILES_DIR;
        }
        if (!strcmp(page, "sd") || !strcmp(page, "files-sd")) {
            snprintf(arg, arg_cap, "%s", music_sd_root());
            return BP_FILES_DIR;
        }
        snprintf(arg, arg_cap, "%s", page);
        return BP_FILES_DIR;
    }
    return BP_M3U;
}

BrowserUI *browser_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                             const BrowserHooks *hooks) {
    if (!parent) return NULL;
    BrowserUI *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->fonts = fonts;
    if (hooks) b->hooks = *hooks;


    make_shell(b, parent);
    b->textpad = ui_textpad_create(b->overlay, fonts);
    lv_obj_add_event_cb(b->host, scroll_cb, LV_EVENT_SCROLL, b);
    b->page.type = BP_M3U;
    /* The first browser_ui_open() builds the requested page; building the
     * default m3u page here would query/index it twice on first open. */
    return b;
}

void browser_ui_playlist_index_changed(BrowserUI *b) {
    if (!b || !b->visible) return;
    if (b->page.type != BP_M3U && b->page.type != BP_M3U_TRACKS) return;
    b->page.scroll_y = (int)lv_obj_get_scroll_y(b->host);
    build_page(b);
    refresh_list(b);
}

void browser_ui_open_file_dir(BrowserUI *b, const char *file_path) {
    if (!b || !file_path || !file_path[0]) return;
    char dir[512];
    ui_path_dirname(file_path, dir, sizeof(dir));
    UiQueueOrigin origin;
    memset(&origin, 0, sizeof(origin));
    origin.kind = UI_QUEUE_ORIGIN_FILES_DIR;
    snprintf(origin.arg, sizeof(origin.arg), "%s", dir);
    browser_ui_open_origin(b, &origin);
}

void browser_ui_open(BrowserUI *b, const char *kind, const char *page) {
    if (!b) return;
    char arg[512];
    BrowserPageType type = page_from_name(kind, page, arg, sizeof(arg));
    b->depth = 0;
    b->page.type = type;
    snprintf(b->page.arg, sizeof(b->page.arg), "%s", arg);
    b->page.arg2[0] = 0;
    b->page.scroll_y = 0;

    if (type == BP_LIB_TRACKS || type == BP_LIB_ALBUMS || type == BP_LIB_ARTISTS)
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ROOT, ""};
    else if (type == BP_LIB_HIRES)
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ROOT, ""};
    else if (type == BP_LIB_HIRES_TRACKS || type == BP_LIB_HIRES_ALBUMS ||
             type == BP_LIB_HIRES_ARTISTS) {
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ROOT, ""};
        b->stack[b->depth++] = (BrowserPage){BP_LIB_HIRES, ""};
    }
    else if (type == BP_FILES_DIR)
        b->stack[b->depth++] = (BrowserPage){BP_FILES_ROOT, ""};
    else if (type == BP_M3U_TRACKS)
        b->stack[b->depth++] = (BrowserPage){BP_M3U, ""};

    int first_open = !b->visible;
    if (first_open) {
        b->visible = 1;
        ui_set_hidden(b->overlay, 0);
        lv_obj_move_foreground(b->overlay);
        if (b->hooks.on_open) b->hooks.on_open(b->hooks.ctx);
    }
    build_page(b);
    refresh_list(b);
    if (first_open) ui_transition_slide_in(b->overlay);
    LOG_I("browser", "open kind=%s page=%s depth=%d\n",
            kind ? kind : "m3u", page ? page : "root", b->depth);
}

int browser_ui_open_origin(BrowserUI *b, const UiQueueOrigin *origin) {
    if (!b || !origin || origin->kind == UI_QUEUE_ORIGIN_NONE) return 0;
    b->depth = 0;
    b->page.type = BP_M3U;
    b->page.arg[0] = 0;
    b->page.arg2[0] = 0;
    b->page.scroll_y = origin->scroll_y;

    switch (origin->kind) {
    case UI_QUEUE_ORIGIN_LIB_TRACKS:
        b->page.type = BP_LIB_TRACKS;
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ROOT, "", 0};
        break;
    case UI_QUEUE_ORIGIN_LIB_ALBUM:
        b->page.type = BP_LIB_ALBUM;
        snprintf(b->page.arg, sizeof(b->page.arg), "%s", origin->arg);
        snprintf(b->page.arg2, sizeof(b->page.arg2), "%s", origin->arg2);
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ROOT, "", 0};
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ALBUMS, "", 0};
        b->stack[b->depth - 1].scroll_y = origin->parent_scroll_y;
        break;
    case UI_QUEUE_ORIGIN_LIB_ARTIST:
        b->page.type = BP_LIB_ARTIST;
        snprintf(b->page.arg, sizeof(b->page.arg), "%s", origin->arg);
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ROOT, "", 0};
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ARTISTS, "", 0};
        b->stack[b->depth - 1].scroll_y = origin->parent_scroll_y;
        break;
    case UI_QUEUE_ORIGIN_LIB_HIRES_TRACKS:
        b->page.type = BP_LIB_HIRES_TRACKS;
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ROOT, "", 0};
        b->stack[b->depth++] = (BrowserPage){BP_LIB_HIRES, "", 0};
        break;
    case UI_QUEUE_ORIGIN_LIB_HIRES_ALBUM:
        b->page.type = BP_LIB_HIRES_ALBUM;
        snprintf(b->page.arg, sizeof(b->page.arg), "%s", origin->arg);
        snprintf(b->page.arg2, sizeof(b->page.arg2), "%s", origin->arg2);
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ROOT, "", 0};
        b->stack[b->depth++] = (BrowserPage){BP_LIB_HIRES, "", 0};
        b->stack[b->depth++] = (BrowserPage){BP_LIB_HIRES_ALBUMS, "", 0};
        b->stack[b->depth - 1].scroll_y = origin->parent_scroll_y;
        break;
    case UI_QUEUE_ORIGIN_LIB_HIRES_ARTIST:
        b->page.type = BP_LIB_HIRES_ARTIST;
        snprintf(b->page.arg, sizeof(b->page.arg), "%s", origin->arg);
        b->stack[b->depth++] = (BrowserPage){BP_LIB_ROOT, "", 0};
        b->stack[b->depth++] = (BrowserPage){BP_LIB_HIRES, "", 0};
        b->stack[b->depth++] = (BrowserPage){BP_LIB_HIRES_ARTISTS, "", 0};
        b->stack[b->depth - 1].scroll_y = origin->parent_scroll_y;
        break;
    case UI_QUEUE_ORIGIN_FILES_DIR: {
        b->page.type = BP_FILES_DIR;
        snprintf(b->page.arg, sizeof(b->page.arg), "%s", origin->arg);
        b->stack[b->depth++] = (BrowserPage){BP_FILES_ROOT, "", 0};
        /* Rebuild the parent chain under the music root so Back from a
         * nested folder returns to its actual parent, not the file root. */
        const char *root = NULL;
        const char *roots[2] = {music_root(), music_sd_root()};
        for (int i = 0; i < 2; i++) {
            size_t n = strlen(roots[i]);
            if (!strncmp(origin->arg, roots[i], n) && origin->arg[n] == '/') {
                root = roots[i];
                break;
            }
        }
        if (root && b->depth < B_STACK_MAX) {
            char acc[512];
            snprintf(acc, sizeof(acc), "%s", root);
            const char *rel = origin->arg + strlen(root);
            while (*rel == '/') rel++;
            const char *p = rel;
            while (*p && b->depth < B_STACK_MAX) {
                const char *slash = strchr(p, '/');
                if (!slash) break;   /* last component is the page itself */
                size_t seg = (size_t)(slash - p);
                size_t used = strlen(acc);
                if (used + 1 + seg + 1 >= sizeof(acc)) break;
                acc[used] = '/';
                memcpy(acc + used + 1, p, seg);
                acc[used + 1 + seg] = 0;
                b->stack[b->depth++] = (BrowserPage){BP_FILES_DIR, "", 0};
                snprintf(b->stack[b->depth - 1].arg,
                         sizeof(b->stack[b->depth - 1].arg), "%s", acc);
                p = slash + 1;
            }
            if (b->depth > 0)
                b->stack[b->depth - 1].scroll_y = origin->parent_scroll_y;
        }
        break;
    }
    case UI_QUEUE_ORIGIN_M3U:
        b->page.type = BP_M3U_TRACKS;
        snprintf(b->page.arg, sizeof(b->page.arg), "%s", origin->arg);
        b->stack[b->depth++] = (BrowserPage){BP_M3U, "", 0};
        b->stack[b->depth - 1].scroll_y = origin->parent_scroll_y;
        break;
    default:
        return 0;
    }

    int first_open = !b->visible;
    if (first_open) {
        b->visible = 1;
        ui_set_hidden(b->overlay, 0);
        lv_obj_move_foreground(b->overlay);
        if (b->hooks.on_open) b->hooks.on_open(b->hooks.ctx);
    } else {
        lv_obj_move_foreground(b->overlay);
    }
    build_page(b);
    if (first_open) ui_transition_slide_in(b->overlay);
    LOG_I("browser", "open origin kind=%d arg=%s scroll=%d\n",
            origin->kind, b->page.arg, b->page.scroll_y);
    return 1;
}

void browser_ui_close(BrowserUI *b) {
    if (!b || !b->visible) return;
    folder_sheet_close(b);
    m3u_menu_close(b);
    browser_gpu_stop(b);
    b->visible = 0;
    ui_set_hidden(b->overlay, 1);
    LOG_I("browser", "close\n");
    if (b->hooks.on_close) b->hooks.on_close(b->hooks.ctx);
}

int browser_ui_is_open(const BrowserUI *b) {
    return b && b->visible;
}

void browser_ui_destroy(BrowserUI *b) {
    if (!b) return;
    folder_sheet_close(b);
    m3u_menu_close(b);
    browser_gpu_stop(b);
    if (b->textpad) {
        ui_textpad_destroy(b->textpad);
        b->textpad = NULL;
    }
    for (int i = 0; i < B_POOL; i++) cover_thumb_clear(&b->pool[i].cover);
    if (b->overlay) lv_obj_delete(b->overlay);
    free(b);
}
