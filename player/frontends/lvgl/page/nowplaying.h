/* page_nowplaying.h - the player screen proper: metadata rows, marquee titles
 * and the transport controls.
 *
 * Fifth per-page slice, and the biggest: 36 PlayerUI fields (two metadata
 * blocks with their marquee strips and fade masks, the transport frame, time
 * labels, progress bar/thumb/seek area and the five control buttons).
 *
 * Cover art is its own module (page_cover.c); the mini player, the quick menu
 * and the pull gesture stay in ui.c.
 *
 * The view is purely presentational: it renders what it is told and reports
 * taps back through hooks.  Pull-driven layout is one call
 * (nowplaying_set_pull) because the expanded sheet moves the metadata block,
 * the time row and the transport together; the caller passes the cover size it
 * already computed so the two stay in step.
 */
#ifndef PLAYER_PAGE_NOWPLAYING_H
#define PLAYER_PAGE_NOWPLAYING_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct NowPlaying NowPlaying;

typedef struct {
    void (*on_toggle)(void *ctx);   /* play / pause button */
    void (*on_prev)(void *ctx);
    void (*on_next)(void *ctx);
    void (*on_list)(void *ctx);     /* left button: open the queue list */
    void (*on_mode)(void *ctx);     /* right button: cycle play mode */

    /* Scrubbing.  x is the pointer offset inside the seek area of width w;
     * the caller turns it into seconds because the duration belongs to the
     * player (and the integer maths must stay identical). */
    void (*on_seek_preview)(void *ctx, int x, int w);
    void (*on_seek_commit)(void *ctx);
    void *ctx;
} NowPlayingHooks;

/* `parent` is the player layer. */
NowPlaying *nowplaying_create(lv_obj_t *parent, const UiFonts *fonts,
                              const NowPlayingHooks *hooks);

/* Metadata rows and marquee titles.  `format_recolor` is the already formatted
 * recolor string ("#d9ac78 FLAC# #aca79f · 44.1 kHz / 16 bit#").
 * `duration_s` seeds the total-time label. */
void nowplaying_set_track(NowPlaying *v, const char *album, const char *title,
                          const char *artist, const char *format_recolor,
                          int duration_s);

/* Play/pause glyph and the marquee fade masks (they only show while playing). */
/* Back to an empty player: blank metadata, "--:--" times. */
void nowplaying_clear(NowPlaying *v);

void nowplaying_set_playing(NowPlaying *v, int playing);

/* Progress bar, thumb, elapsed and total labels. */
void nowplaying_set_progress(NowPlaying *v, int elapsed_s, int duration_s);

/* Repeat icon/badge for the current play mode (MODE_* from ui.c). */
void nowplaying_set_mode(NowPlaying *v, int play_mode);

/* Layout for the pull gesture: 0 = compact player, 1 = expanded sheet,
 * negative = folded into the mini row (nothing has to move here, but the
 * opacity maths handles it).  `cover_size` is the size page_cover.c applied. */
void nowplaying_set_pull(NowPlaying *v, double pull, int cover_size);

/* Top-level blocks, for GPU scenes that snapshot the player. */
lv_obj_t *nowplaying_compact_obj(const NowPlaying *v);
lv_obj_t *nowplaying_expanded_obj(const NowPlaying *v);
lv_obj_t *nowplaying_transport_obj(const NowPlaying *v);

/* The transport's sub-widgets.  A GPU scene draws them separately at their
 * live coordinates: the progress row moves 18 px inside the transport while
 * the pull animates, so compositing one transport snapshot makes the bar and
 * the format line jump when the snapshot is finally retaken. */
typedef struct {
    lv_obj_t *controls;
    lv_obj_t *elapsed;
    lv_obj_t *total;
    lv_obj_t *format;
    lv_obj_t *progress;
    lv_obj_t *thumb;
    lv_obj_t *compact_album;
    lv_obj_t *compact_artist;
    lv_obj_t *compact_format;
    lv_obj_t *expanded_album;
    lv_obj_t *expanded_artist;
} NowPlayingGpuParts;

/* One marquee strip.  `label` and `dup` show the same text; a GPU scene
 * snapshots `label` once and draws the texture at both live x positions,
 * clipped to `view`, so the scroll runs at the scene's 60 fps instead of the
 * meta snapshot rate. */
typedef struct {
    lv_obj_t *view;
    lv_obj_t *strip;   /* full 2*text+gap, the snapshot source */
    lv_obj_t *label;
    lv_obj_t *dup;
    lv_obj_t *mask_left;
    lv_obj_t *mask_right;
} NowPlayingTitle;

void nowplaying_gpu_title(const NowPlaying *v, int expanded,
                          NowPlayingTitle *out);

void nowplaying_gpu_parts(const NowPlaying *v, NowPlayingGpuParts *out);

void nowplaying_destroy(NowPlaying *v);

#endif /* PLAYER_PAGE_NOWPLAYING_H */
