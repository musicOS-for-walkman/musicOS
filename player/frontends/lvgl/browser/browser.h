#ifndef PLAYER_BROWSER_H
#define PLAYER_BROWSER_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_queue_origin.h"
#include "musicos_frontend/mf_library.h"

/* Full-content m3u / library / file browsers.
 *
 * Like SettingsUI, the overlay is a child of the player's content layer so the
 * global status bar remains visible and interactive.  The three modes share
 * one page-stack and one row style; only the data source differs.
 */

typedef struct BrowserUI BrowserUI;


typedef struct {
    void (*on_open)(void *ctx);
    void (*on_close)(void *ctx);
    void (*on_toast)(void *ctx, const char *text);

    /* Replace the play queue with the caller's rows and start at
     * indices[start], whose queue position is `start`.  `label` names the
     * temporary playlist (album, artist, folder, m3u) and may be NULL/empty.
     * `origin` records the page/scroll to reopen from the now-playing header.
     * Return 1 when the queue was accepted. */
    int (*set_queue)(void *ctx, const int *indices, int count, int start,
                     const char *label, const UiQueueOrigin *origin);

    /* Start random playback of every playable row on the page: replace the
     * queue with `indices`, switch to random mode, and let the player choose
     * the first track.  `label` and `origin` follow set_queue(). */
    int (*set_queue_shuffled)(void *ctx, const int *indices, int count,
                              const char *label, const UiQueueOrigin *origin);

    /* Long-press a track row: open the song-info sheet for this library
     * index.  The browser stays open underneath. */
    void (*on_track_info)(void *ctx, int library_index);

    /* Library index of the track that plays, or -1. */
    int (*playing)(void *ctx);
    /* The user chose how All Tracks is sorted: by title, or 0 = by album. */
    void (*on_tracks_view)(void *ctx, int by_title);

    /* Status-bar / shell actions the GPU header strip and its debug env hooks
     * need.  They are injected here instead of calling player_ui_*() from
     * browser.c: that reverse symbol edge let the browser link straight into
     * the player shell with no header in between (arch-check A9).  Any of
     * them may be NULL; the browser then skips that action. */
    lv_obj_t *(*statusbar_obj)(void *ctx);
    /* Monotonic status-bar generation; the header strip recaptures when it
     * changes.  Injected here so browser.c never includes ui/ui.h. */
    unsigned (*statusbar_version)(void *ctx);
    int (*status_animating)(void *ctx);
    void (*volume_pop_open)(void *ctx);
    void (*toast_test)(void *ctx);
    void (*power_test)(void *ctx);
    void (*rescan_test)(void *ctx);

    void *ctx;
} BrowserHooks;

/* kind: "m3u", "library", "files".  page is a direct page name used by
 * --dump and the main menu ("root", "tracks", "albums", "artists",
 * "album-artists", "internal", "sd"). */
BrowserUI *browser_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                             const BrowserHooks *hooks);
void browser_ui_open(BrowserUI *b, const char *kind, const char *page);
/* Reopen the exact page/scroll that created the current temporary queue. */
int  browser_ui_open_origin(BrowserUI *b, const UiQueueOrigin *origin);
/* Open the file browser at the parent directory of `file_path`. */
void browser_ui_open_file_dir(BrowserUI *b, const char *file_path);
void browser_ui_close(BrowserUI *b);
/* The artist an album is listed under: album artist, else track artist. */
const char *album_artist_name(const MfTrackInfo *t);
int  browser_ui_is_open(const BrowserUI *b);
/* The saved choice; takes effect when a page is opened. */
void browser_ui_set_tracks_view(BrowserUI *b, int by_title);
/* From the 100 ms UI tick: rebind visible rows when a cover thumbnail lands. */
void browser_ui_tick(BrowserUI *b);
/* Scan/DB refresh: rebuild the m3u root and open playlist pages in place. */
void browser_ui_playlist_index_changed(BrowserUI *b);
void browser_ui_destroy(BrowserUI *b);
/* Test pages: "album", "artist", "album-text", "artist-text". */
void browser_ui_debug_about(BrowserUI *b, const char *what);

/* GPU row textures for the library tracks page (device only).  LVGL keeps
 * the scroll container and invisible hit rows; the scene paints the rows. */
void browser_ui_set_gpu(BrowserUI *b, int on);
/* Stop the GPU row scene while an LVGL modal (song-info sheet, playlist
 * drawer) owns the screen, and let the poll restart it when the modal
 * closes.  Safe to call every frame. */
void browser_ui_set_modal(BrowserUI *b, int on);
int  browser_ui_gpu_active(const BrowserUI *b);
int  browser_ui_gpu_frame(BrowserUI *b, double now_ms);
/* Cheap per-loop check that starts/stops the scene as pages/visibility move. */
void browser_ui_gpu_poll(BrowserUI *b);

/* The sheet scene died with its EGL context (mem resume): drop the cached
 * "sheet is on GPU" flag so the owner rebuilds it on the next open instead of
 * painting into a dead surface (2026-11-26 review P2-04). */
void browser_ui_sheet_gpu_abandoned(BrowserUI *b);

#endif
