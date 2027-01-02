/* ui/gpu_browser.c - GPU row textures for the browser lists and the queue.
 *
 * The pages keep their LVGL scroll container and row pool for input (rows are
 * invisible hit boxes in GPU mode); this scene paints the rows from the page's
 * data instead: one texture per visible row, painted on
 * demand (gpu_row.c), and one quad per row.  One more slot holds the heading
 * that stays at the top.  The top strip (global status bar + shell header) is
 * captured from the LVGL frame before the scene takes the surface, so it stays
 * pixel-identical.
 *
 * A list at rest draws nothing: frames follow a scroll, a touch, a changed row
 * or a repaint that LVGL reports for one of the copied objects.
 */
#include "frontends/lvgl/ui/gpu_browser.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_geometry.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include "frontends/lvgl/app/display_lvgl.h"
#include "musicos_platform/present.h"
#include "frontends/lvgl/ui/gpu_row.h"
#include "frontends/lvgl/ui/gl_common.h"
#include "frontends/lvgl/ui/gl_es2.h"
#include "frontends/lvgl/ui/overlay_tex.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Physical pixels, not design units: every coordinate the scenes consume comes
 * from lv_obj_get_coords()/lv_obj_get_width(), which are scaled.  Using the
 * design constants here put the whole scene in one quarter of a MUSICOS_SCALE=2
 * window (2026-11-26 report). */
#define SCR_W (UI_SCREEN_W * ui_scale())
#define SCR_H (UI_SCREEN_H * ui_scale())
/* More than the rows of one view, so that none is painted twice in a frame. */
#define ROWS  14
#define SLOTS (ROWS + 1)        /* and the heading at the top */
#define REST_MS  150.0          /* after the last scroll */
#define STALE_MS 100.0          /* between two copies of an extra */

static const UiFonts *g_fonts;
static GpuBrowserSrc g_src;
static int g_ready;
static unsigned g_prog, g_hdr_tex, g_vbo;
/* EGL context generation these GL names were created in (see
 * gpu_browser_context_stale()). */
static unsigned g_ctx_gen;
static int g_a_pos = -1, g_a_uv = -1, g_u_mvp = -1, g_u_tex = -1, g_u_uvr = -1;
static unsigned g_dim_tex;
static int g_hdr_h;
static VisCanvas g_row;
static struct {
    unsigned tex;
    int owner;          /* row in the texture, -1 = none */
    int pressed;
    int h;
    GpuRowCover cover;
} g_slot[SLOTS];
static const uint8_t *g_hdr_pending;
static double g_last;
/* What the last frame showed. */
static int g_scroll, g_pressed, g_dim, g_need_frame;
static double g_scroll_ms, g_now;
static int g_taking;            /* copying an extra reports repaints, too */

/* Children of the host that are not rows. */
#define EXTRA_MAX GPU_LIST_EXTRAS
typedef struct {
    lv_obj_t *obj;
    unsigned tex;
    int tw, th;
    int ext_x, ext_y;   /* snapshot padding (shadow/outline) */
    int w, h;
    uint8_t *buf;
    int dirty;          /* copy it now */
    int stale;          /* copy it when the list rests */
    int pressed;
    int uploaded;
    double last;
    lv_area_t at;       /* where it was drawn */
} Extra;
static Extra g_x[EXTRA_MAX];
static unsigned g_frames;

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

static void bind_quad(void)
{
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glEnableVertexAttribArray((unsigned)g_a_pos);
    glVertexAttribPointer((unsigned)g_a_pos, 2, GL_FLOAT, 0, 16, (const void *)0);
    glEnableVertexAttribArray((unsigned)g_a_uv);
    glVertexAttribPointer((unsigned)g_a_uv, 2, GL_FLOAT, 0, 16,
                          (const void *)(2 * sizeof(float)));
}

