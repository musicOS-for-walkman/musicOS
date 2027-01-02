/* page_playlist.c - see page_playlist.h. */
#include "frontends/lvgl/page/playlist.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "frontends/lvgl/ui/cover_thumbs.h"
#include "frontends/lvgl/ui/ui_list.h"
#include "frontends/lvgl/ui/ui_list_row.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/ui/ui_library.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/app/display_lvgl.h"
#include "frontends/lvgl/ui/gpu_scene.h"
#include "frontends/lvgl/ui/gpu_browser.h"
#include "frontends/lvgl/ui/overlay_tex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROW_H UI_ROW_M

struct PlaylistView {
    lv_obj_t *overlay;
    lv_obj_t *list;
    lv_obj_t *title;
    lv_obj_t *sub;
    lv_obj_t *close_btn;
    lv_obj_t *origin_btn;
    UiList list_pool;   /* windowed rows (ui_list.c) */

    UiListRowView pool[PLAYLIST_POOL];
    char pool_path[PLAYLIST_POOL][512];   /* path shown when the row bound */
    int pool_row[PLAYLIST_POOL];          /* queue position bound to the row */

    int rows;       /* queue length at the last bind */
    int updating;   /* re-entry guard: binding must not re-enter itself */
    uint32_t last_refresh;
    unsigned cover_version;  /* last thumbnail completion seen */

    const UiFonts *fonts;
    PlaylistHooks hooks;
    int gpu;                 /* hardware accel enabled by display settings */
    int gpu_active;
    int gpu_failed;
    int modal;              /* LVGL sheet owns the screen */
    uint32_t suppress_click;/* long-press must not also play/close */
};

/* ------------------------------------------------------------------ */
/* row binding                                                         */
/* ------------------------------------------------------------------ */

static void refresh_view(PlaylistView *v, int force);

static void update_sub(PlaylistView *v) {
    int n = v->hooks.count ? v->hooks.count(v->hooks.ctx) : 0;
    const char *label = v->hooks.label ? v->hooks.label(v->hooks.ctx) : NULL;
    char lloc[128];
    if (!label || !label[0])
        label = (v->hooks.is_custom && v->hooks.is_custom(v->hooks.ctx))
                    ? TR(STR_PAGE_QUEUE) : TR(STR_PAGE_LIBRARY);
    else
        label = i18n_localize(label, lloc, sizeof(lloc));
    char sub[256];
    snprintf(sub, sizeof(sub), TR(STR_PAGE_PLAYLIST_SUB_FMT), label, n);
    ui_header_set(v->title, v->sub, TR(STR_PAGE_NOW_PLAYING), sub);
    if (v->origin_btn) {
        int has = v->hooks.has_origin && v->hooks.has_origin(v->hooks.ctx);
        ui_set_hidden(v->origin_btn, !has);
    }
}

static void playlist_build_row(UiList *l, int slot, lv_obj_t *row) {
    PlaylistView *v = l->p.row_ctx;
    ui_list_row_create(&v->pool[slot], row, v->fonts);
}

static const MfTrackInfo *track_at(PlaylistView *v, int j) {
    return ui_lib_borrow(v->hooks.track_at ? v->hooks.track_at(v->hooks.ctx, j)
                                           : -1);
}

/* What queue row `j` looks like, for LVGL and for the GPU scene. */
static void playlist_row(void *ctx, int j, UiListRow *out) {
    PlaylistView *v = (PlaylistView *)ctx;
    const MfTrackInfo *t = track_at(v, j);
    int cur = v->hooks.position ? v->hooks.position(v->hooks.ctx) : 0;
    memset(out, 0, sizeof(*out));
    out->kind = UI_LROW_MEDIA_S;
    out->w = UI_SCREEN_W;
    out->playing = j == cur;
    out->passed = j < cur;
    if (!t) return;
    char artist[128];
    snprintf(out->title, sizeof(out->title), "%s", ui_lib_title(t));
    snprintf(out->sub, sizeof(out->sub), "%s",
             i18n_localize(t->artist, artist, sizeof(artist)));
    int dur = (int)(t->duration_ms / 1000);
    snprintf(out->value, sizeof(out->value), "%d:%02d", dur / 60, dur % 60);
    snprintf(out->cover, sizeof(out->cover), "%s", t->cover);
    snprintf(out->track, sizeof(out->track), "%s", t->path);
    if (t->album[0])
        cover_thumb_album_key(out->group, sizeof(out->group),
                              t->album_artist[0] ? t->album_artist : t->artist,
                              t->album);
}

