/* display_lvgl.h - the LVGL display that renders into a software framebuffer.
 *
 * Split out of main.c: the display itself (render mode, buffers, flush into
 * the EGL presenter or the dump framebuffer) has nothing to do with argument
 * parsing or the app loop.  main.c keeps the loop and the power hooks; this
 * file owns the pixels.
 */
#ifndef PLAYER_DISPLAY_LVGL_H
#define PLAYER_DISPLAY_LVGL_H

#include "lvgl/lvgl.h"

#include <stdint.h>

/* Creates the display.  `use_egl` selects the EGL presenter for flushing;
 * otherwise the flush only fills the software framebuffer, which is what
 * --dump reads. */
void display_create(int use_egl);

lv_display_t *display_lv(void);

/* The ARGB8888 buffer LVGL renders into (480x800 or 480x854 profile). */
uint8_t *display_fb(void);
size_t display_fb_size(void);

/* While paused the flush is skipped entirely (screen off / dimmed). */
void display_set_paused(int paused);
int  display_is_paused(void);

/* Completed EGL commits, for the fps line. */
unsigned display_commits(void);
/* A GPU scene owns the surface: the LVGL flush still renders into the
 * software buffer but never uploads or commits.  Distinct from paused: the
 * visualizer must keep drawing while the GPU layer is active. */
void display_set_gpu_render(int on);
int  display_gpu_render(void);

/* Monotonic counter of LVGL flush requests.  GPU scenes use it to wake from
 * their settled state when the UI changed. */
unsigned display_lvgl_dirty_seq(void);

/* Redraw the whole screen after a GPU scene hands the surface back. */
void display_force_redraw(void);

/* Font chain: --font (a ':'-separated list), then the environment, then the
 * usual paths.  The result is itself a ':'-separated list; see ui_fonts.h.
 * When font.conf asks for the stock Sony family, those faces are prepended,
 * so the explicit path becomes the last fallback instead of the primary. */
const char *ui_find_font(const char *arg);

/* font.conf (music_config_dir()): 1 = try the stock Sony faces first.
 * get does not create the file; set persists the flag and returns 0/-1. */
int ui_font_prefer_oem(void);
int ui_font_set_prefer_oem(int on);

#endif /* PLAYER_DISPLAY_LVGL_H */
