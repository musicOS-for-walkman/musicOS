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

/* ------------------------------------------------------------------ */
/* shell / pool                                                        */
/* ------------------------------------------------------------------ */

static void row_cb(lv_event_t *e);
static void row_long_cb(lv_event_t *e);
static void back_cb(lv_event_t *e);

static void build_row(UiList *l, int slot, lv_obj_t *row) {
    BrowserUI *b = l->p.row_ctx;
    ui_list_row_create(&b->pool[slot], row, b->fonts);
}

static void bind_row(UiList *l, int slot, int index) {
    BrowserUI *b = l->p.row_ctx;
    /* The GPU scene paints the rows itself; the widgets only take touches. */
    if (b->gpu_active) return;
    static UiListRow r;
    browser_row_fill(b, index, &r);
    ui_list_row_bind(&b->pool[slot], &r, b->fonts);
}

static int row_height(UiList *l, int index) {
    return browser_row_height(l->p.row_ctx, index);
}

static void make_shell(BrowserUI *b, lv_obj_t *parent) {
    UiShellParams p = {
        .title = "",
        .fonts = b->fonts,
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
        .row_h = UI_ROW_L,
        .pool_size = B_POOL,
        .pinned = 1,
        .fonts = b->fonts,
        .row_cb = row_cb,
        .row_long_cb = row_long_cb,
        .row_ctx = b,
        .build_row = build_row,
        .bind_row = bind_row,
        .row_height = row_height,
    };
    ui_list_create(&b->list, b->host, &lp);
    page_top_create(b);
    letters_create(b);

    ui_set_hidden(b->overlay, 1);
}

/* ---- GPU row textures ------------------------------------------------ */

static void gpu_row(void *ctx, int index, UiListRow *out) {
    browser_row_fill(ctx, index, out);
}

/* GPU rows live in an atlas, so LVGL's pressed-style repaint never reaches
 * the screen: the scene asks which row is under a finger. */
static int gpu_pressed(void *ctx) {
    return ui_list_pressed(&((BrowserUI *)ctx)->list);
}

/* GPU scene owns the list: hide the row widgets so LVGL stops rasterising
 * them.  Show them again when the scene is not painting (page transitions,
 * --dump, LVGL fallback). */
static void browser_rows_show(BrowserUI *b, int show)
{
    for (int i = 0; i <= B_POOL; i++) {
        lv_obj_t *row = b->list.rows[i];
        uint32_t n = lv_obj_get_child_count(row);
        for (uint32_t k = 0; k < n; k++)
            ui_set_hidden(lv_obj_get_child(row, k), !show);
        lv_obj_set_style_bg_opa(row, show && i == B_POOL ? LV_OPA_COVER
                                                         : LV_OPA_TRANSP, 0);
    }
}

static int browser_gpu_start(BrowserUI *b)
{
    lv_area_t a;
    lv_obj_get_coords(b->host, &a);
    /* Strip = status bar, shell header and what stands fixed above the rows.
     * What scrolls with them is drawn by the scene (`extras`). */
    int hdr_h = a.y1;
    if (hdr_h < 0) hdr_h = 0;
    if (hdr_h > UI_SCREEN_H) hdr_h = UI_SCREEN_H;
    const uint8_t *fb = display_fb();
    uint8_t *hdr = malloc((size_t)UI_SCREEN_W * 4 * (size_t)hdr_h);
    if (!fb || !hdr) { free(hdr); return -1; }
    memcpy(hdr, fb, (size_t)UI_SCREEN_W * 4 * (size_t)hdr_h);

    GpuBrowserSrc src = {
        .host = b->host,
        .list_top = b->top.height,
        .map = browser_row_map(b),
        .extras = { b->top.collection, b->letters.rail, b->list.empty },
        .row = gpu_row,
        .pressed = gpu_pressed,
        .ctx = b,
    };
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
    /* Every browser page is a row list, so the GPU row scene applies to all of
     * them but the two library menus: those fit on the screen. */
    int want = b->gpu && b->visible && !ui_transition_busy() &&
               !b->modal && !b->drawer_open && !b->folder_open &&
               !b->letters.open && !b->about.open && b->page.type != BP_LIB_ROOT &&
               b->page.type != BP_LIB_HIRES;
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
     * clear sheet GPU flags and hand any active row scene back to LVGL so the
     * page behind the sheet repaints. */
    b->drawer_gpu = 0;
    b->folder_gpu = 0;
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
    int chrome_pressed = ui_obj_pressed_deep(b->header) ||
                         ui_obj_pressed_deep(b->top.views) ||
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
                lv_obj_invalidate(b->header);
                lv_obj_invalidate(b->top.views);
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
    ui_list_set_empty(&b->list, b->empty_text);
    ui_list_refresh(&b->list, b->rows.count);
}