static void playlist_bind_row(UiList *l, int slot, int j) {
    PlaylistView *v = l->p.row_ctx;
    const MfTrackInfo *t = track_at(v, j);
    lv_obj_t *row = l->rows[slot];
    if (!t) {
        cover_thumb_clear(&v->pool[slot].cover);
        ui_set_hidden(row, 1);
        lv_obj_set_user_data(row, (void *)(intptr_t)-1);
        return;
    }
    snprintf(v->pool_path[slot], sizeof(v->pool_path[slot]), "%s", t->path);
    v->pool_row[slot] = j;
    lv_obj_set_user_data(row, (void *)(intptr_t)slot);
    /* Under the GPU scene the row's children are hidden and the texture
     * carries the visuals, so only the hit box has to stay correct.  This is
     * what lets scroll_cb rebind the window cheaply. */
    if (v->gpu_active) return;
    static UiListRow r;
    playlist_row(v, j, &r);
    ui_list_row_bind(&v->pool[slot], &r, v->fonts);
}

static void refresh_view(PlaylistView *v, int force) {
    if (!v || !v->list || v->updating) return;
    v->updating = 1;
    if (v->hooks.sync) v->hooks.sync(v->hooks.ctx);
    int n = v->hooks.count ? v->hooks.count(v->hooks.ctx) : 0;
    v->rows = n;
    if (v->gpu_active) gpu_browser_set_count(n);
    if (force) ui_list_invalidate(&v->list_pool);
    ui_list_refresh(&v->list_pool, n);
    v->updating = 0;
}

/* ---- GPU row textures -------------------------------------------------- */

static int playlist_gpu_pressed(void *ctx) {
    return ui_list_pressed(&((PlaylistView *)ctx)->list_pool);
}

static void playlist_gpu_rows_show(PlaylistView *v, int show) {
    if (!v) return;
    for (int i = 0; i < PLAYLIST_POOL; i++) {
        lv_obj_t *row = v->list_pool.rows[i];
        uint32_t n = lv_obj_get_child_count(row);
        for (uint32_t k = 0; k < n; k++)
            ui_set_hidden(lv_obj_get_child(row, k), !show);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    }
}

static void playlist_gpu_start(PlaylistView *v) {
    if (!v || !v->gpu || v->gpu_active || v->gpu_failed || !v->list || v->modal)
        return;
    if (!playlist_view_is_open(v) || ui_transition_busy()) return;
    int n = v->hooks.count ? v->hooks.count(v->hooks.ctx) : 0;
    if (n <= 0) return;
    lv_area_t a;
    lv_obj_get_coords(v->list, &a);
    int hdr_h = a.y1;
    if (hdr_h < 0) hdr_h = 0;
    if (hdr_h > UI_SCREEN_H) hdr_h = UI_SCREEN_H;
    const uint8_t *fb = display_fb();
    uint8_t *hdr = malloc((size_t)UI_SCREEN_W * 4 * (size_t)hdr_h);
    if (!fb || !hdr) { free(hdr); return; }
    memcpy(hdr, fb, (size_t)UI_SCREEN_W * 4 * (size_t)hdr_h);

    GpuBrowserSrc src = {
        .host = v->list,
        .map = { .count = n, .row_h = ROW_H },
        .row = playlist_row,
        .pressed = playlist_gpu_pressed,
        .ctx = v,
    };
    if (gpu_scene_claim(GPU_SCENE_PLAYLIST) != 0) {
        free(hdr);
        return;
    }
    int rc = gpu_browser_open(&src, v->fonts, hdr, hdr_h);
    free(hdr);
    if (rc != 0) {
        gpu_scene_release(GPU_SCENE_PLAYLIST);
        v->gpu_failed = 1;
        return;
    }
    display_set_gpu_render(1);
    v->gpu_active = 1;
    playlist_gpu_rows_show(v, 0);
}

