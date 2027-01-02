/* ui/gpu_home.h - GPU scene for the three-breakpoint home screen.
 *
 * The home page (compact / expanded / mini) used to be rasterised by LVGL on
 * every frame, including every intermediate pull value.  The widgets and the
 * pull layout stay where they are - they are still the input surface and the
 * source of truth for text, cover art and controls - but the scene snapshots
 * each visual block into a texture and draws it with one quad at the block's
 * live coordinates.  Only geometry, opacity and the progress bar move per
 * frame; the expensive text/cover rasters are refreshed on a budget.
 *
 * The scene keeps LVGL's widgets visible (unlike the browser row scene, which
 * hides them): transitions and modal sheets still take their own snapshots,
 * so stopping the scene only has to force one full LVGL redraw.
 */
#ifndef PLAYER_UI_GPU_HOME_H
#define PLAYER_UI_GPU_HOME_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/page/home_tiles.h"

typedef struct {
    lv_obj_t *view;
    lv_obj_t *strip;
    lv_obj_t *label;
    lv_obj_t *dup;
    lv_obj_t *mask_left;
    lv_obj_t *mask_right;
} GpuHomeTitle;

typedef struct {
    lv_obj_t *statusbar;
    lv_obj_t *player_layer;
    lv_obj_t *cover;
    lv_obj_t *compact_album;
    lv_obj_t *compact_artist;
    lv_obj_t *compact_format;
    lv_obj_t *expanded_sub;
    lv_obj_t *transport_controls;
    lv_obj_t *transport_elapsed;
    lv_obj_t *transport_total;
    lv_obj_t *transport_format;
    lv_obj_t *transport_progress;
    lv_obj_t *transport_thumb;
    GpuHomeTitle title[2];   /* 0 = compact, 1 = expanded */
    lv_obj_t *quick_layer;
    lv_obj_t *quick_grip;
    lv_obj_t *quick_word;
    lv_obj_t *quick_tiles;
    lv_obj_t *quick_tile[QUICK_TILE_SLOTS];
    int tile_count;
    lv_obj_t *mini;

    /* Cover art changes asynchronously; the scene re-snapshots the tile when
     * this counter changes even if its geometry did not move. */
    unsigned (*cover_version)(void *ctx);
    /* Render the cover tile at a fixed size and restore the live layout.  The
     * scene scales two of these over the whole pull range. */
    lv_draw_buf_t *(*cover_snapshot)(void *ctx, int size);
    /* True while the status-bar scan indicator is animating (60 ms timer). */
    int (*status_scanning)(void *ctx);
    /* True while the pull gesture/snap animation is moving.  Periodic
     * snapshots are deferred so a 5 ms raster cannot land in a 16.7 ms
     * frame that is already tracking the finger. */
    int (*moving)(void *ctx);
    /* True while audio is playing: the transport progress bar and the elapsed
     * label keep changing, so the scene must keep presenting. */
    int (*playing)(void *ctx);
    void *ctx;
} GpuHomeSrc;

/* Opens the scene over the home page.  Fails (returns -1) when the surface or
 * the GL objects are unavailable; the caller then keeps the LVGL path.
 *
 * The first frame is primed with an ungated snapshot pass (motion included):
 * a scene that restarts mid-gesture must not start from the textures its
 * previous instance left behind.  The motion gate only delays later,
 * periodic refreshes.  Tile pressed state and a DIRTY_STATUS part bypass it:
 * they are input/state feedback, not layout work (ADR-0058). */
int  gpu_home_open(const GpuHomeSrc *src);
void gpu_home_close(void);
int  gpu_home_active(void);
/* Draws one frame when due.  Returns 1 when a frame was presented. */
int  gpu_home_frame(double now_ms);
/* Forget all CPU snapshots and GL uploads (theme/content rebuilt). */
void gpu_home_invalidate(void);

/* Fine-grained dirty masks.  Folded pull layers (mini bar, expanded meta) are
 * hidden by LVGL, so their widget updates never invalidate anything and the
 * scene cannot see them; the owner has to say what changed.  The parts
 * pre-warm while the page is stationary, so the first frame of the next pull
 * gesture already shows the new track (2026-11-26 GPU-home report). */
enum {
    GPU_HOME_DIRTY_TRACK     = 1u << 0, /* cover, track/album/artist, duration */
    GPU_HOME_DIRTY_TRANSPORT = 1u << 1, /* play/pause and play-mode icons */
    GPU_HOME_DIRTY_PROGRESS  = 1u << 2, /* both times, progress fill */
    GPU_HOME_DIRTY_QUICK     = 1u << 3, /* sheet handle and tiles */
    GPU_HOME_DIRTY_STATUS    = 1u << 4, /* status bar transport line */
    GPU_HOME_DIRTY_META      = 1u << 5, /* title and artist beside the cover */
};

/* Marks the matching parts dirty (folded ones included) and wakes the scene.
 * UI thread only. */
void gpu_home_mark_dirty(unsigned mask);
/* 1 when there is nothing to redraw: no pull gesture, no running LVGL
 * animation (title marquee, toast), no floating overlay, audio paused.  The
 * app loop uses it to drop the 333 Hz poll to a slow tick; a paused home page
 * then costs nothing per frame (2026-11-24 review GPU-03). */
int  gpu_home_idle(void);

#endif /* PLAYER_UI_GPU_HOME_H */
