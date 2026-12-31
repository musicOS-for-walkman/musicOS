/* display_lvgl.c - see display_lvgl.h.
 *
 * The framebuffer is one screen and there is one player, so file scope is
 * enough; main.c reaches it through the accessors below.
 */
#include "frontends/lvgl/app/display_lvgl.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/pathcfg.h"
#include "musicos_platform/present.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "frontends/lvgl/ui/ui_theme.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Allocated for the factor this run actually uses.  The old array was sized
 * for UI_SCALE_MAX, so every 1x device carried a 960x1600x4 (6.1 MB) buffer in
 * BSS to render 480x800 (2026-11-24 review MNT-03 ⑦). */
static uint8_t *g_fb;
static size_t g_fb_bytes;
static lv_display_t *g_disp;
static int g_use_egl;
static int g_present_paused;
static int g_gpu_render;
static unsigned g_commits;
/* Bumped on every LVGL flush request, including the ones the GPU scene
 * swallows.  A scene that idle-skips its frame can compare this with the value
 * it saw last frame to notice that the UI changed underneath it - the only
 * signal that covers clock ticks, battery, volume keys, async cover loads and
 * page transitions without enumerating every widget update
 * (2026-11-26 review P1-03). */
static unsigned g_dirty_seq;

unsigned display_lvgl_dirty_seq(void) { return g_dirty_seq; }

/* Anything that marks an area for redraw bumps the sequence.  This must hang
 * off the *invalidation* event, not flush_cb(): while a GPU scene owns the
 * surface the refresh timer is parked for an hour, so flush_cb() never runs
 * and a settled scene could not tell that the clock, battery, volume or a
 * late cover changed (2026-11-26 follow-up review F-03).  DIRECT render mode
 * sends LV_EVENT_INVALIDATE_AREA; FULL mode sends LV_EVENT_REFR_REQUEST, so
 * both are wired. */
static void dirty_event_cb(lv_event_t *e) {
    (void)e;
    g_dirty_seq++;
}

void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    g_dirty_seq++;
    if (g_present_paused || g_gpu_render) {
        lv_display_flush_ready(disp);
        return;
    }
    if (g_use_egl) {
        int32_t w = lv_area_get_width(area);
        int32_t h = lv_area_get_height(area);
        if (w > 0 && h > 0) {
            int stride = lv_display_get_horizontal_resolution(disp);
            uint8_t *p = px_map + ((size_t)area->y1 * stride + area->x1) * 4;
            if (w == stride)
                present_upload_rect_bgra(p, area->x1, area->y1, w, h);
            else
                present_upload_rect_bgra_pitch(p, stride * 4, area->x1, area->y1, w, h);
            if (lv_display_flush_is_last(disp)) {
                present_commit();
                g_commits++;
            }
        }
    }
    lv_display_flush_ready(disp);
}

void display_create(int use_egl) {
    g_use_egl = use_egl;
    /* 1x or 2x: the browser picks it from devicePixelRatio, the desktop uses 1. */
    const char *s = getenv("MUSICOS_SCALE");
    ui_scale_set(s && s[0] ? atoi(s) : 1);
    int dw = UI_DESIGN_W * ui_scale();
    int dh = UI_DESIGN_H * ui_scale();
    size_t need = (size_t)dw * (size_t)dh * 4u;
    if (need > g_fb_bytes) {
        /* 64-byte alignment for the presenter's row copies. */
        void *p = NULL;
        if (posix_memalign(&p, 64, (need + 63u) & ~(size_t)63u) != 0 || !p) {
            LOG_I("display", "cannot allocate a %zux buffer\n", need);
            return;
        }
        free(g_fb);
        g_fb = (uint8_t *)p;
        g_fb_bytes = need;
    }
    g_disp = lv_display_create(dw, dh);
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_ARGB8888);
    lv_display_set_buffers(g_disp, g_fb, NULL, g_fb_bytes,
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(g_disp, flush_cb);
    lv_display_add_event_cb(g_disp, dirty_event_cb, LV_EVENT_INVALIDATE_AREA,
                            NULL);
    lv_display_add_event_cb(g_disp, dirty_event_cb, LV_EVENT_REFR_REQUEST, NULL);
    LOG_I("display", "%dx%d (scale %d)\n",
            (int)lv_display_get_horizontal_resolution(g_disp),
            (int)lv_display_get_vertical_resolution(g_disp), ui_scale());
}

/* ---- font family preference (font.conf, ADR-0089) ------------------- */

static int font_conf_path(char *out, size_t cap) {
    const char *dir = music_config_dir();
    if (!dir || !dir[0]) return -1;
    snprintf(out, cap, "%s/font.conf", dir);
    return 0;
}

int ui_font_prefer_oem(void) {
    char path[320];
    if (font_conf_path(path, sizeof(path)) != 0) return 0;
    FILE *f = fopen(path, "re");
    if (!f) return 0;
    char line[128];
    int on = 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "oem=", 4)) on = atoi(line + 4) ? 1 : 0;
    }
    fclose(f);
    return on;
}

int ui_font_set_prefer_oem(int on) {
    char path[320];
    if (font_conf_path(path, sizeof(path)) != 0) return -1;
    (void)fsutil_mkdir_p(music_config_dir());
    /* Atomic: this file is read at the next start to pick the font chain, so a
     * power cut between truncate and write left an empty file and silently
     * reset the preference (2026-11-24 review MNT-03). */
    if (fsutil_write_atomic_fmt(path, "oem=%d\n", on ? 1 : 0) != 0) {
        LOG_I("display", "write %s failed\n", path);
        return -1;
    }
    return 0;
}

