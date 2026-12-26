/* ui/gl_common_stub.c - host build placeholder: no EGL surface, scenes stubbed. */
#include "frontends/lvgl/ui/gl_common.h"

void gl_common_overlay_flush(double now_ms) { (void)now_ms; }
int gl_common_context_ok(unsigned ctx_gen) { (void)ctx_gen; return 0; }
int gl_common_frame_begin(void) { return 0; }
void gl_common_frame_end(double now_ms) { (void)now_ms; }
int gl_common_scene_frame(double now_ms, GlCommonDraw draw, void *ctx) {
    (void)now_ms; (void)draw; (void)ctx;
    return 0;
}
