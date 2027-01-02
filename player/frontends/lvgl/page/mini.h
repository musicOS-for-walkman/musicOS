/* page_mini.h - play and next in the mini row, above the full menu.
 *
 * The cover, the texts and the bar of that row belong to the player
 * (page/nowplaying.c), which keeps them in sight while the menu travels up;
 * only the two buttons are separate, because they take the place of the large
 * ones.
 */
#ifndef PLAYER_PAGE_MINI_H
#define PLAYER_PAGE_MINI_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct MiniPlayer MiniPlayer;

typedef struct {
    void (*on_toggle)(void *ctx);
    void (*on_next)(void *ctx);
    void *ctx;
} MiniPlayerHooks;

MiniPlayer *mini_player_create(lv_obj_t *parent, const UiFonts *fonts,
                               const MiniPlayerHooks *hooks);

void mini_player_set_playing(MiniPlayer *m, int playing);

/* `pull` < 0 is the mini gesture: the row takes over from 0.5 down and is fully
 * opaque at -1.  Above 0 it stays hidden. */
void mini_player_set_pull(MiniPlayer *m, double pull);

/* Row container, for GPU scenes that snapshot the mini player. */
lv_obj_t *mini_player_obj(const MiniPlayer *m);

void mini_player_destroy(MiniPlayer *m);

#endif /* PLAYER_PAGE_MINI_H */
