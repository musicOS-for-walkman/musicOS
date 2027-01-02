/* ui_key.h - one key of the number pad and the keyboard. */
#ifndef PLAYER_UI_KEY_H
#define PLAYER_UI_KEY_H

#include "lvgl/lvgl.h"

/* A raised key with a text or an icon in `font`.  `cb` receives
 * LV_EVENT_CLICKED; the user data of the object is free for the page. */
lv_obj_t *ui_key(lv_obj_t *parent, int x, int y, int w, int h, const char *text,
                 const lv_font_t *font, lv_event_cb_t cb, void *user);
/* Change what it says (NULL keeps it).  `on`: held down, like Shift.  `off`:
 * no surface, cannot be pressed. */
void ui_key_set(lv_obj_t *key, const char *text, int on, int off);

#endif /* PLAYER_UI_KEY_H */
