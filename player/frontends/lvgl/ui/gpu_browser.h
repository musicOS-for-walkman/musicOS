/* ui/gpu_browser.h - GPU row-texture rendering for the browser lists. */
#ifndef PLAYER_UI_GPU_BROWSER_H
#define PLAYER_UI_GPU_BROWSER_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef enum {
    GPU_ROW_BROWSER = 0,
    GPU_ROW_PLAYLIST = 1,
} GpuRowStyle;

typedef struct {
    char title[128];
    char sub[128];
    char value[64];
    char icon[16];
    char cover[512];   /* sibling cover.jpg/cover.png path, may be empty */
    char track[512];   /* track path for embedded-cover fallback */
    char group[512];   /* album identity; all copies share one cover entry */
    int chevron;
    /* Playlist rows */
    int number;
    int current;
    int passed;
    char duration[16];
} GpuBrowserRow;

typedef struct {
    lv_obj_t *host;                 /* LVGL scroll container */
    int row_h;
    int list_top;                   /* row area offset inside host */
    GpuRowStyle style;
    /* LVGL objects inside the host that are not rows but must scroll with
     * them (the "N 首" section label, the empty hint).  The scene snapshots
     * them and draws them at their live coordinates. */
    lv_obj_t *extras[3];
    int extra_count;
    int count;
    void (*row)(void *ctx, int index, GpuBrowserRow *out);
    /* Optional: non-zero while item `index` is pressed.  The scene re-renders
     * that row texture immediately so tap feedback is not tied to the 1 s
     * data refresh. */
    int (*row_pressed)(void *ctx, int index);
    void *ctx;
} GpuBrowserSrc;

/* Starts a scene over `src`; `hdr` is the BGRA top strip (status + shell
 * header) captured by the caller, `hdr_h` its height.  Returns 0 on success. */
int  gpu_browser_open(const GpuBrowserSrc *src, const UiFonts *fonts,
                      const void *hdr, int hdr_h);
void gpu_browser_close(void);
/* Drop every cached row texture (e.g. a cover thumbnail just landed). */
void gpu_browser_invalidate(void);
/* The host list changed length (scan/shuffle) while the scene stays open. */
void gpu_browser_set_count(int count);
/* Re-upload the captured top strip from a fresh LVGL frame (bgra, 480 wide). */
void gpu_browser_refresh_header(const void *bgra);
int  gpu_browser_active(void);
/* The scene's GL objects belong to an EGL context that suspend/resume threw
 * away: stop the scene so its poll re-opens it with fresh names. */
int  gpu_browser_context_stale(void);
int  gpu_browser_frame(double now_ms);

#endif /* PLAYER_UI_GPU_BROWSER_H */
