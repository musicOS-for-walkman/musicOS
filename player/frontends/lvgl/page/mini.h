/* page_mini.h - the 48 px mini player row.
 *
 * Eighth per-page slice.  Six PlayerUI fields (layer, progress, three buttons,
 * the play glyph) plus the fade rule that decides when it replaces the player
 * during the downward pull.
 *
 * The pull gesture itself stays in ui.c; the row only reacts to what it is told.
 */
#ifndef PLAYER_PAGE_MINI_H
#define PLAYER_PAGE_MINI_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct MiniPlayer MiniPlayer;

typedef struct {
    void (*on_prev)(void *ctx);
    void (*on_toggle)(void *ctx);
    void (*on_next)(void *ctx);
    void *ctx;
} MiniPlayerHooks;

MiniPlayer *mini_player_create(lv_obj_t *parent, const UiFonts *fonts,
                               const MiniPlayerHooks *hooks);

void mini_player_set_playing(MiniPlayer *m, int playing);

/* 0..1000, same scale as the transport bar. */
void mini_player_set_progress(MiniPlayer *m, int per_mille);

/* `pull` < 0 is the mini gesture: the row takes over from 0.5 down and is fully
 * opaque at -1.  Above 0 it stays hidden. */
void mini_player_set_pull(MiniPlayer *m, double pull);

/* Row container, for GPU scenes that snapshot the mini player. */
lv_obj_t *mini_player_obj(const MiniPlayer *m);

void mini_player_destroy(MiniPlayer *m);

#endif /* PLAYER_PAGE_MINI_H */
