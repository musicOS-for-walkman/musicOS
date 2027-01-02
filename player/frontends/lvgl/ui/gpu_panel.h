/* ui/gpu_panel.h - generic GPU scrolling for a container of LVGL rows. */
#ifndef PLAYER_UI_GPU_PANEL_H
#define PLAYER_UI_GPU_PANEL_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

int  gpu_panel_open(lv_obj_t *host, lv_obj_t *header, const UiFonts *fonts,
                    const void *hdr, int hdr_h);
/* GPU-composite a modal sheet: `bg` is the full-screen sheet visual
 * (scrim/card/header), `host` is the optional scroll body whose direct
 * children are snapshotted.  When `hide_host` is set the host is hidden while
 * the background frame is captured, so the body rows are not baked in. */
int  gpu_panel_open_sheet(lv_obj_t *bg, lv_obj_t *host, const UiFonts *fonts,
                          int hide_host);
int  gpu_panel_is_sheet(void);
void gpu_panel_close(void);
int  gpu_panel_active(void);
/* Nothing changed: no frame is drawn and the app loop may wait longer. */
int  gpu_panel_idle(void);
/* The status bar band changed since the last gpu_panel_set_header(). */
int  gpu_panel_strip_stale(void);
/* The scene's GL objects belong to an EGL context that suspend/resume threw
 * away: stop the scene and let the poll re-open it. */
int  gpu_panel_context_stale(void);
int  gpu_panel_frame(double now_ms);
/* `obj` changed: retake only the row it is in, without waiting for its turn. */
void gpu_panel_mark(const lv_obj_t *obj);
/* Force row snapshots to be retaken (page rebuilt / switch toggled). */
void gpu_panel_invalidate(void);
/* The host's children were rebuilt: drop every cached snapshot/texture so a
 * recycled LVGL address cannot be drawn with the previous page's pixels. */
void gpu_panel_reset(void);
/* Replace the captured top strip (status bar + shell header) with a fresh
 * LVGL frame; uploaded on the next panel frame. */
void gpu_panel_set_header(const void *bgra);

#endif /* PLAYER_UI_GPU_PANEL_H */