static void playlist_gpu_stop(PlaylistView *v) {
    if (!v || !v->gpu_active) return;
    gpu_browser_close();
    display_set_gpu_render(0);
    gpu_scene_release(GPU_SCENE_PLAYLIST);
    v->gpu_active = 0;
    playlist_gpu_rows_show(v, 1);
    refresh_view(v, 1);
    display_force_redraw();
}

void playlist_view_gpu_poll(PlaylistView *v, double now_ms) {
    (void)now_ms;
    if (!v) return;
    /* Same suspend/resume rule as the browser scene: the context (and with it
     * every GL name) was replaced, so hand the surface back and re-open. */
    if (v->gpu_active && gpu_browser_context_stale()) playlist_gpu_stop(v);
    if (!playlist_view_is_open(v) || ui_transition_busy() || v->modal) {
        if (v->gpu_active) playlist_gpu_stop(v);
        return;
    }
    playlist_gpu_start(v);
}

int playlist_view_gpu_active(const PlaylistView *v) {
    return v && v->gpu_active;
}

void playlist_view_set_modal(PlaylistView *v, int on) {
    if (!v) return;
    v->modal = on ? 1 : 0;
    if (v->modal && v->gpu_active) playlist_gpu_stop(v);
}

void playlist_view_set_gpu(PlaylistView *v, int on) {
    if (!v) return;
    int want = on ? 1 : 0;
    if (want && !v->gpu) v->gpu_failed = 0; /* allow a retry after a failure */
    v->gpu = want;
    if (!want && v->gpu_active) playlist_gpu_stop(v);
}

int playlist_view_gpu_frame(PlaylistView *v, double now_ms) {
    if (!v || !v->gpu_active) return 0;
    /* The queue scene predates the shared overlay pass; without this, the
     * volume popover/toast kept drawing a stale snapshot (or nothing on the
     * first open) while their LVGL objects still consumed input. */
    overlay_tex_update(now_ms);
    /* The status bar is part of the captured header strip.  Refresh it once
     * per second so the clock/battery do not freeze while the queue is open;
     * only the top strip is uploaded, not the row atlas. */
    static double last_hdr;
    static unsigned last_statusbar_ver;
    if (v->hooks.statusbar_version) {
        unsigned ver = v->hooks.statusbar_version(v->hooks.ctx);
        if (ver != last_statusbar_ver) {
            last_statusbar_ver = ver;
            last_hdr = 0;
        }
    }
    if (last_hdr == 0 || now_ms - last_hdr >= 1000.0) {
        last_hdr = now_ms;
        if (display_lv()) {
            overlay_tex_hide(1);
            /* Only the strip: the rows below are the scene's. */
            lv_area_t a;
            lv_obj_get_coords(v->list, &a);
            a.y2 = a.y1 - 1;
            a.y1 = 0;
            lv_obj_invalidate_area(lv_screen_active(), &a);
            lv_refr_now(display_lv());
            gpu_browser_refresh_header(display_fb());
            overlay_tex_hide(0);
        }
    }
    return gpu_browser_frame(now_ms);
}

static void scroll_cb(lv_event_t *e) {
    PlaylistView *v = (PlaylistView *)lv_event_get_user_data(e);
    /* The GPU scene moves row textures with the scroll offset, but the LVGL
     * row widgets are the hit targets: skipping this left them bounding the
     * first window, so every row past the pool was unclickable and long-press
     * opened the wrong track (2026-11-24 review GPU-01).  ui_list_refresh()
     * already returns early when the visible window did not move, and
     * bind_row() skips the hidden visuals while the GPU scene is active, so
     * the per-frame cost is the window arithmetic only. */
    refresh_view(v, 0);
}

static void close_cb(lv_event_t *e) {
    (void)e;
    LOG_I("ui", "playlist close\n");
    playlist_view_close((PlaylistView *)lv_event_get_user_data(e));
}

static void origin_cb(lv_event_t *e) {
    PlaylistView *v = (PlaylistView *)lv_event_get_user_data(e);
    if (v && v->hooks.jump_origin) v->hooks.jump_origin(v->hooks.ctx);
}

