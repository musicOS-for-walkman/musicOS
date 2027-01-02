/* Host builds have no GPU panel scene. */
#include "frontends/lvgl/ui/gpu_panel.h"

int gpu_panel_open(lv_obj_t *host, lv_obj_t *header, const UiFonts *fonts,
                   const void *hdr, int hdr_h) {
    (void)host; (void)header; (void)fonts; (void)hdr; (void)hdr_h;
    return -1;
}
int gpu_panel_open_sheet(lv_obj_t *bg, lv_obj_t *host, const UiFonts *fonts,
                         int hide_host) {
    (void)bg; (void)host; (void)fonts; (void)hide_host;
    return -1;
}
int gpu_panel_is_sheet(void) { return 0; }
void gpu_panel_close(void) {}
int gpu_panel_active(void) { return 0; }
int gpu_panel_idle(void) { return 0; }
int gpu_panel_strip_stale(void) { return 0; }
int gpu_panel_context_stale(void) { return 0; }
int gpu_panel_frame(double now_ms) { (void)now_ms; return 0; }
void gpu_panel_mark(const lv_obj_t *obj) { (void)obj; }
void gpu_panel_invalidate(void) {}
void gpu_panel_reset(void) {}
void gpu_panel_set_header(const void *bgra) { (void)bgra; }
