/* ui/gl_common.h - the shared GPU frame envelope.
 *
 * Every GPU scene opens the display surface, draws, lets the floating LVGL
 * layers (volume popup, toasts, shut-down dialog) composite on top, and closes
 * the surface.  Those four steps were copied into each scene, and the copies
 * drifted: `gpu_fft` forgot `overlay_tex_draw()` entirely (the popup was
 * invisible over the fullscreen visualizer), `gpu_panel` drew its overlay
 * before its own background, and each scene wrote its own
 * `present_context_gen()` handling (2026-11-24 review MNT-05 ①).
 *
 * The envelope is deliberately dumb: it does not own snapshots, layouts or
 * scene state.  A scene keeps all of its per-frame bookkeeping (pacing, dirty
 * marks, texture uploads) and hands over only the draw call, so adopting it is
 * a local change in each scene.
 *
 * Scenes that need to draw below/above the floating layers themselves can call
 * gl_common_overlay_flush() at the point they want and use the raw
 * present_gpu_begin()/end() pair directly; gpu_panel does that while it draws
 * the settings sheet.
 *
 * The raw presenter pair is still used for OPEN and TEARDOWN, which are not
 * frames: they bind a context once to create or delete GL objects (textures,
 * programs, VBOs).  Those call sites are annotated "not a frame" and must not
 * be converted to the envelope.
 */
#ifndef PLAYER_UI_GL_COMMON_H
#define PLAYER_UI_GL_COMMON_H

/* Draw callback: called between present_gpu_begin() and the overlay flush. */
typedef void (*GlCommonDraw)(void *ctx);

/* Refresh and composite the floating LVGL layers for this frame.  Called by
 * the envelope after the scene drew; the layer textures are snapshotted at
 * their own intervals, so this is cheap when nothing moved. */
void gl_common_overlay_flush(double now_ms);

/* Split form, for scenes that interleave texture uploads with the draw:
 *
 *     if (!gl_common_frame_begin()) return 0;   // 1 = surface acquired
 *     ...scene draw...
 *     gl_common_frame_end(now_ms);
 *
 * begin() opens the surface; end() composites the floating layers and closes
 * it.  A scene must call end() on every path after a successful begin(), or
 * the surface stays locked. */
int  gl_common_frame_begin(void);
void gl_common_frame_end(double now_ms);

/* One complete frame: begin -> draw(ctx) -> overlay flush -> end.  Returns 1
 * when a frame was presented, 0 when the surface is unavailable.  `draw` must
 * be non-NULL. */
int gl_common_scene_frame(double now_ms, GlCommonDraw draw, void *ctx);

/* 1 when the EGL context the scene was built against is still the current one.
 * A `mem` suspend/resume cycle bumps present_context_gen(), and every GL name
 * a scene holds then refers to a dead object. */
int gl_common_context_ok(unsigned ctx_gen);

/* ---------------------------------------------------------------------------
 * Shared GLES2 boilerplate (ADR-0092 D3-1).
 *
 * The five GPU files each had their own compile()/link_program(), their own
 * 16-float unit quad, their own pixel -> NDC matrix assembly and their own
 * RGBA texture upload.  All of it is the same code; it lives here so a driver
 * quirk only has to be fixed once.  No scene state is hidden in this file.
 * ------------------------------------------------------------------------- */

/* Compile `vs_src` + `fs_src`, link, and return the program name (0 on
 * failure).  The shaders are deleted on every path; `tag` only names the log
 * line.  Callers keep their own attribute/uniform lookups. */
unsigned gl_common_link_program(const char *vs_src, const char *fs_src,
                                const char *tag);

/* Create the unit quad every scene draws: 4 vertices of pos.xy + uv.xy in
 * [0,1], uploaded as GL_STATIC_DRAW to a fresh ARRAY_BUFFER.  Returns the
 * buffer name, or 0 on failure. */
unsigned gl_common_create_unit_quad_vbo(void);

/* Fill `m` with the matrix that maps the pixel rectangle (x, y, w, h) - origin
 * at the top-left of a scr_w x scr_h surface - into clip space.  Same formula
 * as the per-scene copies, including the negative Y flip. */
void gl_common_ortho_rect(float m[16], float x, float y, float w, float h,
                          int scr_w, int scr_h);

/* Upload `rgba` (512-byte-unpadded RGBA8) into `*tex`.
 *
 * `*tex == 0` allocates the name and its storage; a size change reallocates
 * with glTexImage2D; same-size reuses the storage with glTexSubImage2D.
 * `*tex_w`/`*tex_h` track the allocation and are updated here.  `linear`
 * selects GL_LINEAR vs GL_NEAREST for both filters; the wrap mode is always
 * CLAMP_TO_EDGE.  `rgba == NULL` only allocates (used for render targets). */
void gl_common_upload_rgba(unsigned *tex, int *tex_w, int *tex_h, int w, int h,
                           const void *rgba, int linear);

#endif /* PLAYER_UI_GL_COMMON_H */