static void row_cb(lv_event_t *e) {
    PlaylistView *v = (PlaylistView *)lv_event_get_user_data(e);
    if (!v) return;
    if (v->suppress_click && lv_tick_elaps(v->suppress_click) < 800) {
        v->suppress_click = 0;
        return;
    }
    v->suppress_click = 0;
    int slot = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    int idx = slot >= 0 && slot < PLAYLIST_POOL
                  ? ui_lib_find_path(v->pool_path[slot]) : -1;
    if (idx < 0) return;   /* row no longer points at a library track */
    LOG_I("ui", "playlist row slot=%d idx=%d\n", slot, idx);
    playlist_view_close(v);
    if (v->hooks.play_track) v->hooks.play_track(v->hooks.ctx, v->pool_row[slot], idx);
}

static void row_long_cb(lv_event_t *e) {
    PlaylistView *v = (PlaylistView *)lv_event_get_user_data(e);
    if (!v) return;
    v->suppress_click = lv_tick_get();
    /* user_data is the pool slot; resolve the render-time path so a shuffled
     * queue or a rebind cannot open a different song. */
    int slot = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    int idx = slot >= 0 && slot < PLAYLIST_POOL
                  ? ui_lib_find_path(v->pool_path[slot]) : -1;
    if (idx >= 0 && v->hooks.track_info)
        v->hooks.track_info(v->hooks.ctx, idx);
}

static void scroll_to_current(PlaylistView *v) {
    int n = v->hooks.count ? v->hooks.count(v->hooks.ctx) : 0;
    int pos = v->hooks.position ? v->hooks.position(v->hooks.ctx) : 0;
    int view_h = ui_un(lv_obj_get_height(v->list));
    int y = pos * ROW_H - view_h / 2 + ROW_H / 2;
    int max_y = n * ROW_H - view_h;
    if (y < 0) y = 0;
    if (max_y > 0 && y > max_y) y = max_y;
    /* lv_obj_scroll_to_y() has no ui_sz() wrapper: pass physical pixels
     * explicitly or a 2x build scrolls half the distance (P1-06). */
    lv_obj_scroll_to_y(v->list, ui_sz(y), LV_ANIM_OFF);
}

/* ------------------------------------------------------------------ */
/* lifecycle                                                           */
/* ------------------------------------------------------------------ */

