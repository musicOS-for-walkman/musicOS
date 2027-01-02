/* ui/gpu_browser.h - GPU row-texture rendering for the browser lists. */
#ifndef PLAYER_UI_GPU_BROWSER_H
#define PLAYER_UI_GPU_BROWSER_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_list_row.h"
#include "frontends/lvgl/ui/ui_rowmap.h"

#define GPU_LIST_EXTRAS 3

typedef struct {
    lv_obj_t *host;                 /* LVGL scroll container */
    int list_top;                   /* row area offset inside host */
    UiRowMap map;                   /* where the rows are; arrays borrowed */
    /* LVGL objects inside the host that are not rows (the header of an album,
     * the letters, the empty hint).  The scene copies them and draws them at
     * their live coordinates. */
    lv_obj_t *extras[GPU_LIST_EXTRAS];
    void (*row)(void *ctx, int index, UiListRow *out);
    /* Optional: the row under a finger, or -1.  Its texture is painted again
     * immediately, so tap feedback does not wait for anything. */
    int (*pressed)(void *ctx);
    void *ctx;
} GpuBrowserSrc;

/* Starts a scene over `src`; `hdr` is the BGRA top strip (status + shell
 * header) captured by the caller, `hdr_h` its height.  Returns 0 on success. */
int  gpu_browser_open(const GpuBrowserSrc *src, const UiFonts *fonts,
                      const void *hdr, int hdr_h);
void gpu_browser_close(void);
/* Paint every row again (e.g. a cover thumbnail just landed). */
void gpu_browser_invalidate(void);
/* The host list changed length (scan/shuffle) while the scene stays open. */
void gpu_browser_set_count(int count);
/* Re-upload the captured top strip from a fresh LVGL frame (bgra, 480 wide). */
void gpu_browser_refresh_header(const void *bgra);
/* Copy this extra again in the next frame; other changes wait until the list
 * rests. */
void gpu_browser_mark(const lv_obj_t *extra);
/* Fade the rows, while the letters are in use. */
void gpu_browser_set_dim(int on);
/* 1 when nothing moves and nothing has to be drawn. */
int  gpu_browser_idle(void);
int  gpu_browser_active(void);
/* The scene's GL objects belong to an EGL context that suspend/resume threw
 * away: stop the scene so its poll re-opens it with fresh names. */
int  gpu_browser_context_stale(void);
int  gpu_browser_frame(double now_ms);

#endif /* PLAYER_UI_GPU_BROWSER_H */