static void draw_tex(unsigned tex, float x, float y, float w, float h,
                     float u0, float v0, float u1, float v1, int blend)
{
    float m[16];
    gl_common_ortho_rect(m, x, y, w, h, SCR_W, SCR_H);
    if (blend) {
        glEnable(0x0BE2);
        glBlendFunc(0x0302, 0x0303);
    } else {
        glDisable(0x0BE2);
    }
    glUseProgram(g_prog);
    glUniformMatrix4fv(g_u_mvp, 1, 0, m);
    glUniform1i(g_u_tex, 0);
    glUniform4f(g_u_uvr, u0, v0, u1 - u0, v1 - v0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    bind_quad();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static int touches(const lv_area_t *a, const lv_area_t *b)
{
    return a->x1 <= b->x2 && b->x1 <= a->x2 && a->y1 <= b->y2 && b->y1 <= a->y2;
}

static void repaint_cb(lv_event_t *e)
{
    const lv_area_t *a = (const lv_area_t *)lv_event_get_param(e);
    if (!g_ready || g_taking || !a) return;
    for (int i = 0; i < EXTRA_MAX; i++)
        if (g_x[i].obj && touches(a, &g_x[i].at)) g_x[i].stale = 1;
}

/* The texture slot with row `index` as it should look now. */
static void render_row(int index, int slot)
{
    int pressed = index == g_pressed;
    if (g_slot[slot].owner == index && g_slot[slot].pressed == pressed) return;
    static UiListRow r;
    memset(&r, 0, sizeof r);
    r.w = UI_SCREEN_W;
    g_src.row(g_src.ctx, index, &r);
    gpu_row_paint(&g_row, &r, g_fonts, pressed, &g_slot[slot].cover);
    g_slot[slot].owner = index;
    g_slot[slot].pressed = pressed;
    g_slot[slot].h = ui_sz(ui_list_row_h(r.kind));
    /* A texture of its own and a new image each time: changing a part of one
     * that is still being shown makes the driver copy all of it first, which
     * cost the player about 40 ms per row. */
    glBindTexture(GL_TEXTURE_2D, g_slot[slot].tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SCR_W, g_slot[slot].h, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, g_row.data);
}

static void draw_row(int index, int slot, int y)
{
    render_row(index, slot);
    draw_tex(g_slot[slot].tex, 0, (float)y, SCR_W, (float)g_slot[slot].h,
             0, 0, 1, 1, 0);
}

int gpu_browser_open(const GpuBrowserSrc *src, const UiFonts *fonts,
                     const void *hdr, int hdr_h)
{
    if (!src || !fonts || !src->host || !src->row) return -1;
    if (g_ready) return 0;
    g_fonts = fonts;
    g_src = *src;
    g_hdr_h = hdr_h > 0 ? hdr_h : 0;
    if (present_gpu_begin() != 0) return -1;
    while (glGetError() != 0) { }

    g_prog = gl_common_link_program(VS, FS, "gpu-browser");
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
    overlay_tex_bind_gl(g_prog, g_vbo, g_a_pos, g_a_uv, g_u_mvp, g_u_tex,
                        g_u_uvr);

    glGenTextures(1, &g_hdr_tex);
    glBindTexture(GL_TEXTURE_2D, g_hdr_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SCR_W, g_hdr_h > 0 ? g_hdr_h : 1,
                 0, GL_RGBA, GL_UNSIGNED_BYTE, hdr);

    /* The page colour, 65 % opaque: leaves the rows at 35 %. */
    uint32_t bg = C_BG_RGB;
    uint8_t dim[4] = { (uint8_t)bg, (uint8_t)(bg >> 8), (uint8_t)(bg >> 16), 166 };
    int dim_w = 0, dim_h = 0;
    g_dim_tex = 0;
    gl_common_upload_rgba(&g_dim_tex, &dim_w, &dim_h, 1, 1, dim, 0);

    if (vis_canvas_init(&g_row, lv_screen_active(), 0, 0, UI_SCREEN_W,
                        UI_LROW_MAX_H) != 0)
        return -1;
    lv_obj_add_flag(g_row.obj, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < SLOTS; i++) {
        memset(&g_slot[i], 0, sizeof g_slot[i]);
        glGenTextures(1, &g_slot[i].tex);
        glBindTexture(GL_TEXTURE_2D, g_slot[i].tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        g_slot[i].owner = -1;
        g_slot[i].cover.pin = -1;
    }
    memset(g_x, 0, sizeof g_x);
    for (int i = 0; i < EXTRA_MAX; i++)
        g_x[i].obj = src->extras[i];
    g_last = 0;
    g_frames = 0;
    g_pressed = -1;
    g_dim = 0;
    g_need_frame = 1;
    g_scroll = (int)lv_obj_get_scroll_y(src->host);
    g_scroll_ms = -REST_MS;
    lv_display_add_event_cb(display_lv(), repaint_cb, LV_EVENT_INVALIDATE_AREA,
                            NULL);
    g_ctx_gen = present_context_gen();
    g_ready = 1;
    LOG_D("gpu-browser", "rows=%d header=%d\n", src->map.count, g_hdr_h);
    return 0;
}

void gpu_browser_close(void)
{
    if (!g_ready) return;
    lv_display_remove_event_cb_with_user_data(display_lv(), repaint_cb, NULL);
    for (int i = 0; i < SLOTS; i++) gpu_row_cover_release(&g_slot[i].cover);
    /* If suspend/resume replaced the EGL context, the names below belong to
     * the dead context.  Deleting them in the new context can hit names the
     * presenter has just created; just forget them instead. */
    int ctx_ok = present_context_gen() == g_ctx_gen;
    if (ctx_ok && present_gpu_begin() == 0) {
        glFinish();
        overlay_tex_release_gl();
        glBindTexture(GL_TEXTURE_2D, 0);
        for (int i = 0; i < SLOTS; i++) glDeleteTextures(1, &g_slot[i].tex);
        if (g_hdr_tex) glDeleteTextures(1, &g_hdr_tex);
        if (g_dim_tex) glDeleteTextures(1, &g_dim_tex);
        if (g_prog) glDeleteProgram(g_prog);
        if (g_vbo) glDeleteBuffers(1, &g_vbo);
        g_hdr_tex = g_dim_tex = g_prog = g_vbo = 0;
        for (int i = 0; i < EXTRA_MAX; i++) {
            if (g_x[i].tex) glDeleteTextures(1, &g_x[i].tex);
            free(g_x[i].buf);
            memset(&g_x[i], 0, sizeof g_x[i]);
        }
        /* Hand the surface back in the state the LVGL presenter expects.  The
         * quad VBO must not stay bound: the presenter passes client-side
         * vertex arrays, and with a buffer bound those pointers are treated
         * as byte offsets into it, so the GPU read unmapped memory, faulted
         * ("Page table not present") and every later frame failed with
         * GL_OUT_OF_MEMORY. */
        glUseProgram(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        if (g_a_pos >= 0) glDisableVertexAttribArray((unsigned)g_a_pos);
        if (g_a_uv >= 0) glDisableVertexAttribArray((unsigned)g_a_uv);
        glDisable(0x0BE2 /* GL_BLEND */);
        glFinish();
    }
    /* The row canvas is a hidden LVGL canvas with its own draw buffer.  Close
     * used to leave it allocated; every re-open overwrote g_row and leaked
     * ~480x92x4 bytes. */
    vis_canvas_destroy(&g_row);
    if (!ctx_ok) {
        /* Names belong to the dead context; drop them and make the floating
         * layer compositor forget its textures too (P1-03). */
        g_hdr_tex = g_dim_tex = g_prog = g_vbo = 0;
        overlay_tex_forget_gl();
    }
    /* CPU buffers are not GL objects: they leak when the context was lost and
     * the block above was skipped. */
    for (int i = 0; i < EXTRA_MAX; i++) {
        free(g_x[i].buf);
        memset(&g_x[i], 0, sizeof g_x[i]);
    }
    g_ready = 0;
}

int gpu_browser_active(void) { return g_ready; }

/* The GL objects belong to an EGL context that suspend/resume threw away.
 * Callers stop the scene so it re-opens with fresh names; drawing with the
 * stale ones only clears the surface to black. */
int gpu_browser_context_stale(void)
{
    return g_ready && present_context_gen() != g_ctx_gen;
}

void gpu_browser_set_count(int count)
{
    if (count < 0) count = 0;
    if (!g_src.map.y) g_src.map.count = count;
    g_need_frame = 1;
}

void gpu_browser_invalidate(void)
{
    for (int i = 0; i < SLOTS; i++) g_slot[i].owner = -1;
    g_need_frame = 1;
}

void gpu_browser_mark(const lv_obj_t *extra)
{
    for (int i = 0; i < EXTRA_MAX; i++)
        if (extra && g_x[i].obj == extra) g_x[i].dirty = 1;
}

void gpu_browser_set_dim(int on)
{
    if (g_dim != on) g_need_frame = 1;
    g_dim = on;
}

static int due_now(void)
{
    if (g_need_frame || g_hdr_pending || overlay_tex_visible()) return 1;
    for (int i = 0; i < EXTRA_MAX; i++)
        if (g_x[i].obj && g_x[i].dirty && !lv_obj_is_hidden(g_x[i].obj))
            return 1;
    return 0;
}

/* Something changed, or the waiting time of a copied object is over. */
static int frame_due(double now)
{
    if (due_now()) return 1;
    if (now - g_scroll_ms < REST_MS) return 0;
    for (int i = 0; i < EXTRA_MAX; i++)
        if (g_x[i].obj && g_x[i].stale && !lv_obj_is_hidden(g_x[i].obj) &&
            now - g_x[i].last >= STALE_MS) return 1;
    return 0;
}

int gpu_browser_idle(void)
{
    return g_ready && !due_now() && g_now - g_scroll_ms >= REST_MS &&
           lv_anim_count_running() == 0;
}

void gpu_browser_refresh_header(const void *bgra)
{
    if (g_ready) g_hdr_pending = (const uint8_t *)bgra;
}

static void extra_copy(Extra *x, double now)
{
    x->last = now;
    x->dirty = x->stale = 0;
    lv_obj_update_layout(x->obj);
    g_taking = 1;
    lv_draw_buf_t *b = lv_snapshot_take(x->obj, LV_COLOR_FORMAT_ARGB8888);
    g_taking = 0;
    if (!b) return;
    int w = (int)b->header.w, h = (int)b->header.h;
    uint8_t *copy = malloc((size_t)w * (size_t)h * 4);
    if (copy) {
        for (int y = 0; y < h; y++)
            memcpy(copy + (size_t)y * (size_t)w * 4,
                   b->data + (size_t)y * b->header.stride, (size_t)w * 4);
        free(x->buf);
        x->buf = copy;
        x->w = w;
        x->h = h;
        x->ext_x = (w - (int)lv_obj_get_width(x->obj)) / 2;
        x->ext_y = (h - (int)lv_obj_get_height(x->obj)) / 2;
        x->uploaded = 0;
    }
    lv_draw_buf_destroy(b);
}

static void draw_extra(Extra *x, double now)
{
    int pressed = ui_obj_pressed_deep(x->obj);
    if (!x->buf || x->dirty || pressed != x->pressed ||
        (x->stale && now - g_scroll_ms >= REST_MS && now - x->last >= STALE_MS)) {
        x->pressed = pressed;
        extra_copy(x, now);
    }
    if (!x->buf) return;
    lv_area_t a;
    lv_obj_get_coords(x->obj, &a);
    x->at = (lv_area_t){ a.x1 - x->ext_x, a.y1 - x->ext_y, a.x2 + x->ext_x,
                         a.y2 + x->ext_y };
    if (a.y2 < g_hdr_h || a.y1 > SCR_H) return;
    if (!x->tex || x->tw != x->w || x->th != x->h || !x->uploaded) {
        gl_common_upload_rgba(&x->tex, &x->tw, &x->th, x->w, x->h, x->buf, 1);
        x->uploaded = 1;
    }
    draw_tex(x->tex, (float)x->at.x1, (float)x->at.y1, (float)x->w, (float)x->h,
             0, 0, 1, 1, 1);
}

static int extra_pressed_changed(void)
{
    for (int i = 0; i < EXTRA_MAX; i++)
        if (g_x[i].obj && !lv_obj_is_hidden(g_x[i].obj) &&
            ui_obj_pressed_deep(g_x[i].obj) != g_x[i].pressed) return 1;
    return 0;
}

int gpu_browser_frame(double now)
{
    if (!g_ready) return 0;
    /* Stale context (suspend/resume) or panel off: the scene layer stops the
     * scene from its poll, so just skip the frame here. */
    if (present_context_gen() != g_ctx_gen) {
        overlay_tex_forget_gl();
        return 0;
    }
    if (display_is_paused()) return 0;
    if (now - g_last < 16.0) return 0;
    g_now = now;

    /* Keep the real (possibly negative) offset: clamping it to 0 pinned the
     * rows during the elastic overscroll while the objects drawn at their live
     * position followed the finger. */
    int scroll = (int)lv_obj_get_scroll_y(g_src.host);
    int pressed = g_src.pressed ? g_src.pressed(g_src.ctx) : -1;
    if (scroll != g_scroll) g_scroll_ms = now;
    if (scroll != g_scroll || pressed != g_pressed || extra_pressed_changed())
        g_need_frame = 1;
    g_scroll = scroll;
    g_pressed = pressed;
    if (!frame_due(now)) return 0;
    g_last = now;

    lv_area_t a;
    lv_obj_get_coords(g_src.host, &a);
    int host_y = a.y1;
    int rows_y = host_y + ui_sz(g_src.list_top) - scroll;
    int count = g_src.map.count;

    if (!gl_common_frame_begin()) return 0;
    g_need_frame = 0;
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

    int view = ui_un(g_hdr_h - rows_y);     /* list position below the strip */
    for (int i = ui_rowmap_at(&g_src.map, view); i >= 0 && i < count; i++) {
        /* Rows are positioned by their place in the list, not by their distance
         * from the first visible one: the latter shifted the whole list every
         * time a row became fully hidden (visible as a jump while scrolling). */
        int y = rows_y + ui_sz(ui_rowmap_y(&g_src.map, i));
        if (y >= SCR_H) break;
        draw_row(i, i % ROWS, y);
    }
    int head = view >= 0 ? ui_rowmap_head(&g_src.map, view) : -1;
    if (head >= 0) {
        render_row(head, ROWS);
        draw_row(head, ROWS, g_hdr_h + ui_sz(ui_rowmap_head_y(
                     &g_src.map, view, ui_un(g_slot[ROWS].h))));
    }
    if (g_dim)
        draw_tex(g_dim_tex, 0, (float)g_hdr_h, SCR_W, (float)(SCR_H - g_hdr_h),
                 0, 0, 1, 1, 1);
    for (int i = 0; i < EXTRA_MAX; i++)
        if (g_x[i].obj && !lv_obj_is_hidden(g_x[i].obj)) draw_extra(&g_x[i], now);
    if (g_hdr_h > 0)
        draw_tex(g_hdr_tex, 0, 0, SCR_W, (float)g_hdr_h, 0, 0, 1, 1, 0);
    gl_common_frame_end(now);
    g_frames++;
    return 1;
}
