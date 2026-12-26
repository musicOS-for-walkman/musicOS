/* GPU scenes are device-only: the host SDL presenter has no EGL surface.
 * ui.c still calls the entry points, so provide the fallback here. */
#include "frontends/lvgl/visualizer/internal.h"

int vis_gpu_fft_init(Visualizer *v) { (void)v; return -1; }
void vis_gpu_fft_shutdown(Visualizer *v) { (void)v; }
int vis_gpu_fft_frame(Visualizer *v, double now_ms) { (void)v; (void)now_ms; return 0; }