/* 1 when another track plays than at the last call. */
static int playing_changed(BrowserUI *b) {
    int idx = b->hooks.playing ? b->hooks.playing(b->hooks.ctx) : -1;
    const MfTrackInfo *t = ui_lib_borrow(idx);
    const char *path = t ? t->path : "";
    if (!strcmp(path, b->playing_path)) return 0;
    snprintf(b->playing_path, sizeof(b->playing_path), "%s", path);
    return 1;
}

void browser_ui_tick(BrowserUI *b) {
    if (!b || !b->visible) return;
    browser_gpu_sync(b);
    page_top_tick(b);
    letters_tick(b);
    /* Rows made on demand read the library live: rebuild once it changed. */
    if (b->lazy_rows && ui_lib_generation() != b->lib_gen &&
        !ui_lib_scanning() && !ui_transition_busy()) {
        b->page.scroll_y = (int)lv_obj_get_scroll_y(b->host);
        build_page(b);
    }
    unsigned version = cover_thumbs_version();
    int playing = playing_changed(b);
    if (version == b->cover_version && !playing) return;
    b->cover_version = version;
    /* Only what the rows show changed; rebinding the visible ones is the
     * cheapest way to apply it. */
    if (playing && b->gpu_active) gpu_browser_invalidate();
    ui_list_invalidate(&b->list);
    refresh_list(b);
}

static void scroll_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b) return;
    refresh_list(b);
    letters_scrolled(b);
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
    case BP_LIB_TRACKS: return TR(STR_BR_TRACKS);
    case BP_LIB_ALBUMS: return TR(STR_BR_ALBUMS);
    case BP_LIB_ARTISTS:
        return TR(b->page.album_artists ? STR_BR_ALBUM_ARTISTS : STR_BR_ARTISTS);
    case BP_LIB_HIRES: return "Hi-Res";
    case BP_LIB_HIRES_TRACKS: return TR(STR_BR_HIRES_ALL);
    case BP_LIB_HIRES_ALBUMS: return TR(STR_BR_HIRES_ALBUMS);
    case BP_LIB_HIRES_ARTISTS:
        return TR(b->page.album_artists ? STR_BR_HIRES_ALBUM_ARTISTS
                                        : STR_BR_HIRES_ARTISTS);
    case BP_LIB_ALBUM:
    case BP_LIB_ARTIST:
    case BP_LIB_HIRES_ALBUM:
    case BP_LIB_HIRES_ARTIST:
    case BP_LIB_ARTIST_TRACKS:
    case BP_LIB_HIRES_ARTIST_TRACKS: {
        static char title_buf[128];
        return i18n_localize(b->page.arg, title_buf, sizeof(title_buf));
    }
    case BP_FILES_ROOT: return TR(STR_BR_FILES);
    case BP_FILES_DIR: return ui_base_name(b->page.arg);
    default: return TR(STR_BR_BROWSE);
    }
}

/* Lists say how long they are; a collection says it beside its cover. */
static const char *page_sub(BrowserUI *b) {
    switch (b->page.type) {
    case BP_FILES_DIR: return b->page.arg;
    case BP_LIB_ALBUM:
    case BP_LIB_HIRES_ALBUM:   /* whose tracks the page is limited to */
        return album_artist_display(b->page.credit[0] ? b->page.credit
                                                      : b->page.arg2);
    case BP_M3U:
    case BP_LIB_TRACKS:
    case BP_LIB_ALBUMS:
    case BP_LIB_ARTISTS:
    case BP_LIB_HIRES_TRACKS:
    case BP_LIB_HIRES_ALBUMS:
    case BP_LIB_HIRES_ARTISTS:
        return b->section_text;
    case BP_LIB_ARTIST_TRACKS:
    case BP_LIB_HIRES_ARTIST_TRACKS:
        return TR(STR_BR_ALL_TRACKS);
    default: return "";
    }
}

