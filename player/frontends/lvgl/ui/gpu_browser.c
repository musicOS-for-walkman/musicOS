/* ui/gpu_browser.c - GPU row textures for the browser lists.
 *
 * The browser keeps its LVGL scroll container and its 14-row pool for input
 * (rows are invisible hit boxes in GPU mode); this scene paints the rows from
 * the page's BrowserItem data instead: a 12-slot texture atlas, one 480x92
 * canvas per row rendered on demand, and one quad per visible row.  The top
 * strip (global status bar + shell header) is captured from the LVGL frame
 * before the scene takes the surface, so it stays pixel-identical.
 */
#include "frontends/lvgl/ui/gpu_browser.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_geometry.h"
#include "frontends/lvgl/ui/ui_theme.h"

#include "frontends/lvgl/app/display_lvgl.h"
#include "musicos_platform/present.h"
#include "frontends/lvgl/visualizer/canvas.h"
#include "frontends/lvgl/ui/cover_thumbs.h"
#include "frontends/lvgl/ui/assets/note_icon.h"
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
#define SLOTS 12

static const UiFonts *g_fonts;
static GpuBrowserSrc g_src;
static int g_ready;
static unsigned g_prog, g_atlas, g_hdr_tex, g_vbo;
/* EGL context generation these GL names were created in (see
 * gpu_browser_context_stale()). */
static unsigned g_ctx_gen;
static int g_a_pos = -1, g_a_uv = -1, g_u_mvp = -1, g_u_tex = -1, g_u_uvr = -1;
static int g_row_h = 92;
static int g_atlas_h;
static int g_hdr_h;
static VisCanvas g_row;
static int g_owner[SLOTS];
static int g_pressed[SLOTS]; /* LVGL press state baked into the slot texture */
static int g_pin[SLOTS];   /* cover_thumbs pin held per atlas slot */
static char g_key[SLOTS][512]; /* key the pin belongs to */
static const uint8_t *g_hdr_pending;
static double g_last;

/* Scrolling non-row children (section label, empty hint). */
#define EXTRA_MAX 3
typedef struct {
    lv_obj_t *obj;
    unsigned tex;
    int tw, th;
    int ext_x, ext_y;   /* snapshot padding (shadow/outline) */
    int w, h;
    uint8_t *buf;
    int dirty;
    int uploaded;
    double last;
} Extra;
static Extra g_x[EXTRA_MAX];
static unsigned g_frames, g_row_renders;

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

static void blit_cover(VisCanvas *c, const lv_image_dsc_t *dsc)
{
    if (!dsc || !dsc->data) return;
    int sw = (int)dsc->header.w, sh = (int)dsc->header.h;
    int sstride = (int)dsc->header.stride;
    if (sw <= 0 || sh <= 0 || sstride <= 0) return;
    for (int y = 0; y < g_row_h; y++) {
        int sy = y * sh / g_row_h;
        const uint8_t *src = dsc->data + (size_t)sy * sstride;
        uint8_t *dst = c->data + (size_t)y * c->stride;
        for (int x = 0; x < g_row_h; x++) {
            int sx = x * sw / g_row_h;
            memcpy(dst + x * 4, src + sx * 4, 4);
        }
    }
}

/* The LVGL list rows draw a grey tile + the shared A8 note bitmap while a
 * cover is missing or still decoding.  The GPU atlas bypasses the row widgets,
 * so it has to paint that placeholder itself; otherwise a coverless track is
 * just a flat grey square (2026-11-06). */
static void draw_note_placeholder(VisCanvas *c, int tile)
{
    int sc = ui_scale();
    if (sc < 1) sc = 1;
    /* 1x rows use the 40 px asset, 2x rows the 80 px one at 1:1. */
    const lv_image_dsc_t *d = sc >= 2 ? &note_icon_80 : &note_icon_40;
    if (!c || !d->data || tile <= 0) return;
    const int want = 40;                    /* same 40/84 ratio as cover.c */
    int size = ui_sz(want);
    int x0 = ui_sz((tile - want) / 2);
    int y0 = ui_sz((tile - want) / 2);
    int sw = (int)d->header.w, sh = (int)d->header.h;
    int stride = (int)d->header.stride;
    if (sw <= 0 || sh <= 0 || stride <= 0) return;
    for (int dy = 0; dy < size; dy++) {
        int sy = dy * sh / size;
        const uint8_t *row = d->data + (size_t)sy * (size_t)stride;
        for (int dx = 0; dx < size; dx++) {
            int a = row[dx * sw / size];
            if (a)
                vis_canvas_px_blend(c, (x0 + dx) / sc, (y0 + dy) / sc,
                                    C_ART_INK_RGB, a);
        }
    }
}

