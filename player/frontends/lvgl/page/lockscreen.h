/* page/lockscreen.h - minimalist wake lock screen with slide-to-unlock.
 *
 * Lives as a full-content overlay under ui->content so the global status bar
 * stays visible while touch input to underlying pages is blocked.  Shows only:
 *   - current time (respects 12/24h & MUSICOS_CLOCK_OVERRIDE) and date
 *   - current track: album art, title, artist and album
 *   - bottom slide-to-unlock bar (ui/ui_unlock.h)
 */
#ifndef PLAYER_PAGE_LOCKSCREEN_H
#define PLAYER_PAGE_LOCKSCREEN_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct LockScreen LockScreen;

typedef struct {
    void (*on_unlock_start)(void *ctx);
    void (*on_unlock)(void *ctx);
    void *ctx;
} LockScreenHooks;

LockScreen *lockscreen_create(lv_obj_t *parent, const UiFonts *fonts,
                              const LockScreenHooks *hooks);
void lockscreen_show(LockScreen *ls);
void lockscreen_hide(LockScreen *ls);
/* Back above an overlay that was opened under the lock screen. */
void lockscreen_raise(LockScreen *ls);
int  lockscreen_is_open(const LockScreen *ls);

/* 1 Hz: refreshes time and date labels when visible. */
void lockscreen_tick(LockScreen *ls);

/* Title, and "Artist · Album" under it; also updated while locked. */
void lockscreen_set_track(LockScreen *ls, const char *title,
                          const char *credit);

/* Borrowed current track cover descriptor (NULL clears to placeholder). */
void lockscreen_set_cover_dsc(LockScreen *ls, const lv_image_dsc_t *dsc);

void lockscreen_destroy(LockScreen *ls);

#endif /* PLAYER_PAGE_LOCKSCREEN_H */