void build_page(BrowserUI *b) {
    if (!b) return;
    /* The scene borrows the places of the rows. */
    browser_gpu_stop(b);
    b->lib_gen = ui_lib_generation();
    letters_close(b);
    about_close(b);
    playing_changed(b);
    browser_items_clear(b);
    b->section_text[0] = 0;
    b->empty_text[0] = 0;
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
            snprintf(count, sizeof(count), "%s", browser_count_text("%d", e->count));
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
    case BP_LIB_ARTISTS: build_lib_artists(b, 0); break;
    case BP_LIB_HIRES: build_lib_hires_root(b); break;
    case BP_LIB_HIRES_TRACKS: build_lib_hires_tracks(b); break;
    case BP_LIB_HIRES_ALBUMS: build_lib_hires_albums(b); break;
    case BP_LIB_HIRES_ARTISTS: build_lib_artists(b, 1); break;
    case BP_LIB_ALBUM: build_lib_filter(b, 1, 0); break;
    case BP_LIB_ARTIST: build_lib_artist_albums(b, 0); break;
    case BP_LIB_ARTIST_TRACKS: build_lib_filter(b, 0, 0); break;
    case BP_LIB_HIRES_ALBUM: build_lib_filter(b, 1, 1); break;
    case BP_LIB_HIRES_ARTIST: build_lib_artist_albums(b, 1); break;
    case BP_LIB_HIRES_ARTIST_TRACKS: build_lib_filter(b, 0, 1); break;
    case BP_FILES_ROOT: build_files_root(b); break;
    case BP_FILES_DIR: build_files_dir(b); break;
    default: set_empty(b, TR(STR_BR_EMPTY_NO_CONTENT)); break;
    }

    ui_header_set(b->title, b->subtitle, page_title(b), page_sub(b));
    browser_rows_build(b);
    page_top_built(b);
    UiRowMap map = browser_row_map(b);
    ui_list_set_rows(&b->list, b->top.height, &map);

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
    letters_page_built(b);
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
    letters_close(b);
    about_close(b);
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
    letters_close(b);
    /* The slide snapshots the current page, or the text about it, and
     * rebuilds the next one with LVGL; stop the GPU scene first so both have real row widgets. */
    browser_gpu_stop(b);
    if (!ui_transition_page(b->overlay, b->host, direction,
                            browser_build_cb, b, NULL, NULL))
        build_page(b);
}

static void back_cb(lv_event_t *e) {
    BrowserUI *b = (BrowserUI *)lv_event_get_user_data(e);
    if (!b || ui_transition_busy()) return;
    if (b->letters.open) {
        letters_close(b);
        return;
    }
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
    b->page.credit[0] = 0;
    b->page.scroll_y = 0;
    LOG_I("browser", "push page=%d depth=%d arg=%s arg2=%s\n",
            type, b->depth, b->page.arg, b->page.arg2);
}

static void page_push(BrowserUI *b, int type, const char *arg) {
    page_push2(b, type, arg, NULL);
}

void browser_open_album_artist(BrowserUI *b) {
    if (ui_transition_busy() || browser_lib_stale(b)) return;
    const int type = b->page.type == BP_LIB_HIRES_ALBUM ? BP_LIB_HIRES_ARTIST : BP_LIB_ARTIST;
    const BrowserPage *below = b->depth > 0 ? &b->stack[b->depth - 1] : NULL;
    char name[128];
    snprintf(name, sizeof(name), "%s", b->page.arg2);
    if (below && below->type == type && !strcmp(below->arg, name)) {
        b->page = b->stack[--b->depth];     /* the album was opened there */
        browser_transition(b, -1);
        return;
    }
    const int depth = b->depth;
    page_push(b, type, name);
    if (b->depth == depth) return;
    b->page.album_artists = 1;
    browser_transition(b, +1);
}

