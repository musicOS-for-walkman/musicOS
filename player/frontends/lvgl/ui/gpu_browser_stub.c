/* Host builds have no EGL surface; the browser GPU scene is device-only. */
#include "frontends/lvgl/ui/gpu_browser.h"

int gpu_browser_open(const GpuBrowserSrc *src, const UiFonts *fonts,
                     const void *hdr, int hdr_h)
{
    (void)src; (void)fonts; (void)hdr; (void)hdr_h;
    return -1;
}
void gpu_browser_close(void) {}
int gpu_browser_active(void) { return 0; }
int gpu_browser_context_stale(void) { return 0; }
int gpu_browser_frame(double now_ms) { (void)now_ms; return 0; }

void gpu_browser_invalidate(void) {}
void gpu_browser_mark(const lv_obj_t *extra) { (void)extra; }
void gpu_browser_set_dim(int on) { (void)on; }
int gpu_browser_idle(void) { return 1; }
void gpu_browser_set_count(int count) { (void)count; }
void gpu_browser_refresh_header(const void *bgra) { (void)bgra; }
