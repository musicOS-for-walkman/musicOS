/* page/sync_screen.h - full-screen progress while an app syncs music to this
 * device over Wi-Fi (RFC-0009).
 *
 * A plain view under ui->content, so that the status bar stays visible.
 * ui/ui_sync.c decides when it opens and what it says.
 */
#ifndef PLAYER_PAGE_SYNC_SCREEN_H
#define PLAYER_PAGE_SYNC_SCREEN_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_tick_ring.h"

typedef struct SyncScreen SyncScreen;

typedef struct {
    const char *title;
    const char *from;           /* who syncs */
    UiRingKind ring;
    int percent;                /* how far the ring is filled, -1: not known */
    int moving;                 /* a soft light travels around the ring */
    int count;                  /* in the ring without a percentage, -1: none */
    const char *caption;        /* small, under the count */
    const char *file;           /* below the ring; "" shows the note */
    const char *folder;
    const char *note;
    const char *files;          /* one quiet line: left and right */
    const char *size;
    const char *button;
} SyncScreenText;

SyncScreen *sync_screen_create(lv_obj_t *parent, const UiFonts *fonts,
                               void (*on_close)(void *ctx), void *ctx);
/* Opens on top of what is there; does nothing when open. */
void sync_screen_show(SyncScreen *s);
void sync_screen_hide(SyncScreen *s);
int  sync_screen_is_open(const SyncScreen *s);
void sync_screen_set(SyncScreen *s, const SyncScreenText *t);
void sync_screen_destroy(SyncScreen *s);

#endif /* PLAYER_PAGE_SYNC_SCREEN_H */
