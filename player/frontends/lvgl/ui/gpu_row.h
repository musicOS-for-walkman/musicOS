/* gpu_row.h - paints one list row into a canvas for the GPU list
 * (gpu_browser.c).  What the row looks like is in ui_list_row.c. */
#ifndef PLAYER_UI_GPU_ROW_H
#define PLAYER_UI_GPU_ROW_H

#include "frontends/lvgl/ui/ui_list_row.h"
#include "frontends/lvgl/visualizer/canvas.h"

/* The cover a texture shows.  It stays pinned in cover_thumbs until the
 * texture shows another one: letting go and asking again drops the request. */
typedef struct {
    int pin;            /* -1 = none */
    char key[512];
} GpuRowCover;

void gpu_row_cover_release(GpuRowCover *cv);
/* Paints `r` at the top of `c`. */
void gpu_row_paint(VisCanvas *c, const UiListRow *r, const UiFonts *fonts,
                   int pressed, GpuRowCover *cv);

#endif /* PLAYER_UI_GPU_ROW_H */
