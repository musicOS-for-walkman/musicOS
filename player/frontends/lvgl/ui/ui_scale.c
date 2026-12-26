/* ui_scale.c - see ui_scale.h. */
#include "frontends/lvgl/ui/ui_scale.h"

#include <stdlib.h>

static int g_scale = 1;

int ui_scale(void) { return g_scale; }

void ui_scale_set(int factor) {
    if (factor < 1) factor = 1;
    if (factor > UI_SCALE_MAX) factor = UI_SCALE_MAX;
    g_scale = factor;
}
