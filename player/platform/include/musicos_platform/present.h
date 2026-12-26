// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../../LICENSE-EXCEPTION.md. */
/* musicos_platform/present.h - shared display/EGL/GLES2 presenter contract.
 *
 * Implemented per target inside libmusicos_platform.a:
 *   - device (ARMv7 Mali-450 fbdev): platform/device/present_fbdev*.c
 *   - desktop (SDL3 + optional GLES2): platform/host/present_sdl3.c
 *   - browser (Emscripten SDL2): platform/wasm/present_sdl2.c
 *
 * Shared by bootui and all player frontends; zero LVGL / SDK / daemon headers.
 */
#ifndef MUSICOS_PLATFORM_PRESENT_H
#define MUSICOS_PLATFORM_PRESENT_H

/* BGRA upload strategy for ARGB8888/XRGB8888 framebuffers.
 *
 * Little-endian ARGB8888 buffers are B,G,R,A in memory.  AUTO probes the Mali
 * driver and uses a real GL_BGRA_EXT texture when supported, otherwise the
 * fragment-shader .bgra fallback.  CPU keeps the per-pixel swizzle only as a
 * diagnostic/fallback path.
 */
#define PRESENT_BGRA_AUTO   0
#define PRESENT_BGRA_CPU    1
#define PRESENT_BGRA_DIRECT 2
#define PRESENT_BGRA_SHADER 3

int  present_init(int w, int h);
void present_frame(const void *pixels);
void present_frame_rect(const void *pixels, int sw, int sh,
                        int dx, int dy, int dw, int dh);

/* Partial upload into the persistent full-screen texture, then present. */
void present_upload_rect(const void *pixels, int x, int y, int w, int h);
void present_upload_rect_pitch(const void *pixels, int pitch,
                               int x, int y, int w, int h);
void present_upload_rect_bgra(const void *pixels, int x, int y, int w, int h);
void present_upload_rect_bgra_pitch(const void *pixels, int pitch,
                                    int x, int y, int w, int h);
void present_commit(void);
void present_swap(void);

/* Raw GPU scene: the caller owns the entire surface for this frame.
 * Pair every present_gpu_begin() with present_gpu_end(). */
int      present_gpu_available(void);
int      present_gpu_begin(void);
void     present_gpu_end(void);
unsigned present_gpu_frames(void);
/* Read the last GPU scene frame back as top-down BGRA (host GLES2 only;
 * device and wasm return -1). */
int      present_gpu_readback_bgra(void *dst, int w, int h);
/* Bumped whenever the EGL/GL context is (re)created; callers must rebuild
 * GL programs and textures when this changes (suspend/resume). */
unsigned present_context_gen(void);

/* Suspend/resume and panel power control. */
void present_suspend(void);
int  present_resume(void);
/* Unconditional presenter rebuild for the split stack's mem resume. */
int  present_reinit(void);
/* Panel/DSI/display-clock power without touching the EGL context. */
int  present_panel_off(void);
int  present_panel_on(void);
void present_close(void);

void present_set_rotate(int r);
int  present_get_rotate(void);

#if defined(MUSICOS_HOST) || defined(MUSICOS_WASM)
int  present_window_size(int *w, int *h);
void present_window_to_ui(int wx, int wy, int *ux, int *uy);
#endif

/* BGRA path selection and diagnostic hooks. */
void        present_set_bgra_mode(int mode);
int         present_get_bgra_mode(void);
const char *present_bgra_mode_name(int mode);
void        present_reset_texture(void);
int         present_readback_rgba(void *out, int w, int h);
int         present_selftest(int mode, int verbose);

extern double present_t_upload, present_t_draw, present_t_swap;
extern double present_t_swz, present_t_tex;

#endif /* MUSICOS_PLATFORM_PRESENT_H */
