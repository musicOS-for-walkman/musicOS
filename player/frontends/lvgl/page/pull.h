/* page_pull.h - the pull gesture between compact, expanded and mini.
 *
 * The last piece of the player screen to leave ui.c, and the one with the
 * widest reach: the gesture moves the player block, the cover, the metadata
 * and transport row, the main menu and the mini row at the same time, and it
 * has to know which widgets are interactive so a drag on a button does not
 * turn into a page transition.
 *
 * It owns its own state (value, finger bookkeeping, the poll timer) and asks
 * for the objects it moves at creation time.
 */
#ifndef PLAYER_PAGE_PULL_H
#define PLAYER_PAGE_PULL_H

#include "lvgl/lvgl.h"

typedef struct Pull Pull;

typedef struct {
    lv_obj_t *content;        /* hit-test boundary for "is this interactive" */
    lv_obj_t *player_layer;
    struct CoverArt *cover;
    struct NowPlaying *nowplaying;
    struct QuickMenu *quick;
    struct MiniPlayer *mini;

    /* Called after every relayout: ui.c repaints the status bar from it. */
    void (*on_layout)(void *ctx);
    void *ctx;
} PullParams;

Pull *pull_create(const PullParams *p);

/* Attaches the press/drag handlers to a tile (the menu's list). */
void pull_attach_tiles(Pull *p, lv_obj_t *tiles);

double pull_value(const Pull *p);

/* 1 while the finger is down or the 280 ms snap animation is running.  GPU
 * scenes use this to defer expensive snapshots during motion. */
int pull_is_moving(const Pull *p);

/* Jumps to `value` without animating; used by --dump and player_ui_set_pull. */
void pull_set(Pull *p, double value);

/* A tap on the sheet handle: from the middle up, from either end back to the
 * middle. */
void pull_step(Pull *p);

/* True once, when the click that ended a drag must be swallowed. */
int pull_take_suppress_click(Pull *p);

void pull_destroy(Pull *p);

#endif /* PLAYER_PAGE_PULL_H */