static void render_row(int index, int slot, int pressed)
{
    GpuBrowserRow r;
    memset(&r, 0, sizeof r);
    if (g_src.row) g_src.row(g_src.ctx, index, &r);

    VisCanvas *c = &g_row;
    int playlist = g_src.style == GPU_ROW_PLAYLIST;
    /* Match the LVGL row: C_BG page, C_ART_BG lead tile, C_LINE_SOFT
     * separator.  A pressed row uses C_HOVER, exactly like
     * ui_style_pressed() does in the LVGL path; the queue row also keeps its
     * current-track highlight while the scene owns it.  Every colour comes
     * from ui_theme.h, so the two renderers cannot drift apart. */
    vis_canvas_clear(c, (pressed || (playlist && r.current)) ? C_HOVER_RGB
                                                             : C_BG_RGB);
    vis_canvas_fill_rect(c, 0, 0, g_row_h, g_row_h, C_ART_BG_RGB);
    if (playlist) {
        if (r.current) vis_canvas_fill_rect(c, 0, 14, 3, 56, C_ACCENT_ROW_RGB);
    } else {
        vis_canvas_fill_rect(c, 108, g_row_h - 1, 348, 1, C_LINE_SOFT_RGB);
    }

    /* Keep the pin for the lifetime of the slot and only swap it when the
     * slot now shows another item.  Releasing+re-acquiring on every re-render
     * leaves a window where pins==0 and the worker drops the request, which is
     * what made covers show up only after scrolling the row off and back. */
    /* An explicit sibling cover path identifies the art more precisely than
     * the album label group; use the same priority as cover_thumb_set_track_group. */
    const char *key = r.cover[0] ? r.cover : (r.group[0] ? r.group : r.track);
    if (g_pin[slot] >= 0 && strcmp(g_key[slot], key) != 0) {
        cover_thumbs_release(g_pin[slot]);
        g_pin[slot] = -1;
        g_key[slot][0] = 0;
    }
    if (g_pin[slot] < 0) {
        const char *explicit_key = r.cover[0]
            ? r.cover : (r.group[0] ? r.group : NULL);
        g_pin[slot] = cover_thumbs_acquire_key(explicit_key, r.cover, r.track,
                                               NULL);
        snprintf(g_key[slot], sizeof g_key[slot], "%s", key);
    }
    const lv_image_dsc_t *dsc = cover_thumbs_dsc(g_pin[slot]);
    if (!dsc && g_pin[slot] >= 0)
        cover_thumbs_ensure(g_pin[slot], r.cover, r.track);
    if (getenv("COVER_DEBUG") && !dsc)
        LOG_D("gpu-browser", "no cover idx=%d slot=%d pin=%d key=%.50s group=%.50s\n",
                index, slot, g_pin[slot],
                key + (strlen(key) > 40 ? strlen(key) - 40 : 0), r.group);
    if (dsc) blit_cover(c, dsc);

    VisText tx;
    vis_text_begin(c, &tx);
    if (playlist) {
        /* Same geometry as playlist_build_row(): 84 px art, title/artist at
         * x=100, and a two-line metadata column at the right edge (duration
         * above, track number below). */
        char num[16];
        snprintf(num, sizeof num, "%02d", r.number);
        uint32_t title_col = r.current ? C_ACCENT_RGB : C_TEXT_RGB;
        uint32_t sub_col = r.current ? C_MUTED_RGB
                                     : (r.passed ? C_PASSED_RGB : C_DIM_RGB);
        if (!dsc) draw_note_placeholder(c, g_row_h);
        vis_text_draw(&tx, g_fonts->text_lg, title_col,
                      100, 12, 282, r.title, LV_TEXT_ALIGN_LEFT);
        vis_text_draw(&tx, g_fonts->text_base, sub_col,
                      100, 49, 282, r.sub, LV_TEXT_ALIGN_LEFT);
        vis_text_draw(&tx, g_fonts->text_sm, sub_col, 398, 18, 60,
                      r.duration, LV_TEXT_ALIGN_RIGHT);
        vis_text_draw(&tx, g_fonts->text_sm, sub_col, 398, 46, 60, num,
                      LV_TEXT_ALIGN_RIGHT);
        vis_canvas_fill_rect(c, 100, g_row_h - 1, 356, 1, C_LINE_SOFT_RGB);
    } else {
        if (!dsc) {
            /* Track rows always get the note bitmap, even if a stale
             * BrowserItem lost its icon; nav rows keep their folder/audio
             * glyph. */
            if (r.track[0]) {
                draw_note_placeholder(c, g_row_h);
            } else if (r.icon[0]) {
                /* Same font and centring as the LVGL row
                 * (browser_bind_row() uses icon_3xl, centred in the 92 px lead
                 * tile with a +1 px nudge), so the icons do not change size
                 * between the transition and the scene. */
                int lh = lv_font_get_line_height(g_fonts->icon_3xl);
                int iy = (g_row_h - lh) / 2 + 1;
                vis_text_draw(&tx, g_fonts->icon_3xl, C_ART_INK_RGB, 0, iy, g_row_h,
                              r.icon, LV_TEXT_ALIGN_CENTER);
            }
        }
        /* No subtitle (artist/album rows) centres the title in the 92 px row,
         * exactly like browser_bind_row() does. */
        vis_text_draw(&tx, g_fonts->text_lg, C_STRONG_RGB, 108, r.sub[0] ? 16 : 29,
                      208, r.title, LV_TEXT_ALIGN_LEFT);
        vis_text_draw(&tx, g_fonts->text_base, C_DIM_RGB, 108, 52, 208, r.sub,
                      LV_TEXT_ALIGN_LEFT);
        vis_text_draw(&tx, g_fonts->text_base, C_MUTED_RGB, 320, 32, 116, r.value,
                      LV_TEXT_ALIGN_RIGHT);
        if (r.chevron)
            /* browser_bind_row() uses lv_font_montserrat_24 for the chevron. */
            vis_text_draw(&tx, ui_icon(24), C_CHEVRON_RGB, 440, 34, 24,
                          "\xEF\x81\x94", LV_TEXT_ALIGN_LEFT);
    }
    vis_text_end(&tx);

    glBindTexture(GL_TEXTURE_2D, g_atlas);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, slot * g_row_h, SCR_W, g_row_h,
                    GL_RGBA, GL_UNSIGNED_BYTE, c->data);
    g_owner[slot] = index;
    g_row_renders++;
}

