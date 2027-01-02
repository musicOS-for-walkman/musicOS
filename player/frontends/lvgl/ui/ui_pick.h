/* ui_pick.h - "add to playlist": a sheet with every playlist. */
#ifndef PLAYER_UI_PICK_H
#define PLAYER_UI_PICK_H

#include "frontends/lvgl/ui/ui_sheet.h"

#define UI_PICK_H 520

/* `row_cb` gets a tap on a row; the row's user data is the index `i` that
 * `name_at` was asked for. */
typedef struct {
    int count;
    const char *(*name_at)(void *user, int i);
    const char *(*path_at)(void *user, int i);
    lv_event_cb_t row_cb;
    lv_event_cb_t close_cb;
    void *user;
} UiPickParams;

void ui_pick_playlist(UiSheet *out, lv_obj_t *parent, const UiFonts *fonts,
                      const UiPickParams *p);

/* Append one line to an m3u file.  0 on success, else -1 with errno set. */
int ui_m3u_append(const char *playlist, const char *track);

#endif /* PLAYER_UI_PICK_H */
