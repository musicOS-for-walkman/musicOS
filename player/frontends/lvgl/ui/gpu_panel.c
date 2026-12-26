/* ui/gpu_panel.c - GPU scrolling for settings-style pages.
 *
 * Settings pages are not a virtualised pool: a handful of real LVGL widgets
 * (section labels, rows, switches, sliders) live as direct children of the
 * scroll host at absolute positions.  Instead of reimplementing their look,
 * snapshot each visible child into a texture and draw it at its current
 * coordinates; LVGL keeps handling input and the widgets keep their state.
 */
#include "frontends/lvgl/ui/gpu_panel.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_geometry.h"
#include "frontends/lvgl/ui/ui_theme.h"

#include "frontends/lvgl/app/display_lvgl.h"
#include "musicos_platform/present.h"
#include "frontends/lvgl/ui/gl_common.h"
#include "frontends/lvgl/ui/overlay_tex.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/visualizer/canvas.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "frontends/lvgl/ui/gl_es2.h"

/* Physical pixels, not design units: every coordinate the scenes consume comes
 * from lv_obj_get_coords()/lv_obj_get_width(), which are scaled.  Using the
 * design constants here put the whole scene in one quarter of a MUSICOS_SCALE=2
 * window (2026-11-26 report). */
#define SCR_W (UI_SCREEN_W * ui_scale())
#define SCR_H (UI_SCREEN_H * ui_scale())
#define SLOTS 64

typedef struct {
    lv_obj_t *obj;
    unsigned tex;
    int tex_w, tex_h;
    /* lv_snapshot_take() pads the buffer by the object's ext draw size (shadow
     * / outline) on every side, so the texture origin is (coords - ext). */
    int ext_x, ext_y;
    int w, h;
    uint8_t *buf;
    int dirty;      /* CPU snapshot needs (re)upload */
    int uploaded;   /* texture holds the current buf */
    int pressed_seen; /* LV_STATE_PRESSED on this child or a descendant */
    double last;
} Slot;

static const UiFonts *g_fonts;
static lv_obj_t *g_host;
static lv_obj_t *g_header;
static lv_obj_t *g_bg;
static unsigned g_bg_tex;
static int g_sheet;
static int g_hide_host;
static unsigned g_header_tex;
static int g_header_tex_w, g_header_tex_h, g_header_w, g_header_h;
static int g_header_ext_x, g_header_ext_y;
static uint8_t *g_header_buf;
static double g_header_last;
static int g_header_dirty;
static int g_header_pressed_seen;
static int g_ready;
static unsigned g_prog, g_vbo, g_hdr_tex;
/* EGL context generation the GL names above were created in.  A mem suspend
 * runs present_suspend() (eglTerminate) and present_resume() (present_init),
 * so every name below is stale after a resume. */
static unsigned g_ctx_gen;
static int g_a_pos = -1, g_a_uv = -1, g_u_mvp = -1, g_u_tex = -1, g_u_uvr = -1;
static int g_hdr_h;
static const uint8_t *g_hdr_pending;
static double g_last;
static int g_reset_pending;
static int g_debug_quads = -1;
static Slot g_s[SLOTS];

static const char *VS =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "uniform mat4 u_mvp;\n"
    "varying vec2 v_uv;\n"
    "void main() { v_uv = a_uv; gl_Position = u_mvp * vec4(a_pos, 0.0, 1.0); }\n";
static const char *FS =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec4 u_uvr;\n"
    "void main() {\n"
    "    vec4 t = texture2D(u_tex, u_uvr.xy + v_uv * u_uvr.zw);\n"
    "    gl_FragColor = vec4(t.bgr, t.a);\n"
    "}\n";

static void quad(float x, float y, float w, float h)
{
    float m[16] = {0};
    gl_common_ortho_rect(m, x, y, w, h, SCR_W, SCR_H);
    glUniformMatrix4fv(g_u_mvp, 1, 0, m);
}