int gpu_browser_open(const GpuBrowserSrc *src, const UiFonts *fonts,
                     const void *hdr, int hdr_h)
{
    if (!src || !fonts || !src->host || src->row_h <= 0) return -1;
    if (g_ready) return 0;
    g_fonts = fonts;
    g_src = *src;
    g_row_h = src->row_h;
    g_atlas_h = SLOTS * g_row_h;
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

    glGenTextures(1, &g_atlas);
    glBindTexture(GL_TEXTURE_2D, g_atlas);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SCR_W, g_atlas_h, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, NULL);

    glGenTextures(1, &g_hdr_tex);
    glBindTexture(GL_TEXTURE_2D, g_hdr_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SCR_W, g_hdr_h > 0 ? g_hdr_h : 1,
                 0, GL_RGBA, GL_UNSIGNED_BYTE, hdr);

    if (vis_canvas_init(&g_row, lv_screen_active(), 0, 0, SCR_W, g_row_h) != 0)
        return -1;
    lv_obj_add_flag(g_row.obj, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < SLOTS; i++) {
        g_owner[i] = -1;
        g_pressed[i] = 0;
        g_pin[i] = -1;
        g_key[i][0] = 0;
    }
    memset(g_x, 0, sizeof g_x);
    for (int i = 0; i < EXTRA_MAX; i++)
        g_x[i].obj = i < src->extra_count ? src->extras[i] : NULL;
    g_last = 0;
    g_frames = g_row_renders = 0;
    g_ctx_gen = present_context_gen();
    g_ready = 1;
    LOG_D("gpu-browser", "rows=%d row_h=%d header=%d style=%s\n",
            src->count, g_row_h, g_hdr_h,
            src->style == GPU_ROW_PLAYLIST ? "playlist" : "browser");
    return 0;
}

