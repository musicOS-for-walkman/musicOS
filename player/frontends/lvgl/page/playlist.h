/* page_playlist.h - the full-screen queue / Now Playing list.
 *
 * Second per-page slice of the PlayerUI split.  The view owns its overlay, its
 * 12-row recycle pool and its scroll position; the queue itself (order[],
 * order_pos, whether it came from an m3u) stays with the player, because
 * next/prev/shuffle all operate on it.
 *
 * The row -> track mapping goes through PlaylistHooks so the view never
 * reaches into PlayerUI.
 */
#ifndef PLAYER_PAGE_PLAYLIST_H
#define PLAYER_PAGE_PLAYLIST_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

#define PLAYLIST_POOL 12

typedef struct PlaylistView PlaylistView;

typedef struct {
    /* Rebuild the queue if the library changed (ui.c: library_sync_order). */
    void (*sync)(void *ctx);
    /* Queue length and the row of the track that is playing. */
    int (*count)(void *ctx);
    int (*position)(void *ctx);
    /* Library index shown at `row`, or -1. */
    int (*track_at)(void *ctx, int row);
    /* 1 when the queue came from an m3u or a browsed album/artist/folder. */
    int (*is_custom)(void *ctx);
    /* Optional display name of a temporary playlist (album/artist/folder/m3u);
     * NULL or empty falls back to 队列 / 音乐库. */
    const char *(*label)(void *ctx);
    /* 1 when the queue has a source page; shows the header jump button. */
    int (*has_origin)(void *ctx);
    /* Jump back to the source page/scroll (the hook closes this view). */
    void (*jump_origin)(void *ctx);
    /* Row was tapped: start playing that library index. */
    void (*play_track)(void *ctx, int queue_row, int library_index);
    /* Row was long-pressed: open the song-info sheet for that index. */
    void (*track_info)(void *ctx, int library_index);
    /* Status-bar generation; the captured header strip refreshes when it
     * changes.  Kept as a hook so the view never includes ui/ui.h. */
    unsigned (*statusbar_version)(void *ctx);
    /* Page-depth bookkeeping in ui.c. */
    void (*on_open)(void *ctx);
    void (*on_close)(void *ctx);
    void *ctx;
} PlaylistHooks;

/* `parent` is the content layer: the global status bar stays visible. */
PlaylistView *playlist_view_create(lv_obj_t *parent, const UiFonts *fonts,
                                   const PlaylistHooks *hooks);

void playlist_view_open(PlaylistView *v);
void playlist_view_close(PlaylistView *v);
int  playlist_view_is_open(const PlaylistView *v);

/* GPU atlas path for the queue rows.  Call from the main GPU poll:
 * starts after the slide-in, stops before the close transition. */
void playlist_view_gpu_poll(PlaylistView *v, double now_ms);
int  playlist_view_gpu_active(const PlaylistView *v);
int  playlist_view_gpu_frame(PlaylistView *v, double now_ms);
/* Hardware-acceleration switch from the display settings.  Off stops a running
 * scene and falls back to LVGL rows; on retries after a failed init. */
void playlist_view_set_gpu(PlaylistView *v, int on);
/* Stop the GPU scene while an LVGL modal (song-info sheet) is open; the poll
 * restarts it when the modal closes.  Safe to call every frame. */
void playlist_view_set_modal(PlaylistView *v, int on);

/* Re-binds the visible rows; cheap when the first visible row did not move. */
void playlist_view_refresh(PlaylistView *v);

/* From the 100 ms UI tick: re-bind when a cover thumbnail lands. */
void playlist_view_tick(PlaylistView *v);

/* The library changed under us (scan finished): rebuild the queue, re-bind and
 * recentre on the current track.  No-op when the view is closed. */
void playlist_view_library_changed(PlaylistView *v);

/* From the 1 s library poll: re-bind at most every 10 s while open, so a scan
 * does not rebuild the visible rows on every tick. */
void playlist_view_poll_library(PlaylistView *v);

void playlist_view_destroy(PlaylistView *v);

#endif /* PLAYER_PAGE_PLAYLIST_H */