static void draw_tex(unsigned tex, float x, float y, float w, float h)
{
    quad(x, y, w, h);
    glUniform1i(g_u_tex, 0);
    glUniform4f(g_u_uvr, 0, 0, 1, 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glEnableVertexAttribArray((unsigned)g_a_pos);
    glVertexAttribPointer((unsigned)g_a_pos, 2, GL_FLOAT, 0, 16, (const void *)0);
    glEnableVertexAttribArray((unsigned)g_a_uv);
    glVertexAttribPointer((unsigned)g_a_uv, 2, GL_FLOAT, 0, 16,
                          (const void *)(2 * sizeof(float)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

/* Debug aid: mark a snapshot quad's top-left corner so a screenshot tells
 * whether the quad or the pixels inside it are misplaced. */
static void debug_mark(float x, float y)
{
    glEnable(0x0C11);                       /* GL_SCISSOR_TEST */
    glScissor((int)x, SCR_H - (int)y - 4, 4, 4);
    glClearColor(1.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(0x0C11);
}

static void header_snapshot(void)
{
    if (!g_header) return;
    lv_draw_buf_t *buf = lv_snapshot_take(g_header, LV_COLOR_FORMAT_ARGB8888);
    if (!buf) return;
    int w = (int)buf->header.w, h = (int)buf->header.h;
    int stride = (int)buf->header.stride;
    uint8_t *copy = malloc((size_t)w * h * 4);
    if (!copy) {
        lv_draw_buf_destroy(buf);
        return;
    }
    for (int y = 0; y < h; y++)
        memcpy(copy + (size_t)y * w * 4, buf->data + (size_t)y * stride,
               (size_t)w * 4);
    lv_draw_buf_destroy(buf);
    free(g_header_buf);
    g_header_buf = copy;
    g_header_w = w;
    g_header_h = h;
    g_header_ext_x = (w - (int)lv_obj_get_width(g_header)) / 2;
    g_header_ext_y = (h - (int)lv_obj_get_height(g_header)) / 2;
    g_header_last = 0;
    g_header_dirty = 1;
}

static void slot_snapshot(Slot *s)
{
    lv_draw_buf_t *buf = lv_snapshot_take(s->obj, LV_COLOR_FORMAT_ARGB8888);
    if (!buf) return;
    int w = (int)buf->header.w, h = (int)buf->header.h;
    int stride = (int)buf->header.stride;
    uint8_t *copy = malloc((size_t)w * h * 4);
    if (!copy) {
        lv_draw_buf_destroy(buf);
        return;
    }
    for (int y = 0; y < h; y++)
        memcpy(copy + (size_t)y * w * 4, buf->data + (size_t)y * stride,
               (size_t)w * 4);
    lv_draw_buf_destroy(buf);
    free(s->buf);
    s->buf = copy;
    s->w = w;
    s->h = h;
    s->ext_x = (w - (int)lv_obj_get_width(s->obj)) / 2;
    s->ext_y = (h - (int)lv_obj_get_height(s->obj)) / 2;
    s->dirty = 1;
    s->uploaded = 0;
}

static Slot *slot_for(lv_obj_t *obj)
{
    for (int i = 0; i < SLOTS; i++)
        if (g_s[i].obj == obj) return &g_s[i];
    for (int i = 0; i < SLOTS; i++)
        if (!g_s[i].obj) return &g_s[i];
    return NULL;
}

static void slot_release(Slot *s)
{
    if (s->tex) glDeleteTextures(1, &s->tex);
    free(s->buf);
    memset(s, 0, sizeof *s);
}

void gpu_panel_invalidate(void)
{
    for (int i = 0; i < SLOTS; i++) g_s[i].dirty = 1;
    g_header_dirty = 1;
}

void gpu_panel_reset(void)
{
    /* Deferred: releasing textures needs a current GL context. */
    if (g_ready) g_reset_pending = 1;
}

int gpu_panel_open(lv_obj_t *host, lv_obj_t *header, const UiFonts *fonts,
                   const void *hdr, int hdr_h)
{
    if (!fonts || g_ready) return -1;
    g_host = host;
    g_header = header;
    g_fonts = fonts;
    g_hdr_h = hdr_h;
    g_bg = NULL;
    g_bg_tex = 0;
    g_sheet = 0;
    g_hide_host = 0;
    if (present_gpu_begin() != 0) return -1;

    g_prog = gl_common_link_program(VS, FS, "gpu-panel");
    if (!g_prog) return -1;
    g_a_pos = glGetAttribLocation(g_prog, "a_pos");
    g_a_uv = glGetAttribLocation(g_prog, "a_uv");
    g_u_mvp = glGetUniformLocation(g_prog, "u_mvp");
    g_u_tex = glGetUniformLocation(g_prog, "u_tex");
    g_u_uvr = glGetUniformLocation(g_prog, "u_uvr");

    g_vbo = gl_common_create_unit_quad_vbo();
    if (!g_vbo) {
        glDeleteProgram(g_prog);
        g_prog = 0;
        return -1;
    }

    glGenTextures(1, &g_hdr_tex);
    glBindTexture(GL_TEXTURE_2D, g_hdr_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SCR_W, g_hdr_h > 0 ? g_hdr_h : 1,
                 0, GL_RGBA, GL_UNSIGNED_BYTE, hdr);

    overlay_tex_bind_gl(g_prog, g_vbo, g_a_pos, g_a_uv, g_u_mvp, g_u_tex,
                        g_u_uvr);
    memset(g_s, 0, sizeof g_s);
    g_header_pressed_seen = 0;
    g_last = 0;
    if (g_debug_quads < 0)
        g_debug_quads = getenv("PANEL_DEBUG_QUADS") ? 1 : 0;
    g_ctx_gen = present_context_gen();
    g_ready = 1;
    LOG_I("gpu-panel", "host=%p header=%d\n", (void *)host, g_hdr_h);
    return 0;
}

static int bg_capture(void)
{
    if (!g_bg) return -1;
    if (g_host && g_hide_host) lv_obj_add_flag(g_host, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(g_bg);
    display_force_redraw();
    const uint8_t *fb = display_fb();
    int rc = 0;
    if (!fb) {
        rc = -1;
    } else {
        if (!g_bg_tex) glGenTextures(1, &g_bg_tex);
        glBindTexture(GL_TEXTURE_2D, g_bg_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SCR_W, SCR_H, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, fb);
    }
    if (g_host && g_hide_host) lv_obj_clear_flag(g_host, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(g_bg);
    return rc;
}

int gpu_panel_open_sheet(lv_obj_t *bg, lv_obj_t *host, const UiFonts *fonts,
                         int hide_host)
{
    if (!bg || !fonts || g_ready) return -1;
    if (gpu_panel_open(host, NULL, fonts, NULL, 0) != 0) return -1;
    g_bg = bg;
    g_sheet = 1;
    g_hide_host = hide_host ? 1 : 0;
    if (bg_capture() != 0) {
        gpu_panel_close();
        return -1;
    }
    LOG_I("gpu-panel", "sheet bg=%p host=%p hide=%d\n", (void *)bg,
          (void *)host, g_hide_host);
    return 0;
}

int gpu_panel_is_sheet(void) { return g_ready && g_sheet; }

void gpu_panel_close(void)
{
    if (!g_ready) return;
    int ctx_ok = present_context_gen() == g_ctx_gen;
    if (ctx_ok && present_gpu_begin() == 0) {
        overlay_tex_release_gl();
        glBindTexture(GL_TEXTURE_2D, 0);
        for (int i = 0; i < SLOTS; i++) slot_release(&g_s[i]);
        if (g_hdr_tex) glDeleteTextures(1, &g_hdr_tex);
        if (g_bg_tex) glDeleteTextures(1, &g_bg_tex);
        if (g_header_tex) glDeleteTextures(1, &g_header_tex);
        free(g_header_buf);
        g_header_buf = NULL;
        g_header_tex = 0;
        g_header_tex_w = g_header_tex_h = 0;
        if (g_prog) glDeleteProgram(g_prog);
        if (g_vbo) glDeleteBuffers(1, &g_vbo);
        g_hdr_tex = g_bg_tex = g_prog = g_vbo = 0;
        /* Hand the surface back in the state the LVGL presenter expects: the
         * quad VBO must not stay bound, or the presenter's client-side
         * vertex arrays become offsets into it and the GPU faults. */
        glUseProgram(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        if (g_a_pos >= 0) glDisableVertexAttribArray((unsigned)g_a_pos);
        if (g_a_uv >= 0) glDisableVertexAttribArray((unsigned)g_a_uv);
        glDisable(GL_BLEND);
        glFinish();
    } else if (!ctx_ok) {
        for (int i = 0; i < SLOTS; i++) {
            free(g_s[i].buf);
            memset(&g_s[i], 0, sizeof g_s[i]);
        }
        free(g_header_buf);
        g_header_buf = NULL;
        g_hdr_tex = g_header_tex = g_bg_tex = g_prog = g_vbo = 0;
        g_header_tex_w = g_header_tex_h = 0;
    }
    g_ready = 0;
    g_host = NULL;
    g_bg = NULL;
    g_sheet = 0;
    g_hide_host = 0;
}

int gpu_panel_active(void) { return g_ready; }

/* True when the scene still holds GL objects from a context that no longer
 * exists (mem suspend/resume).  Callers must stop the scene so it re-opens
 * against the new context: a frame drawn with the stale names only clears the
 * surface to black, and display_gpu_render() keeps LVGL from repainting. */
int gpu_panel_context_stale(void)
{
    return g_ready && present_context_gen() != g_ctx_gen;
}

void gpu_panel_set_header(const void *bgra) { g_hdr_pending = (const uint8_t *)bgra; }

int gpu_panel_frame(double now_ms)
{
    if (!g_ready) return 0;
    /* Never draw on the dead context: the scene layer stops us and re-opens
     * with fresh objects on the next poll. */
    if (present_context_gen() != g_ctx_gen) {
        /* The context is gone: drop the compositor's stale texture ids before
         * the scene layer re-opens us (P1-03). */
        overlay_tex_forget_gl();
        return 0;
    }
    /* Panel off: the surface still belongs to the scene, but there is nothing
     * to show; skip the 60 fps clear/draw/swap like gpu_home and the FFT
     * visualizer do. */
    if (display_is_paused()) return 0;
    if (now_ms - g_last < 16.0) return 0;
    g_last = now_ms;

    if (!gl_common_frame_begin()) return 0;
    if (g_reset_pending) {
        g_reset_pending = 0;
        for (int i = 0; i < SLOTS; i++) slot_release(&g_s[i]);
        g_header_dirty = 1;
    }
    if (g_hdr_pending && g_hdr_h > 0) {
        glBindTexture(GL_TEXTURE_2D, g_hdr_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SCR_W, g_hdr_h, GL_RGBA,
                        GL_UNSIGNED_BYTE, g_hdr_pending);
        g_hdr_pending = NULL;
    }
    glViewport(0, 0, SCR_W, SCR_H);
    glDisable(0x0B71);
    ui_theme_clear_gl();
    glClear(GL_COLOR_BUFFER_BIT);
    /* The background quad must use this panel's shader/VBO state.  Drawing
     * it before glUseProgram picked up whatever program the previous scene
     * left current; with no host (the static m3u drawer) that produced a
     * vertically flipped full-screen texture. */
    glUseProgram(g_prog);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (g_sheet && g_bg_tex)
        draw_tex(g_bg_tex, 0, 0, SCR_W, SCR_H);
    if (!g_host) {
        gl_common_frame_end(now_ms);
        return 1;
    }

    lv_area_t ha;
    lv_obj_get_coords(g_host, &ha);

    /* Re-snapshotting every visible widget at 10 Hz made a frame pay for a
     * dozen LVGL renders at once; uploads were repeated every frame as well
     * (12 x 176 KB).  Bound both: a couple of stale widgets per frame in
     * round-robin order, and uploads only when the pixels changed. */
    static int rr;
    static int last_scroll;
    int scroll_y = (int)lv_obj_get_scroll_y(g_host);
    int scrolling = scroll_y != last_scroll;
    last_scroll = scroll_y;
    int budget = scrolling ? 0 : 2;

    uint32_t n = lv_obj_get_child_count(g_host);
    /* Free slots whose widget left the host before drawing: otherwise a new
     * page with more children than free slots could not allocate any and the
     * first frame after a page switch drew only part of the page. */
    for (int i = 0; i < SLOTS; i++) {
        Slot *s = &g_s[i];
        if (!s->obj) continue;
        int still = 0;
        for (uint32_t k = 0; k < n; k++)
            if (lv_obj_get_child(g_host, (int32_t)k) == s->obj) { still = 1; break; }
        if (!still) slot_release(s);
    }
    if (g_sheet) {
        int cw = (int)(ha.x2 - ha.x1 + 1);
        int ch = (int)(ha.y2 - ha.y1 + 1);
        if (cw > 0 && ch > 0) {
            glEnable(0x0C11);
            glScissor((int)ha.x1, SCR_H - (int)ha.y2 - 1, cw, ch);
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(g_host, (int32_t)i);
        if (!c || lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_area_t a;
        lv_obj_get_coords(c, &a);
        if (a.y2 < ha.y1 || a.y1 > ha.y2) continue;
        /* A child taller than a few screens (a wrapped log/text block) would
         * need a snapshot buffer of tens of megabytes; refuse it instead of
         * allocating and drawing nothing. */
        if ((long)(a.x2 - a.x1 + 1) * (a.y2 - a.y1 + 1) > 1200000L) {
            static int warned;
            if (!warned) {
                warned = 1;
                LOG_I("gpu-panel", "skipping oversized child %ldx%ld\n",
                        (long)(a.x2 - a.x1 + 1), (long)(a.y2 - a.y1 + 1));
            }
            continue;
        }
        Slot *s = slot_for(c);
        if (!s) continue;
        if (s->obj != c) {
            s->obj = c;
            s->pressed_seen = 0;
        }
        /* Press feedback must not wait for the 10 Hz snapshot round-robin,
         * which is why a normal tap (often <100 ms) used to show nothing. */
        int pressed = ui_obj_pressed_deep(c);
        int press_changed = pressed != s->pressed_seen;
        if (press_changed) {
            s->pressed_seen = pressed;
            s->dirty = 1;
        }
        /* Most settings rows are static.  Re-snapshotting every 100 ms kept
         * two LVGL renders per frame running forever, which competed with
         * scrolling on the single-core player.  500 ms is still fast enough
         * for scan progress/storage numbers and cuts that CPU by 5x; press
         * feedback and page changes still snapshot immediately. */
        int want = !s->buf || s->dirty || now_ms - s->last >= 500.0;
        if (want && (!s->buf || budget > 0 || press_changed)) {
            if (s->buf && !press_changed) budget--;
            s->last = now_ms;
            slot_snapshot(s);
        }
        if (!s->buf) continue;
        if (!s->tex || s->tex_w != s->w || s->tex_h != s->h || !s->uploaded) {
            gl_common_upload_rgba(&s->tex, &s->tex_w, &s->tex_h, s->w, s->h,
                                  s->buf, 1);
            s->uploaded = 1;
        }
        s->dirty = 0;
        draw_tex(s->tex, (float)(a.x1 - s->ext_x), (float)(a.y1 - s->ext_y),
                 (float)s->w, (float)s->h);
        if (g_debug_quads)
            debug_mark((float)(a.x1 - s->ext_x), (float)(a.y1 - s->ext_y));
    }

    if (g_sheet) glDisable(0x0C11);
    glDisable(GL_BLEND);
    if (g_hdr_h > 0) draw_tex(g_hdr_tex, 0, 0, SCR_W, (float)g_hdr_h);
    /* Header buttons (back/close/gear) have the same pressed style as rows;
     * snapshot the header as soon as one is touched instead of waiting for
     * the 1 s refresh. */
    int hdr_pressed = g_header ? ui_obj_pressed_deep(g_header) : 0;
    int hdr_press_changed = hdr_pressed != g_header_pressed_seen;
    if (hdr_press_changed) {
        g_header_pressed_seen = hdr_pressed;
        g_header_last = 0;
    }
    if (g_header && (!g_header_buf || hdr_press_changed ||
                     (!scrolling && now_ms - g_header_last >= 1000.0))) {
        header_snapshot();
        g_header_last = now_ms;
    }
    if (g_header_buf) {
        if (!g_header_tex || g_header_tex_w != g_header_w ||
            g_header_tex_h != g_header_h || g_header_dirty) {
            gl_common_upload_rgba(&g_header_tex, &g_header_tex_w,
                                  &g_header_tex_h, g_header_w, g_header_h,
                                  g_header_buf, 1);
            g_header_dirty = 0;
        }
        lv_area_t ha2;
        lv_obj_get_coords(g_header, &ha2);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        draw_tex(g_header_tex, (float)(ha2.x1 - g_header_ext_x),
                 (float)(ha2.y1 - g_header_ext_y),
                 (float)g_header_w, (float)g_header_h);
        glDisable(GL_BLEND);
    }
    gl_common_frame_end(now_ms);
    return 1;
}