/* The stock Walkman family is split over three files: SST UI carries the
 * Latin letters and digits, DFHei the Chinese (its ASCII glyphs are empty
 * outlines and it has no CJK punctuation), and SSTJpPro the CJK punctuation,
 * kana and the map arrow.  Order matters: DFHei must never be primary. */
static const char *const OEM_FACES[] = {
    "SSTUI-Roman.ttf",
    "DFHeiW5-A-SONY-CTC.ttf",
    "SSTJpPro-Regular.otf",
};
#define OEM_FACE_COUNT (sizeof(OEM_FACES) / sizeof(OEM_FACES[0]))

/* Append one readable, not-yet-listed path.  Returns 1 when it was added. */
static int chain_add(const char *list[], int *n, int max,
                     char store[][UI_FONT_PATH_MAX], const char *path) {
    if (!path || !path[0] || *n >= max) return 0;
    if (access(path, R_OK) != 0) return 0;
    for (int i = 0; i < *n; i++)
        if (!strcmp(list[i], path)) return 0;
    int idx = *n;
    snprintf(store[idx], UI_FONT_PATH_MAX, "%s", path);
    list[idx] = store[idx];
    *n = idx + 1;
    return 1;
}

/* Same, for a ':'-separated list of paths. */
static void chain_add_list(const char *list[], int *n, int max,
                           char store[][UI_FONT_PATH_MAX], const char *arg) {
    while (arg && *arg) {
        const char *sep = strchr(arg, ':');
        size_t len = sep ? (size_t)(sep - arg) : strlen(arg);
        char one[UI_FONT_PATH_MAX];
        if (len > 0 && len < sizeof(one)) {
            memcpy(one, arg, len);
            one[len] = '\0';
            chain_add(list, n, max, store, one);
        }
        if (!sep) break;
        arg = sep + 1;
    }
}

/* Append the stock Walkman three-face chain (SST UI -> DFHei -> SSTJpPro)
 * from read-only /system (or MUSICOS_OEM_FONT_DIR). */
static void chain_add_oem(const char *list[], int *n, int max,
                          char store[][UI_FONT_PATH_MAX]) {
    const char *dir = getenv("MUSICOS_OEM_FONT_DIR");
    if (!dir || !dir[0]) dir = "/system/vendor/sony/lib/fonts";
    for (size_t i = 0; i < OEM_FACE_COUNT && *n < max; i++) {
        char path[UI_FONT_PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", dir, OEM_FACES[i]);
        chain_add(list, n, max, store, path);
    }
}

const char *ui_find_font(const char *arg) {
    static char store[UI_FONT_CHAIN_MAX][UI_FONT_PATH_MAX];
    static char chain[UI_FONT_CHAIN_MAX * (UI_FONT_PATH_MAX + 1)];
    const char *list[UI_FONT_CHAIN_MAX];
    int n = 0;

    /* font.conf's "prefer the stock family" prepends the OEM faces; an
     * explicit --font then becomes the last fallback (it still covers the few
     * characters the stock faces lack). */
    if (ui_font_prefer_oem())
        chain_add_oem(list, &n, UI_FONT_CHAIN_MAX, store);
    if (arg && arg[0]) chain_add_list(list, &n, UI_FONT_CHAIN_MAX, store, arg);

    if (n == 0) {
        /* MUSICOS_FONT is the documented name; SPIKE_FONT is the old one. */
        const char *env = getenv("MUSICOS_FONT");
        if (!env || !env[0]) env = getenv("SPIKE_FONT");
        if (env && env[0]) chain_add_list(list, &n, UI_FONT_CHAIN_MAX, store, env);
    }

    if (n == 0) {
        /* Defaults: the first readable one is the primary, the rest stay as
         * extra fallbacks only for the desktop build. */
        static const char *const cands[] = {
            "/tmp/musicos-player-font.otf",
            "/contents/pal/fonts/launcher-font.otf",
            "/contents/chrono/fonts/clock-medium.ttf",
#ifdef MUSICOS_HOST
            /* Desktop fallbacks; override with --font or MUSICOS_FONT. */
            "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/adobe-source-han-sans/SourceHanSansCN-Regular.otf",
            "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
            "/System/Library/Fonts/PingFang.ttc",
            "/System/Library/Fonts/STHeiti Medium.ttc",
#endif
            NULL
        };
        for (int i = 0; cands[i]; i++)
            if (chain_add(list, &n, UI_FONT_CHAIN_MAX, store, cands[i])) break;
    }

    /* Fresh device without a user-supplied font.otf: fall back automatically
     * to the stock Walkman fonts on read-only /system so Latin + CJK render
     * out of the box without shipping proprietary fonts in the rootfs. */
    if (n == 0)
        chain_add_oem(list, &n, UI_FONT_CHAIN_MAX, store);

    if (n == 0) return NULL;
    size_t used = 0;
    chain[0] = '\0';
    for (int i = 0; i < n; i++) {
        int w = snprintf(chain + used, sizeof(chain) - used, "%s%s",
                         i ? ":" : "", list[i]);
        if (w < 0 || (size_t)w >= sizeof(chain) - used) break;
        used += (size_t)w;
    }
    return chain;
}

lv_display_t *display_lv(void) { return g_disp; }
uint8_t *display_fb(void) { return g_fb; }
size_t display_fb_size(void) { return g_fb_bytes; }
void display_set_paused(int paused) { g_present_paused = paused; }
int display_is_paused(void) { return g_present_paused; }
void display_set_gpu_render(int on) { g_gpu_render = on ? 1 : 0; }
int display_gpu_render(void) { return g_gpu_render; }

void display_force_redraw(void) {
    if (!g_disp) return;
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(g_disp);
}
unsigned display_commits(void) { return g_commits; }
