/* Host builds have no GPU scene; overlay snapshots are device-only. */
#include "frontends/lvgl/ui/overlay_tex.h"

void overlay_tex_register(lv_obj_t *obj) { (void)obj; }
void overlay_tex_bind_gl(unsigned prog, unsigned vbo, int a_pos, int a_uv,
                         int u_mvp, int u_tex, int u_uvr) {
    (void)prog; (void)vbo; (void)a_pos; (void)a_uv;
    (void)u_mvp; (void)u_tex; (void)u_uvr;
}
void overlay_tex_update(double now_ms) { (void)now_ms; }
void overlay_tex_draw(void) {}
void overlay_tex_hide(int hide) { (void)hide; }
int overlay_tex_visible(void) { return 0; }   /* no GL surface on wasm */
void overlay_tex_release_gl(void) {}
void overlay_tex_shutdown(void) {}

void overlay_tex_forget_gl(void) { }