PlaylistView *playlist_view_create(lv_obj_t *parent, const UiFonts *fonts,
                                   const PlaylistHooks *hooks) {
    if (!parent || !fonts) return NULL;
    PlaylistView *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->fonts = fonts;
    if (hooks) v->hooks = *hooks;

    /* Child of the content layer, not the screen: the global status bar stays
     * visible (and interactive) while the playlist is open. Content clipping
     * makes that structural, not just a matter of the overlay's y position. */
    lv_obj_t *ov = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_BG, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_COVER, 0);
    /* Absorb presses on the header/background so they never reach the content
     * gesture handler below the opaque overlay. */
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(ov);
    v->overlay = ov;

    UiShellParams hp = {
        .title = TR(STR_PAGE_NOW_PLAYING),
        .fonts = fonts,
        .right_symbol = LV_SYMBOL_GPS,
        .back_cb = close_cb,
        .right_cb = origin_cb,
        .user = v,
    };
    UiHeader head;
    ui_header(&head, ov, &hp);
    v->title = head.title;
    v->sub = head.sub;
    v->close_btn = head.back;
    v->origin_btn = head.right;
    ui_set_hidden(v->origin_btn, 1);

    v->list = ui_obj_new(ov, 0, UI_HEADER_H, UI_SCREEN_W, UI_CONTENT_H - UI_HEADER_H);
    lv_obj_set_style_bg_opa(v->list, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(v->list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(v->list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(v->list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(v->list, scroll_cb, LV_EVENT_SCROLL, v);

    /* Fixed pool of row widgets reused for the visible slice. The spacer only
     * exists to give the scroll container the full library height. */
    UiListParams lp = {
        .row_h = ROW_H,
        .pool_size = PLAYLIST_POOL,
        .fonts = fonts,
        .row_cb = row_cb,
        .row_long_cb = row_long_cb,
        .row_ctx = v,
        .build_row = playlist_build_row,
        .bind_row = playlist_bind_row,
    };
    ui_list_create(&v->list_pool, v->list, &lp);
    v->rows = 0;
    v->gpu = 0;
    v->gpu_active = 0;
    v->gpu_failed = 0;
    ui_set_hidden(ov, 1);
    return v;
}

void playlist_view_open(PlaylistView *v) {
    if (!v || !v->overlay) return;
    if (v->hooks.sync) v->hooks.sync(v->hooks.ctx);
    int n = v->hooks.count ? v->hooks.count(v->hooks.ctx) : 0;
    if (n <= 0) return;
    int pos = v->hooks.position ? v->hooks.position(v->hooks.ctx) : 0;
    LOG_I("ui", "playlist open tracks=%d order_pos=%d\n", n, pos);
    update_sub(v);
    lv_obj_move_foreground(v->overlay);
    int was_hidden = lv_obj_has_flag(v->overlay, LV_OBJ_FLAG_HIDDEN);
    ui_set_hidden(v->overlay, 0);
    if (was_hidden && v->hooks.on_open) v->hooks.on_open(v->hooks.ctx);
    lv_obj_update_layout(v->list);
    ui_list_invalidate(&v->list_pool);
    v->gpu_failed = 0;
    v->last_refresh = lv_tick_get();
    refresh_view(v, 1);
    scroll_to_current(v);
    refresh_view(v, 1);
    v->cover_version = cover_thumbs_version();
    if (was_hidden) ui_transition_slide_in(v->overlay);
}

static void playlist_close_now(void *ctx) {
    PlaylistView *v = (PlaylistView *)ctx;
    if (!v || !v->overlay) return;
    ui_set_hidden(v->overlay, 1);
    v->rows = 0;
    if (v->hooks.on_close) v->hooks.on_close(v->hooks.ctx);
}

void playlist_view_close(PlaylistView *v) {
    if (!v || !v->overlay) return;
    if (lv_obj_has_flag(v->overlay, LV_OBJ_FLAG_HIDDEN)) return;
    playlist_gpu_stop(v);
    if (!ui_transition_close(v->overlay, playlist_close_now, v))
        playlist_close_now(v);
}

int playlist_view_is_open(const PlaylistView *v) {
    if (!v || !v->overlay) return 0;
    return !lv_obj_has_flag(v->overlay, LV_OBJ_FLAG_HIDDEN);
}

void playlist_view_refresh(PlaylistView *v) {
    if (!v || !v->overlay) return;
    if (lv_obj_has_flag(v->overlay, LV_OBJ_FLAG_HIDDEN)) return;
    if (v->gpu_active) gpu_browser_invalidate();
    int scroll_y = (int)lv_obj_get_scroll_y(v->list);
    refresh_view(v, 1);
    lv_obj_scroll_to_y(v->list, scroll_y, LV_ANIM_OFF);
    v->last_refresh = lv_tick_get();
}

void playlist_view_tick(PlaylistView *v) {
    if (!playlist_view_is_open(v)) return;
    unsigned version = cover_thumbs_version();
    if (version == v->cover_version) return;
    v->cover_version = version;
    if (v->gpu_active) gpu_browser_invalidate();
    refresh_view(v, 1);
}

void playlist_view_library_changed(PlaylistView *v) {
    if (!v || !playlist_view_is_open(v)) return;
    if (v->gpu_active) gpu_browser_invalidate();
    refresh_view(v, 1);
    scroll_to_current(v);
    refresh_view(v, 1);
    update_sub(v);
    v->last_refresh = lv_tick_get();
}

void playlist_view_poll_library(PlaylistView *v) {
    if (!playlist_view_is_open(v)) return;
    if (lv_tick_elaps(v->last_refresh) < 10000) return;
    int n = v->hooks.count ? v->hooks.count(v->hooks.ctx) : 0;
    LOG_I("ui", "playlist refresh count=%d\n", n);
    if (v->gpu_active) gpu_browser_invalidate();
    refresh_view(v, 1);
    update_sub(v);
    v->last_refresh = lv_tick_get();
}

void playlist_view_destroy(PlaylistView *v) {
    if (!v) return;
    playlist_gpu_stop(v);
    for (int i = 0; i < PLAYLIST_POOL; i++) cover_thumb_clear(&v->pool[i].cover);
    /* The overlay is a child of the content layer, which ui.c deletes. */
    free(v);
}
