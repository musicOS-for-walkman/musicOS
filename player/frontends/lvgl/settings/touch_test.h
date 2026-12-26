/* settings/touch_test.h - full-screen touch position / report-rate test. */
#ifndef PLAYER_SETTINGS_TOUCH_TEST_H
#define PLAYER_SETTINGS_TOUCH_TEST_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct TouchTest TouchTest;

/* Creates the full-content overlay hidden?  It is created visible; the caller
 * owns it and destroys it when leaving the page.  `on_close` is invoked by the
 * top-right X button. */
TouchTest *touch_test_create(lv_obj_t *parent, const UiFonts *fonts,
                             void (*on_close)(void *ctx), void *ctx);
void touch_test_destroy(TouchTest *t);
lv_obj_t *touch_test_obj(const TouchTest *t);

#endif