void gpu_browser_close(void)
{
    if (!g_ready) return;
    for (int i = 0; i < SLOTS; i++) {
        if (g_pin[i] >= 0) cover_thumbs_release(g_pin[i]);
        g_pin[i] = -1;
    }
    /* If suspend/resume replaced the EGL context, the names below belong to
     * the dead context.  Deleting them in the new context can hit names the
     * presenter has just created; just forget them instead. */
    int ctx_ok = present_context_gen() == g_ctx_gen;
    if (ctx_ok && present_gpu_begin() == 0) {
        glFinish();
        overlay_tex_release_gl();
        glBindTexture(GL_TEXTURE_2D, 0);
        if (g_atlas) glDeleteTextures(1, &g_atlas);
        if (g_hdr_tex) glDeleteTextures(1, &g_hdr_tex);
        if (g_prog) glDeleteProgram(g_prog);
        if (g_vbo) glDeleteBuffers(1, &g_vbo);
        g_atlas = g_hdr_tex = g_prog = g_vbo = 0;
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
        g_atlas = g_hdr_tex = g_prog = g_vbo = 0;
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
    g_src.count = count;
}

void gpu_browser_invalidate(void)
{
    for (int i = 0; i < SLOTS; i++) {
        if (g_pin[i] >= 0) cover_thumbs_release(g_pin[i]);
        g_owner[i] = -1;
        g_pressed[i] = 0;
        g_pin[i] = -1;
        g_key[i][0] = 0;
    }
}

void gpu_browser_refresh_header(const void *bgra)
{
    if (g_ready) g_hdr_pending = (const uint8_t *)bgra;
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
    g_last = now;

    lv_area_t a;
    lv_obj_get_coords(g_src.host, &a);
    int host_y = a.y1;
    /* Keep the real (possibly negative) offset: clamping it to 0 pinned the
     * rows during the elastic overscroll while the section label (drawn at
     * its live position) followed the finger. */
    int scroll = (int)lv_obj_get_scroll_y(g_src.host);
    int rows_y = host_y + g_src.list_top - scroll;
    int count = g_src.count;

    if (!gl_common_frame_begin()) return 0;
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

    /* Skip the rows that are entirely hidden behind the header strip, but
     * keep `rows_y` untouched: snapping it to the row grid made the first
     * row jump past the strip, so the band between the header and the row
     * area stayed black and rows vanished when they scrolled into it. */
    int first = 0;
    if (rows_y < g_hdr_h) {
        int delta = g_hdr_h - rows_y;
        first = delta / g_row_h;
        if (first > count) first = count;
    }
    for (int i = first; i < count; i++) {
        /* Rows are positioned by their index, not by their distance from
         * `first`: the latter shifted the whole list up by one row every time
         * a new row became fully hidden (visible as a jump while scrolling). */
        int y = rows_y + i * g_row_h;
        if (y >= SCR_H) break;
        if (y + g_row_h <= g_hdr_h) continue;
        int slot = i % SLOTS;
        int pressed = g_src.row_pressed ? g_src.row_pressed(g_src.ctx, i) : 0;
        if (g_owner[slot] != i || g_pressed[slot] != pressed) {
            render_row(i, slot, pressed);
            g_pressed[slot] = pressed;
        }
        float v0 = (float)(slot * g_row_h) / (float)g_atlas_h;
        float v1 = (float)((slot + 1) * g_row_h) / (float)g_atlas_h;
        draw_tex(g_atlas, 0, (float)y, SCR_W, (float)g_row_h, 0, v0, 1, v1, 0);
    }
    /* Section label / empty hint: LVGL objects that scroll with the list.
     * They are snapshotted here and drawn at their live coordinates, so they
     * move smoothly instead of being baked into the static header strip. */
    for (int i = 0; i < EXTRA_MAX; i++) {
        Extra *x = &g_x[i];
        if (!x->obj) continue;
        if (lv_obj_is_hidden(x->obj)) continue;
        if (!x->buf || x->dirty || now - x->last >= 100.0) {
            x->last = now;
            lv_draw_buf_t *b = lv_snapshot_take(x->obj, LV_COLOR_FORMAT_ARGB8888);
            if (!b) continue;
            int w = (int)b->header.w, h = (int)b->header.h;
            int stride = (int)b->header.stride;
            uint8_t *copy = malloc((size_t)w * h * 4);
            if (copy) {
                for (int y = 0; y < h; y++)
                    memcpy(copy + (size_t)y * w * 4,
                           b->data + (size_t)y * stride, (size_t)w * 4);
                free(x->buf);
                x->buf = copy;
                x->w = w;
                x->h = h;
                x->ext_x = (w - (int)lv_obj_get_width(x->obj)) / 2;
                x->ext_y = (h - (int)lv_obj_get_height(x->obj)) / 2;
                x->uploaded = 0;
            }
            lv_draw_buf_destroy(b);
            x->dirty = 0;
        }
        if (!x->buf) continue;
        lv_area_t xa;
        lv_obj_get_coords(x->obj, &xa);
        if (xa.y2 < g_hdr_h || xa.y1 > SCR_H) continue;
        if (!x->tex || x->tw != x->w || x->th != x->h || !x->uploaded) {
            gl_common_upload_rgba(&x->tex, &x->tw, &x->th, x->w, x->h, x->buf,
                                  1);
            x->uploaded = 1;
        }
        draw_tex(x->tex, (float)(xa.x1 - x->ext_x),
                 (float)(xa.y1 - x->ext_y), (float)x->w, (float)x->h,
                 0, 0, 1, 1, 1);
    }
    if (g_hdr_h > 0)
        draw_tex(g_hdr_tex, 0, 0, SCR_W, (float)g_hdr_h, 0, 0, 1, 1, 0);
    gl_common_frame_end(now);
    g_frames++;
    if (getenv("COVER_DEBUG") && g_frames % 60 == 0)
        LOG_D("gpu-browser", "frame=%u scroll=%d rows=%d\n", g_frames,
                scroll, count);
    return 1;
}
