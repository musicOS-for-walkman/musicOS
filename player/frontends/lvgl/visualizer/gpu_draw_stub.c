/* visualizer/gpu_draw_stub.c - builds without a GPU draw on the canvas. */
#include "frontends/lvgl/visualizer/scene.h"

int  vis_gpu_open(void) { return -1; }
void vis_gpu_close(void) {}
int  vis_gpu_context_lost(void) { return 0; }
int  vis_gpu_frame(double now_ms, void (*draw)(VisScene *s, void *ctx), void *ctx) {
    (void)now_ms; (void)draw; (void)ctx;
    return 0;
}
void vis_gpu_clear(uint32_t rgb) { (void)rgb; }
void vis_gpu_slice(const VisSlice *q) { (void)q; }
void vis_gpu_image(VisImage *img, const VisPlace *p, float opa) {
    (void)img; (void)p; (void)opa;
}
void vis_gpu_image_free(VisImage *img) { (void)img; }