static const char *page_queue_label(BrowserUI *b) {
    switch (b->page.type) {
    case BP_LIB_ALBUM:
    case BP_LIB_ARTIST:
    case BP_LIB_HIRES_ALBUM:
    case BP_LIB_HIRES_ARTIST:
    case BP_LIB_ARTIST_TRACKS:
    case BP_LIB_HIRES_ARTIST_TRACKS: {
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

/* arg2 of an All Tracks origin; without it the list was sorted by title. */
#define BY_ALBUM "albums"

UiQueueOrigin current_origin(BrowserUI *b, int item) {
    UiQueueOrigin o;
    memset(&o, 0, sizeof(o));
    o.scroll_y = (int)lv_obj_get_scroll_y(b->host);
    o.parent_scroll_y = b->depth > 0 ? b->stack[b->depth - 1].scroll_y : 0;
    browser_trail_save(b, o.trail, sizeof(o.trail));
    o.focus = item;
    int parent = b->depth > 0 ? b->stack[b->depth - 1].type : BP_LIB_ROOT;
    if (parent == BP_LIB_ARTIST || parent == BP_LIB_HIRES_ARTIST ||
        parent == BP_LIB_ARTIST_TRACKS || parent == BP_LIB_HIRES_ARTIST_TRACKS) {
        browser_origin_pack_artist(b, &o);
        return o;
    }
    /* An album opened from All Tracks is reopened below the album list. */
    if (parent == BP_LIB_TRACKS || parent == BP_LIB_HIRES_TRACKS) {
        o.parent_scroll_y = 0;
        o.trail[0] = 0;
    }
    switch (b->page.type) {
    case BP_LIB_TRACKS:
        o.kind = UI_QUEUE_ORIGIN_LIB_TRACKS;
        if (!b->tracks_by_title) snprintf(o.arg2, sizeof(o.arg2), BY_ALBUM);
        break;
    case BP_LIB_ALBUM:
        o.kind = UI_QUEUE_ORIGIN_LIB_ALBUM;
        snprintf(o.arg, sizeof(o.arg), "%s", b->page.arg);
        snprintf(o.arg2, sizeof(o.arg2), "%s", b->page.arg2);
        break;
    case BP_LIB_HIRES_TRACKS:
        o.kind = UI_QUEUE_ORIGIN_LIB_HIRES_TRACKS;
        if (!b->tracks_by_title) snprintf(o.arg2, sizeof(o.arg2), BY_ALBUM);
        break;
    case BP_LIB_HIRES_ALBUM:
        o.kind = UI_QUEUE_ORIGIN_LIB_HIRES_ALBUM;
        snprintf(o.arg, sizeof(o.arg), "%s", b->page.arg);
        snprintf(o.arg2, sizeof(o.arg2), "%s", b->page.arg2);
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
    int start = clicked;
    int n = browser_full_track_queue(b);
    if (n <= 0 && !b->lazy_rows)
        n = browser_queue_from_items(b->items, b->item_count, clicked,
                                     from_paths, b->queue_buf,
                                     UI_LIB_MAX_TRACKS, &start);
    if (n <= 0) return 0;
    UiQueueOrigin origin = current_origin(b, clicked);
    return b->hooks.set_queue(b->hooks.ctx, b->queue_buf, n, start,
                              page_queue_label(b), &origin) > 0;
}

static int start_queue(BrowserUI *b, int n, int shuffled) {
    UiQueueOrigin origin = current_origin(b, 0);
    origin.scroll_y = b->page.scroll_y;
    const char *label = page_queue_label(b);
    if (n <= 0) return 0;
    if (shuffled)
        return b->hooks.set_queue_shuffled &&
               b->hooks.set_queue_shuffled(b->hooks.ctx, b->queue_buf, n, label,
                                           &origin) > 0;
    return b->hooks.set_queue &&
           b->hooks.set_queue(b->hooks.ctx, b->queue_buf, n, 0, label,
                              &origin) > 0;
}

/* The queue belongs to another page than the one on screen: the track list
 * below the library menu or an artist, or one album of a longer list. */
static int play_as(BrowserUI *b, BrowserPage page, int below, int n,
                   int shuffled) {
    BrowserPage here = b->page;
    if (below && b->depth >= B_STACK_MAX) return 0;
    if (below) {
        b->page.scroll_y = (int)lv_obj_get_scroll_y(b->host);
        b->stack[b->depth++] = b->page;
    }
    page.scroll_y = 0;
    b->page = page;
    int ok = start_queue(b, n, shuffled);
    if (below) b->depth--;
    b->page = here;
    return ok;
}

static int play_whole_page(BrowserUI *b, int shuffled) {
    BrowserPage page = b->page;
    int type = page.type;
    if (type == BP_LIB_ROOT || type == BP_LIB_HIRES || browser_page_is_artist(b)) {
        int n = browser_tracks_below(b, b->queue_buf, UI_LIB_MAX_TRACKS);
        page.type = type == BP_LIB_ROOT    ? BP_LIB_TRACKS
                    : type == BP_LIB_HIRES ? BP_LIB_HIRES_TRACKS
                    : type == BP_LIB_ARTIST ? BP_LIB_ARTIST_TRACKS
                                            : BP_LIB_HIRES_ARTIST_TRACKS;
        return play_as(b, page, 1, n, shuffled);
    }
    int n = browser_full_track_queue(b);
    if (n <= 0 && !b->lazy_rows)
        n = browser_queue_all_from_items(b->items, b->item_count,
                                         type == BP_FILES_DIR, b->queue_buf,
                                         UI_LIB_MAX_TRACKS);
    b->page.scroll_y = (int)lv_obj_get_scroll_y(b->host);
    return start_queue(b, n, shuffled);
}

void browser_play_page(BrowserUI *b, int shuffled) {
    if (ui_transition_busy() || browser_lib_stale(b)) return;
    if (play_whole_page(b, shuffled)) browser_ui_close(b);
    else browser_toast(b, TR(STR_BR_TOAST_NO_PLAYABLE));
}

/* ---- the album above a group of tracks ------------------------------- */

static BrowserPage album_page(BrowserUI *b, const MfTrackInfo *t) {
    int type = b->page.type;
    int hires = type == BP_LIB_HIRES_TRACKS || type == BP_LIB_HIRES_ARTIST_TRACKS;
    BrowserPage p = { .type = hires ? BP_LIB_HIRES_ALBUM : BP_LIB_ALBUM,
                      .album_artists = b->page.album_artists };
    snprintf(p.arg, sizeof(p.arg), "%s", album_name(t));
    snprintf(p.arg2, sizeof(p.arg2), "%s", album_artist_name(t));
    if (!browser_page_is_all_tracks(b) && !p.album_artists)
        snprintf(p.credit, sizeof(p.credit), "%.127s", b->page.arg);
    return p;
}

static int pressed_play(lv_event_t *e) {
    lv_indev_t *dev = lv_indev_active();
    lv_point_t p;
    lv_area_t a;
    if (!dev) return 0;
    lv_indev_get_point(dev, &p);
    lv_obj_get_coords(lv_event_get_current_target_obj(e), &a);
    BrowserUI *b = lv_event_get_user_data(e);
    return p.x >= a.x1 + ui_sz(b->row_w - UI_LROW_PLAY_W);
}

static void album_tapped(BrowserUI *b, lv_event_t *e, int item, int count) {
    if (browser_lib_stale(b)) return;
    int idx = browser_item(b, item)->index;
    const MfTrackInfo *t = ui_lib_borrow(idx);
    if (!t) return;
    BrowserPage page = album_page(b, t);
    if (!pressed_play(e)) {
        page_push2(b, page.type, page.arg, page.arg2);
        snprintf(b->page.credit, sizeof(b->page.credit), "%s", page.credit);
        browser_transition(b, +1);
        return;
    }
    int n = 0;
    while (n < count) {
        b->queue_buf[n] = browser_item(b, item + n)->index;
        n++;
    }
    if (play_as(b, page, 0, n, 0)) browser_ui_close(b);
    else browser_toast(b, TR(STR_BR_TOAST_CANNOT_PLAY));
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
    if (ui_transition_busy()) return;
    int row = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    int count, album = browser_row_album(b, row, &count);
    if (album >= 0) {
        album_tapped(b, e, album, count);
        return;
    }
    if (browser_row_letter(b, row) >= 0) {
        letters_open(b);
        return;
    }
    int item = browser_row_item(b, row);
    if (item < 0) return;
    BrowserItem *it = browser_item(b, item);
    LOG_I("browser", "row page=%d item=%d type=%d idx=%d\n",
            b->page.type, item, it->type, it->index);

    /* The library root's rows reuse IT_DIR as a page selector. */
    if (b->page.type == BP_LIB_ROOT) {
        int which = it->index;
        if (which == 1) page_push(b, BP_LIB_ALBUMS, NULL);
        else if (which == 2 || which == 4) page_push(b, BP_LIB_ARTISTS, NULL);
        else if (which == 3) page_push(b, BP_LIB_HIRES, NULL);
        else page_push(b, BP_LIB_TRACKS, NULL);
        b->page.album_artists = which == 4;
        browser_transition(b, +1);
        return;
    }
    if (b->page.type == BP_LIB_HIRES) {
        int which = it->index;
        if (which == 1) page_push(b, BP_LIB_HIRES_ALBUMS, NULL);
        else if (which == 2 || which == 4)
            page_push(b, BP_LIB_HIRES_ARTISTS, NULL);
        else page_push(b, BP_LIB_HIRES_TRACKS, NULL);
        b->page.album_artists = which == 4;
        browser_transition(b, +1);
        return;
    }

    switch (it->type) {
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
    case IT_ALBUM: {
        int from = b->page.type;
        page_push2(b, from == BP_LIB_HIRES_ALBUMS || from == BP_LIB_HIRES_ARTIST
                          ? BP_LIB_HIRES_ALBUM : BP_LIB_ALBUM,
                   it->arg, it->arg2);
        if ((from == BP_LIB_ARTIST || from == BP_LIB_HIRES_ARTIST) &&
            !b->page.album_artists)
            snprintf(b->page.credit, sizeof(b->page.credit), "%.127s",
                     b->stack[b->depth - 1].arg);
        browser_transition(b, +1);
        break;
    }
    case IT_ARTIST:
        page_push2(b, b->page.type == BP_LIB_HIRES_ARTISTS
                          ? BP_LIB_HIRES_ARTIST : BP_LIB_ARTIST,
                   it->arg, it->arg2);
        browser_transition(b, +1);
        break;
    case IT_ARTIST_TRACKS:
        page_push2(b, b->page.type == BP_LIB_HIRES_ARTIST
                          ? BP_LIB_HIRES_ARTIST_TRACKS : BP_LIB_ARTIST_TRACKS,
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
    int item = browser_row_item(b, (int)(intptr_t)lv_obj_get_user_data(
                                       lv_event_get_current_target_obj(e)));
    if (item < 0) return;
    BrowserItem *it = browser_item(b, item);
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
        if (!strcmp(page, "artists") || !strcmp(page, "library-artists") ||
            !strcmp(page, "album-artists") || !strcmp(page, "library-album-artists"))
            return BP_LIB_ARTISTS;
        if (!strcmp(page, "hires")) return BP_LIB_HIRES;
        if (!strcmp(page, "hires-tracks")) return BP_LIB_HIRES_TRACKS;
        if (!strcmp(page, "hires-albums")) return BP_LIB_HIRES_ALBUMS;
        if (!strcmp(page, "hires-artists") || !strcmp(page, "hires-album-artists"))
            return BP_LIB_HIRES_ARTISTS;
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
    b->page = (BrowserPage){ .type = type };
    snprintf(b->page.arg, sizeof(b->page.arg), "%s", arg);
    b->page.album_artists = (type == BP_LIB_ARTISTS || type == BP_LIB_HIRES_ARTISTS) &&
                            strstr(page, "album-artists") != NULL;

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
    b->page = (BrowserPage){ .type = BP_M3U, .scroll_y = origin->scroll_y };

    switch (origin->kind) {
    case UI_QUEUE_ORIGIN_LIB_TRACKS:
        b->page.type = BP_LIB_TRACKS;
        b->tracks_by_title = strcmp(origin->arg2, BY_ALBUM) != 0;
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
    case UI_QUEUE_ORIGIN_LIB_HIRES_ARTIST:
        browser_origin_open_artist(b, origin);
        break;
    case UI_QUEUE_ORIGIN_LIB_HIRES_TRACKS:
        b->page.type = BP_LIB_HIRES_TRACKS;
        b->tracks_by_title = strcmp(origin->arg2, BY_ALBUM) != 0;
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
            b->stack[b->depth++] = (BrowserPage){BP_FILES_DIR, "", 0};
            snprintf(b->stack[b->depth - 1].arg,
                     sizeof(b->stack[b->depth - 1].arg), "%s", root);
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
    browser_trail_apply(b, origin->trail);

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
    letters_close(b);
    about_close(b);
    browser_gpu_stop(b);
    b->visible = 0;
    ui_set_hidden(b->overlay, 1);
    LOG_I("browser", "close\n");
    if (b->hooks.on_close) b->hooks.on_close(b->hooks.ctx);
}

void browser_ui_set_tracks_view(BrowserUI *b, int by_title) {
    if (b) b->tracks_by_title = by_title;
}

int browser_ui_is_open(const BrowserUI *b) {
    return b && b->visible;
}

void browser_ui_destroy(BrowserUI *b) {
    if (!b) return;
    folder_sheet_close(b);
    m3u_menu_close(b);
    browser_gpu_stop(b);
    letters_destroy(b);
    if (b->textpad) {
        ui_textpad_destroy(b->textpad);
        b->textpad = NULL;
    }
    for (int i = 0; i <= B_POOL; i++) cover_thumb_clear(&b->pool[i].cover);
    page_top_destroy(b);
    browser_rows_free(b);
    if (b->overlay) lv_obj_delete(b->overlay);
    free(b);
}
