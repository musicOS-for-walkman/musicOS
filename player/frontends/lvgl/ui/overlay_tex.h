/* ui/overlay_tex.h - snapshot floating LVGL widgets into GPU textures. */
#ifndef PLAYER_UI_OVERLAY_TEX_H
#define PLAYER_UI_OVERLAY_TEX_H

#include "lvgl/lvgl.h"

#define OVERLAY_TEX_MAX 8

/* Register a floating widget (popover, toast, ...).  Draw order follows the
 * registration order; later registrations sit on top. */
void overlay_tex_register(lv_obj_t *obj);
/* A widget that belongs to the scene itself: drawn below every floating one,
 * and captured again only after something in it changed, not 30 times a
 * second.  Take it out with overlay_tex_drop() before deleting it. */
void overlay_tex_add_part(lv_obj_t *obj);
void overlay_tex_drop(lv_obj_t *obj);
/* Between 1 and 0 the caller only moves parts: their pictures stay valid. */
void overlay_tex_moving(int on);
/* 1 when a visible part changed since it was captured. */
int overlay_tex_parts_stale(void);
/* Share the scene's textured-quad program (created once in gpu_browser). */
void overlay_tex_bind_gl(unsigned prog, unsigned vbo, int a_pos, int a_uv,
                         int u_mvp, int u_tex, int u_uvr);
/* Snapshot visible overlays at <=30 Hz into CPU buffers. */
void overlay_tex_update(double now_ms);
/* Upload changed snapshots and draw them (call inside a GPU scene frame). */
void overlay_tex_draw(void);
/* Temporarily hide the widgets (used while capturing the header strip). */
void overlay_tex_hide(int hide);
/* 1 when at least one registered floating layer is visible: the scene must
 * keep presenting so the popup/toast stays current. */
int overlay_tex_visible(void);
/* Delete GL textures but keep snapshots; called when a scene stops so the
 * LVGL presenter has the Mali memory back. */
void overlay_tex_release_gl(void);
/* Forget GL names after a context loss without deleting them (they no longer
 * refer to objects in the new context).  The CPU snapshots are kept. */
void overlay_tex_forget_gl(void);
void overlay_tex_shutdown(void);

#endif /* PLAYER_UI_OVERLAY_TEX_H */
