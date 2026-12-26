/* ui/gpu_home_stub.c - host build placeholder: no EGL surface, LVGL stays. */
#include "frontends/lvgl/ui/gpu_home.h"

int gpu_home_open(const GpuHomeSrc *src) { (void)src; return -1; }
void gpu_home_close(void) { }
int gpu_home_active(void) { return 0; }
int gpu_home_frame(double now_ms) { (void)now_ms; return 0; }
void gpu_home_invalidate(void) { }
void gpu_home_mark_dirty(unsigned mask) { (void)mask; }
int gpu_home_idle(void) { return 0; }   /* no scene on the host */
