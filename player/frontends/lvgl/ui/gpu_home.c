/* ui/gpu_home.c - see ui/gpu_home.h.
 *
 * One textured quad per visual block, positioned from the widget's live LVGL
 * coordinates.  The pull layout therefore stays the single source of truth:
 * this file does not repeat the breakpoint maths, it only reads what
 * page_pull.c / page_nowplaying.c / page_quick.c already wrote.
 *
 * Snapshots are the expensive part (FreeType + cover pixels), so each block
 * has its own refresh interval and only a few are retaken per frame.  The
 * transport row is split into its live pieces (times/format/progress/thumb/
 * controls) so the bar and format line can move inside the row without a
 * snapshot retake.
 */
#include "frontends/lvgl/ui/gpu_home.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_geometry.h"
#include "frontends/lvgl/ui/ui_theme.h"

#include "frontends/lvgl/app/display_lvgl.h"
#include "musicos_platform/present.h"
#include "frontends/lvgl/ui/gl_common.h"
#include "frontends/lvgl/ui/gl_es2.h"
#include "frontends/lvgl/ui/overlay_tex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Physical pixels, not design units: every coordinate the scenes consume comes
 * from lv_obj_get_coords()/lv_obj_get_width(), which are scaled.  Using the
 * design constants here put the whole scene in one quarter of a MUSICOS_SCALE=2
 * window (2026-11-26 report). */
#define SCR_W (UI_SCREEN_W * ui_scale())
#define SCR_H (UI_SCREEN_H * ui_scale())
#define MAX_SNAPSHOTS_PER_FRAME 3

typedef enum {
    PART_STATUS = 0,
    PART_COVER,
    PART_COMPACT_ALBUM,
    PART_COMPACT_ARTIST,
    PART_COMPACT_FORMAT,
    PART_TITLE_COMPACT,
    PART_MASK_CL,
    PART_MASK_CR,
    PART_EXPANDED_ALBUM,
    PART_EXPANDED_ARTIST,
    PART_TITLE_EXPANDED,
    PART_MASK_EL,
    PART_MASK_ER,
    PART_CONTROLS,
    PART_ELAPSED,
    PART_TOTAL,
    PART_FORMAT,
    PART_PROGRESS,
    PART_THUMB,
    PART_QHEADER,
    PART_TILES,
    PART_MINI,
    PART_COUNT
} PartKind;

typedef struct {
    PartKind kind;
    lv_obj_t *obj;
    lv_obj_t *dup;       /* second marquee label, same texture */
    lv_obj_t *clip;
    int fixed;           /* draw at snapshot size, not the live object box */
    int clip_bounds;     /* visible when the clip viewport is on screen */
    double interval;
    double last;
    int dirty;
    int state_seen;
    int snap_fail;       /* consecutive failures; a broken part stops asking */
    unsigned snap_version;
    uint8_t *buf;
    int w, h;
    int ext_x, ext_y;
    int snap_obj_w, snap_obj_h;
    unsigned tex;
    int tex_w, tex_h;
    int uploaded;
} Part;

static GpuHomeSrc g_src;
static int g_parts_valid;
static int g_active;
static int g_gl_ready;
static unsigned g_ctx_gen;
static unsigned g_prog, g_vbo;
static unsigned g_mask_tex[2];
static int g_a_pos = -1, g_a_uv = -1, g_u_mvp = -1, g_u_tex = -1;
static int g_u_uvr = -1, g_u_opa = -1;
static double g_last_draw;
static double g_next_draw;
static int g_first_frame;
static int g_moving_now;
/* 1 once a static frame has been presented for the current idle period. */
static int g_settled;
static int g_idle_pass_done;
/* display_lvgl_dirty_seq() value at the end of the last presented frame. */
static unsigned g_seen_dirty;
static int is_mask(PartKind k);
static Part g_parts[PART_COUNT + GPU_HOME_MAX_TILES];
static int g_part_count;

static double cpu_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static double mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static const char *VS =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "uniform mat4 u_mvp;\n"
    "varying vec2 v_uv;\n"
    "void main() { v_uv = a_uv; gl_Position = u_mvp * vec4(a_pos, 0.0, 1.0); }\n";

/* Snapshots are ARGB8888 in LVGL's little-endian byte order (BGRA in memory).
 * Alpha is straight, so SRC_ALPHA blending matches the LVGL layer compositor. */
static const char *FS =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec4 u_uvr;\n"
    "uniform float u_opa;\n"
    "void main() {\n"
    "    vec4 t = texture2D(u_tex, u_uvr.xy + v_uv * u_uvr.zw);\n"
    "    float a = t.a * u_opa;\n"
    "    if (a < 0.004) discard;\n"
    "    gl_FragColor = vec4(t.bgr, a);\n"
    "}\n";

static int gl_init(void)
{
    if (g_gl_ready) return 0;
    if (present_gpu_begin() != 0) return -1;
    while (glGetError() != 0) { }

    g_prog = gl_common_link_program(VS, FS, "gpu-home");
    if (!g_prog) return -1;
    g_a_pos = glGetAttribLocation(g_prog, "a_pos");
    g_a_uv = glGetAttribLocation(g_prog, "a_uv");
    g_u_mvp = glGetUniformLocation(g_prog, "u_mvp");
    g_u_tex = glGetUniformLocation(g_prog, "u_tex");
    g_u_uvr = glGetUniformLocation(g_prog, "u_uvr");
    g_u_opa = glGetUniformLocation(g_prog, "u_opa");

    g_vbo = gl_common_create_unit_quad_vbo();
    if (!g_vbo) {
        glDeleteProgram(g_prog);
        g_prog = 0;
        return -1;
    }
    overlay_tex_bind_gl(g_prog, g_vbo, g_a_pos, g_a_uv, g_u_mvp, g_u_tex,
                        g_u_uvr);

    /* 24x1 alpha ramps for the marquee edge fades.  The LVGL mask objects are
     * gradient backgrounds; rasterising them through lv_snapshot_take() can
     * lose the gradient (and a missing mask shows a hard text edge).  A tiny
     * texture with the page-background RGB channel composited over the title
     * is exact.  Bytes are BGRA because draw_texture() samples the same
     * t.bgr ordering as the LVGL snapshots. */
    uint32_t fade_rgb = C_BG_RGB;
    for (int side = 0; side < 2; side++) {
        uint8_t px[24 * 4];
        for (int x = 0; x < 24; x++) {
            int a = side ? x * 255 / 23 : 255 - x * 255 / 23;
            px[x * 4 + 0] = (uint8_t)(fade_rgb & 0xff);
            px[x * 4 + 1] = (uint8_t)((fade_rgb >> 8) & 0xff);
            px[x * 4 + 2] = (uint8_t)((fade_rgb >> 16) & 0xff);
            px[x * 4 + 3] = (uint8_t)a;
        }
        glGenTextures(1, &g_mask_tex[side]);
        glBindTexture(GL_TEXTURE_2D, g_mask_tex[side]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 24, 1, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, px);
    }

    g_gl_ready = 1;
    g_ctx_gen = present_context_gen();
    return 0;
}

static void gl_drop_objects(void)
{
    for (int i = 0; i < g_part_count; i++) {
        g_parts[i].tex = 0;
        g_parts[i].tex_w = g_parts[i].tex_h = 0;
        g_parts[i].uploaded = 0;
    }
    g_prog = g_vbo = 0;
    g_mask_tex[0] = g_mask_tex[1] = 0;
    g_a_pos = g_a_uv = g_u_mvp = g_u_tex = g_u_uvr = g_u_opa = -1;
    g_gl_ready = 0;
}

static void gl_release(void)
{
    if (!g_gl_ready) return;
    /* Context was recreated by suspend/resume: old names are invalid.  Drop
     * the CPU-side handles so the next open creates fresh objects instead of
     * deleting live names in the new context. */
    if (present_context_gen() != g_ctx_gen) {
        gl_drop_objects();
        return;
    }
    if (present_gpu_begin() == 0) {
        glFinish();
        overlay_tex_release_gl();
        for (int i = 0; i < g_part_count; i++) {
            if (g_parts[i].tex) glDeleteTextures(1, &g_parts[i].tex);
            g_parts[i].tex = 0;
            g_parts[i].tex_w = g_parts[i].tex_h = 0;
            g_parts[i].uploaded = 0;
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        if (g_a_pos >= 0) glDisableVertexAttribArray((unsigned)g_a_pos);
        if (g_a_uv >= 0) glDisableVertexAttribArray((unsigned)g_a_uv);
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        if (g_mask_tex[0]) glDeleteTextures(1, &g_mask_tex[0]);
        if (g_mask_tex[1]) glDeleteTextures(1, &g_mask_tex[1]);
        g_mask_tex[0] = g_mask_tex[1] = 0;
        if (g_prog) glDeleteProgram(g_prog);
        if (g_vbo) glDeleteBuffers(1, &g_vbo);
        glFinish();
    }
    g_prog = g_vbo = 0;
    g_a_pos = g_a_uv = g_u_mvp = g_u_tex = g_u_uvr = g_u_opa = -1;
    g_gl_ready = 0;
}

static int obj_visible(lv_obj_t *obj)
{
    for (lv_obj_t *o = obj; o; o = lv_obj_get_parent(o)) {
        if (lv_obj_is_hidden(o)) return 0;
    }
    return 1;
}

/* The snapshot paints the top object itself without its own opacity (and its
 * ancestors are outside the snapshot), so apply the layer opacity here. */
static int obj_alpha(lv_obj_t *obj)
{
    unsigned a = 255;
    for (lv_obj_t *o = obj; o; o = lv_obj_get_parent(o)) {
        lv_opa_t layered = lv_obj_get_style_opa_layered(o, LV_PART_MAIN);
        lv_opa_t plain = lv_obj_get_style_opa(o, LV_PART_MAIN);
        a = (a * (unsigned)layered) / 255u;
        a = (a * (unsigned)plain) / 255u;
    }
    return (int)a;
}

static Part *add_part(PartKind kind, lv_obj_t *obj, lv_obj_t *clip,
                      double interval)
{
    if (!obj || g_part_count >= (int)(sizeof(g_parts) / sizeof(g_parts[0])))
        return NULL;
    Part *p = &g_parts[g_part_count++];
    memset(p, 0, sizeof *p);
    p->kind = kind;
    p->obj = obj;
    p->clip = clip;
    p->interval = interval;
    p->fixed = 1;
    p->state_seen = -1;
    return p;
}

/* Dirty classes requested before the part table existed (first open). */
static unsigned g_pending_dirty;
static unsigned part_dirty_classes(PartKind k);

static void build_parts(void)
{
    for (int i = 0; i < g_part_count; i++) free(g_parts[i].buf);
    memset(g_parts, 0, sizeof g_parts);
    g_part_count = 0;

    add_part(PART_STATUS, g_src.statusbar, NULL, 100.0);
    Part *cover = add_part(PART_COVER, g_src.cover, g_src.player_layer, 1.0e9);
    if (cover) cover->fixed = 0;   /* one 448 raster scaled over the pull */

    /* Every text block is its own 1:1 texture.  A container snapshot could
     * pick a child as its top object (notably the expanded album once the
     * title/artist were hidden), then the scene stretched that child buffer
     * to the container box - squashed glyphs.  Labels have no children and
     * are always captured at their own size. */
    add_part(PART_COMPACT_ALBUM, g_src.compact_album, g_src.player_layer, 1000.0);
    add_part(PART_EXPANDED_ALBUM, g_src.expanded_album, g_src.player_layer, 1000.0);

    /* Draw order inside the compact meta: album, title (60 fps marquee), then
     * artist/format; expanded: album, title, artist. */
    Part *t = add_part(PART_TITLE_COMPACT, g_src.title[0].strip,
                       g_src.title[0].view, 1000.0);
    if (t) { t->dup = NULL; t->clip_bounds = 1; }
    t = add_part(PART_MASK_CL, g_src.title[0].mask_left, g_src.title[0].view, 1000.0);
    if (t) t->clip_bounds = 1;
    t = add_part(PART_MASK_CR, g_src.title[0].mask_right, g_src.title[0].view, 1000.0);
    if (t) t->clip_bounds = 1;
    t = add_part(PART_TITLE_EXPANDED, g_src.title[1].strip,
                 g_src.title[1].view, 1000.0);
    if (t) { t->dup = NULL; t->clip_bounds = 1; }
    t = add_part(PART_MASK_EL, g_src.title[1].mask_left, g_src.title[1].view, 1000.0);
    if (t) t->clip_bounds = 1;
    t = add_part(PART_MASK_ER, g_src.title[1].mask_right, g_src.title[1].view, 1000.0);
    if (t) t->clip_bounds = 1;

    add_part(PART_COMPACT_ARTIST, g_src.compact_artist, g_src.player_layer, 1000.0);
    add_part(PART_COMPACT_FORMAT, g_src.compact_format, g_src.player_layer, 1000.0);
    add_part(PART_EXPANDED_ARTIST, g_src.expanded_artist, g_src.player_layer, 1000.0);

    /* Each transport row piece keeps its live position while the pull shifts
     * the row, so a deferred snapshot can never make the bar or format jump. */
    add_part(PART_ELAPSED, g_src.transport_elapsed, g_src.player_layer, 1000.0);
    add_part(PART_TOTAL, g_src.transport_total, g_src.player_layer, 1000.0);
    add_part(PART_FORMAT, g_src.transport_format, g_src.player_layer, 1000.0);
    add_part(PART_PROGRESS, g_src.transport_progress, g_src.player_layer, 100.0);
    add_part(PART_THUMB, g_src.transport_thumb, g_src.player_layer, 100.0);
    add_part(PART_CONTROLS, g_src.transport_controls, g_src.player_layer, 100.0);
    add_part(PART_QHEADER, g_src.quick_header, g_src.quick_layer, 2000.0);
    int n = g_src.tile_count;
    if (n > GPU_HOME_MAX_TILES) n = GPU_HOME_MAX_TILES;
    for (int i = 0; i < n; i++)
        add_part(PART_TILES, g_src.quick_tile[i], g_src.quick_tiles, 2000.0);
    add_part(PART_MINI, g_src.mini, NULL, 100.0);
    g_parts_valid = 1;
    /* Replay whatever was marked while the table did not exist yet. */
    if (g_pending_dirty) {
        for (int i = 0; i < g_part_count; i++) {
            Part *p = &g_parts[i];
            if (!(part_dirty_classes(p->kind) & g_pending_dirty)) continue;
            p->dirty = 1;
            p->snap_fail = 0;
        }
        g_pending_dirty = 0;
    }
}

/* Folded = not on screen right now; those snapshots are pre-warm work. */
static unsigned g_snaps_folded;
static int part_on_screen(Part *p);

static int snapshot_part(Part *p, double now)
{
    /* Deliberately no obj_visible()/part_on_screen() gate: a folded pull layer
     * must be able to rasterise off screen so its texture is ready before the
     * user pulls it out.  Whether it is *drawn* is still decided per frame by
     * draw_part() (2026-11-26 GPU-home report). */
    if (!p->obj || is_mask(p->kind)) return 0;
    int ow = (int)lv_obj_get_width(p->obj);
    int oh = (int)lv_obj_get_height(p->obj);
    if (ow <= 0 || oh <= 0) {
        p->snap_fail++;
        p->last = now;
        return 0;
    }

    lv_draw_buf_t *b;
    if (p->kind == PART_COVER && g_src.cover_snapshot) {
        /* One 448 px raster covers the whole 168..448 pull range; the frame
         * scales it instead of re-rasterising the cover every 24 px. */
        b = g_src.cover_snapshot(g_src.ctx, 448);
        if (b) {
            ow = (int)b->header.w;
            oh = (int)b->header.h;
        }
    } else {
        b = lv_snapshot_take(p->obj, LV_COLOR_FORMAT_ARGB8888);
    }
    if (!b) {
        p->snap_fail++;
        p->last = now;
        return 0;
    }
    int w = (int)b->header.w, h = (int)b->header.h;
    int stride = (int)b->header.stride;
    uint8_t *copy = malloc((size_t)w * (size_t)h * 4);
    if (!copy) {
        lv_draw_buf_destroy(b);
        p->snap_fail++;
        p->last = now;
        return 0;
    }
    for (int y = 0; y < h; y++)
        memcpy(copy + (size_t)y * (size_t)w * 4,
               b->data + (size_t)y * (size_t)stride, (size_t)w * 4);
    lv_draw_buf_destroy(b);

    free(p->buf);
    p->buf = copy;
    p->w = w;
    p->h = h;
    p->ext_x = (w - ow) / 2;
    p->ext_y = (h - oh) / 2;
    p->snap_obj_w = ow;
    p->snap_obj_h = oh;
    p->dirty = 1;
    p->uploaded = 0;
    p->last = now;
    if (p->kind == PART_COVER && g_src.cover_version)
        p->snap_version = g_src.cover_version(g_src.ctx);
    p->dirty = 0;
    p->snap_fail = 0;
    if (!obj_visible(p->obj) || !part_on_screen(p)) g_snaps_folded++;
    return 1;
}

static int part_on_screen(Part *p)
{
    lv_area_t a;
    if (p->clip_bounds && p->clip)
        lv_obj_get_coords(p->clip, &a);
    else
        lv_obj_get_coords(p->obj, &a);
    int x0 = a.x1, y0 = a.y1, x1 = a.x2 + 1, y1 = a.y2 + 1;
    if (p->clip) {
        lv_area_t c;
        lv_obj_get_coords(p->clip, &c);
        if (c.x1 > x0) x0 = c.x1;
        if (c.y1 > y0) y0 = c.y1;
        if (c.x2 + 1 < x1) x1 = c.x2 + 1;
        if (c.y2 + 1 < y1) y1 = c.y2 + 1;
    }
    if (x1 <= 0 || y1 <= 0 || x0 >= SCR_W || y0 >= SCR_H) return 0;
    return x1 > x0 && y1 > y0;
}

/* A part that has failed to snapshot several times in a row has no usable
 * geometry (e.g. a container LVGL keeps at size 0 while it is folded).  Stop
 * asking: otherwise the retry itself would keep gpu_home_idle() at 0 forever
 * and the page could never settle.  gpu_home_mark_dirty() revives it. */
#define PART_MAX_SNAP_FAIL 3

static int cover_changed(Part *p)
{
    return p->kind == PART_COVER && g_src.cover_version &&
           p->snap_version != g_src.cover_version(g_src.ctx);
}

static int part_due(Part *p, double now)
{
    if (is_mask(p->kind) || !p->obj) return 0;
    int visible_now = obj_visible(p->obj) && part_on_screen(p);
    int changed = cover_changed(p);

    /* Never leave an on-screen widget without pixels. */
    if (visible_now && !p->buf) return 1;

    /* Pressed state and a dirtied status line are input/state feedback, not
     * layout work: a tile highlight has to appear on the press frame and the
     * status line has to switch with the state it belongs to (ADR-0058).  The
     * motion gate below used to swallow both, so a gesture showed the previous
     * highlight/text until it settled (2026-11-30 mini-flicker report). */
    if (p->kind == PART_TILES) {
        int pressed = lv_obj_has_state(p->obj, LV_STATE_PRESSED) ? 1 : 0;
        if (pressed != p->state_seen) {
            p->state_seen = pressed;
            return 1;
        }
    }
    if (p->kind == PART_STATUS && p->dirty) return 1;

    /* Motion gate: the scene still draws every 16.7 ms and reads live
     * coordinates, but it must not start a text/cover raster in the same
     * frame as the finger.  The textures were pre-warmed before the gesture
     * (2026-11-26 GPU-home report). */
    if (g_moving_now) return 0;

    if (p->snap_fail >= PART_MAX_SNAP_FAIL && !visible_now && !p->dirty)
        return 0;

    /* Cold or explicitly dirtied parts - folded layers included - pre-warm on
     * the per-frame budget while the page is stationary. */
    if (!p->buf || p->dirty || changed) return 1;

    /* Periodic polling is for what is actually on screen; a folded part must
     * not keep rasterising on its 100 ms/1 s timer in the background. */
    if (!visible_now) return 0;

    double interval = p->interval;
    if (p->kind == PART_STATUS && g_src.status_scanning &&
        g_src.status_scanning(g_src.ctx))
        interval = 50.0;
    return now - p->last >= interval;
}

/* Refresh without the per-part interval: used for a wake frame, where any
 * still-throttled part would keep the stale pixels. */
static int refresh_snapshots_now(double now, int budget)
{
    int taken = 0;
    for (int i = 0; i < g_part_count && taken < budget; i++) {
        Part *p = &g_parts[i];
        /* Skip masks only: PART_FORMAT lives on an object that carries the
         * hidden flag itself, so a plain flag check dropped it (2026-11-26
         * GPU-home report). */
        if (is_mask(p->kind) || !p->obj) continue;
        if (snapshot_part(p, now)) taken++;
    }
    return taken;
}

static int refresh_snapshots(double now, int budget)
{
    int taken = 0;
    for (int i = 0; i < g_part_count && taken < budget; i++) {
        Part *p = &g_parts[i];
        if (!part_due(p, now)) continue;
        if (snapshot_part(p, now)) taken++;
    }
    return taken;
}

static void upload_part(Part *p)
{
    if (is_mask(p->kind)) return;
    if (!p->buf || p->w <= 0 || p->h <= 0) return;
    if (!p->tex || p->tex_w != p->w || p->tex_h != p->h || !p->uploaded) {
        gl_common_upload_rgba(&p->tex, &p->tex_w, &p->tex_h, p->w, p->h,
                              p->buf, 1);
        p->uploaded = 1;
    }
}

static void draw_texture(unsigned tex, float x, float y, float w, float h,
                         float alpha)
{
    float m[16] = {0};
    gl_common_ortho_rect(m, x, y, w, h, SCR_W, SCR_H);

    glUseProgram(g_prog);
    glUniformMatrix4fv(g_u_mvp, 1, 0, m);
    glUniform1i(g_u_tex, 0);
    glUniform4f(g_u_uvr, 0, 0, 1, 1);
    glUniform1f(g_u_opa, alpha);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glEnableVertexAttribArray((unsigned)g_a_pos);
    glVertexAttribPointer((unsigned)g_a_pos, 2, GL_FLOAT, 0, 16, (const void *)0);
    glEnableVertexAttribArray((unsigned)g_a_uv);
    glVertexAttribPointer((unsigned)g_a_uv, 2, GL_FLOAT, 0, 16,
                          (const void *)(2 * sizeof(float)));
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void draw_one(lv_obj_t *obj, Part *p, int alpha)
{
    if (!obj || !obj_visible(obj)) return;
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    float w, h;
    if (p->fixed) {
        /* Blit the whole snapshot at its native size.  Subtracting the ext
         * padding and re-deriving the object box can stretch a buffer that
         * lv_snapshot_take built around a child object. */
        w = (float)p->w;
        h = (float)p->h;
    } else {
        w = (float)lv_obj_get_width(obj);
        h = (float)lv_obj_get_height(obj);
    }
    if (w <= 0 || h <= 0) return;
    draw_texture(p->tex, (float)(a.x1 - p->ext_x), (float)(a.y1 - p->ext_y),
                 w, h, alpha / 255.0f);
}

static int is_mask(PartKind k)
{
    return k == PART_MASK_CL || k == PART_MASK_CR ||
           k == PART_MASK_EL || k == PART_MASK_ER;
}

static void draw_mask(Part *p)
{
    int left = p->kind == PART_MASK_CL || p->kind == PART_MASK_EL;
    unsigned tex = g_mask_tex[left ? 0 : 1];
    if (!tex || !obj_visible(p->obj)) return;
    int alpha = obj_alpha(p->obj);
    if (alpha < 2) return;
    int w = (int)lv_obj_get_width(p->obj);
    int h = (int)lv_obj_get_height(p->obj);
    if (w <= 0 || h <= 0) return;
    lv_area_t a;
    lv_obj_get_coords(p->obj, &a);
    draw_texture(tex, (float)a.x1, (float)a.y1, (float)w, (float)h,
                 alpha / 255.0f);
}

static void draw_part(Part *p)
{
    if (is_mask(p->kind)) {
        draw_mask(p);
        return;
    }
    if (!p->obj || !p->buf || !p->tex) return;
    if (!obj_visible(p->obj) || !part_on_screen(p)) return;
    int alpha = obj_alpha(p->obj);
    if (alpha < 2) return;
    draw_one(p->obj, p, alpha);
    if (p->dup && obj_visible(p->dup)) {
        int da = obj_alpha(p->dup);
        if (da >= 2) draw_one(p->dup, p, da);
    }
}

static int clip_rect(lv_obj_t *obj, int *x, int *y, int *w, int *h)
{
    if (!obj) return 0;
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    int x0 = a.x1, y0 = a.y1, x1 = a.x2 + 1, y1 = a.y2 + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > SCR_W) x1 = SCR_W;
    if (y1 > SCR_H) y1 = SCR_H;
    if (x1 <= x0 || y1 <= y0) return 0;
    *x = x0;
    *y = y0;
    *w = x1 - x0;
    *h = y1 - y0;
    return 1;
}

static void scissor_on(int x, int y, int w, int h)
{
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, SCR_H - (y + h), w, h);
}

static void scissor_off(void)
{
    glDisable(GL_SCISSOR_TEST);
}

static void draw_scene(void)
{
    glViewport(0, 0, SCR_W, SCR_H);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    ui_theme_clear_gl();
    glClear(GL_COLOR_BUFFER_BIT);

    /* Upload every snapshot that is ready, folded layers included.  Doing it
     * here instead of lazily inside the draw passes means the pull gesture's
     * first frame has no 448x448 glTexImage2D + text uploads left to do
     * (2026-11-26 GPU-home report, constraint C). */
    for (int i = 0; i < g_part_count; i++) {
        Part *p = &g_parts[i];
        if (!p->uploaded && p->buf) upload_part(p);
    }

    /* Status bar first: it owns the top band and never fades. */
    for (int i = 0; i < g_part_count; i++) {
        Part *p = &g_parts[i];
        if (p->kind != PART_STATUS) continue;
        upload_part(p);
        draw_part(p);
    }

    /* The player layer slides up under the mini row; LVGL clips it to the
     * content layer.  A GPU quad is not clipped by its LVGL parent, so apply
     * the same rectangle with the scissor test (otherwise the cover rides
     * over the status bar during the mini pull). */
    if (!g_src.player_layer || obj_visible(g_src.player_layer)) {
        lv_obj_t *content = lv_obj_get_parent(g_src.player_layer);
        int px, py, pw, ph;
        int clip_ok = clip_rect(content ? content : g_src.player_layer,
                                &px, &py, &pw, &ph);
        if (clip_ok) scissor_on(px, py, pw, ph);
        for (int i = 0; i < g_part_count; i++) {
            Part *p = &g_parts[i];
            if (p->kind != PART_COVER && p->kind != PART_COMPACT_ALBUM &&
                p->kind != PART_COMPACT_ARTIST && p->kind != PART_COMPACT_FORMAT &&
                p->kind != PART_EXPANDED_ALBUM && p->kind != PART_EXPANDED_ARTIST &&
                p->kind != PART_TITLE_COMPACT && p->kind != PART_TITLE_EXPANDED &&
                p->kind != PART_MASK_CL && p->kind != PART_MASK_CR &&
                p->kind != PART_MASK_EL && p->kind != PART_MASK_ER &&
                p->kind != PART_CONTROLS && p->kind != PART_ELAPSED &&
                p->kind != PART_TOTAL && p->kind != PART_FORMAT &&
                p->kind != PART_PROGRESS && p->kind != PART_THUMB)
                continue;
            upload_part(p);
            if (p->clip && p->clip != g_src.player_layer) {
                int vx, vy, vw, vh;
                if (!clip_rect(p->clip, &vx, &vy, &vw, &vh)) continue;
                /* The marquee viewport can slide above the content area
                 * during the mini pull.  Set it to the intersection with the
                 * content clip, not just the view: otherwise the title is
                 * drawn over the status bar. */
                int x0 = vx, y0 = vy, x1 = vx + vw, y1 = vy + vh;
                if (clip_ok) {
                    if (px > x0) x0 = px;
                    if (py > y0) y0 = py;
                    if (px + pw < x1) x1 = px + pw;
                    if (py + ph < y1) y1 = py + ph;
                }
                if (x1 <= x0 || y1 <= y0) continue;
                scissor_on(x0, y0, x1 - x0, y1 - y0);
                draw_part(p);
                if (clip_ok) scissor_on(px, py, pw, ph);
                else scissor_off();
            } else {
                draw_part(p);
            }
        }
        if (clip_ok) scissor_off();
    }

    /* The quick menu is an opaque page-background sheet.  Clear its live
     * rectangle first (scissored), then draw the header and the tiles inside
     * their viewports. */
    int qx, qy, qw, qh;
    if (g_src.quick_layer && obj_visible(g_src.quick_layer) &&
        clip_rect(g_src.quick_layer, &qx, &qy, &qw, &qh)) {
        glDisable(GL_BLEND);
        glEnable(GL_SCISSOR_TEST);
        glScissor(qx, SCR_H - (qy + qh), qw, qh);
        ui_theme_clear_gl();
        glClear(GL_COLOR_BUFFER_BIT);
        scissor_off();

        for (int i = 0; i < g_part_count; i++) {
            Part *p = &g_parts[i];
            if (p->kind != PART_QHEADER && p->kind != PART_TILES) continue;
            if (!p->clip || !clip_rect(p->clip, &qx, &qy, &qw, &qh)) continue;
            upload_part(p);
            scissor_on(qx, qy, qw, qh);
            draw_part(p);
            scissor_off();
        }
    }

    for (int i = 0; i < g_part_count; i++) {
        Part *p = &g_parts[i];
        if (p->kind != PART_MINI) continue;
        upload_part(p);
        draw_part(p);
    }

    /* Floating LVGL overlays (volume popover, toast, power dialog) are
     * composited by gl_common_frame_end() -> gl_common_overlay_flush(), which
     * binds its own program, blend mode and VBO.  Drawing them here as well
     * stacked the 70% scrim to 91% (2026-11-26 review P1-03).  The program and
     * u_opa reset below stay as scene hygiene: draw_part() leaves the last
     * part's alpha in u_opa. */
    glUseProgram(g_prog);
    glUniform1f(g_u_opa, 1.0f);
    scissor_off();
    glDisable(GL_BLEND);
}

int gpu_home_open(const GpuHomeSrc *src)
{
    if (!src || !src->statusbar || !src->player_layer) return -1;
    if (g_active) return 0;

    int rebuild = !g_parts_valid ||
                  g_src.statusbar != src->statusbar ||
                  g_src.player_layer != src->player_layer ||
                  g_src.quick_layer != src->quick_layer ||
                  g_src.tile_count != src->tile_count;
    g_src = *src;
    g_settled = 0;      /* a new entry always draws at least one frame */
    if (rebuild) {
        build_parts();
    } else if (g_pending_dirty && g_parts_valid) {
        /* Marks that arrived while a sub-page owned the screen: the parts are
         * reused, so apply them now (2026-11-26 review ②). */
        for (int i = 0; i < g_part_count; i++) {
            Part *p = &g_parts[i];
            if (!(part_dirty_classes(p->kind) & g_pending_dirty)) continue;
            p->dirty = 1;
            p->snap_fail = 0;
        }
        g_pending_dirty = 0;
    }

    if (!g_gl_ready && gl_init() != 0) return -1;

    g_active = 1;
    g_last_draw = 0;
    g_next_draw = 0;
    g_first_frame = 1;
    /* The GL objects were dropped by the last close and the widgets may have
     * changed while a page was on top.  Re-snapshot everything visible once,
     * before the first frame, so the scene never starts partially painted. */
    double now = mono_ms();
    for (int i = 0; i < g_part_count; i++) {
        g_parts[i].uploaded = 0;
        g_parts[i].last = 0;
    }
    /* The priming pass must read the *current* widgets.  g_moving_now is a
     * per-frame input sample left over from the previous scene instance: when
     * the scene was torn down in the middle of a gesture (a tile press/click
     * hands the surface to LVGL for one frame), the gate primed nothing and
     * the restarted scene drew the old textures until the finger stopped
     * (2026-11-30 mini-flicker report). */
    g_moving_now = 0;
    refresh_snapshots(now, g_part_count);
    /* Stagger the periodic blocks so 100 ms parts do not all come due on the
     * same frame.  Prime already ran; only the next refresh time is shifted. */
    for (int i = 0; i < g_part_count; i++) {
        Part *p = &g_parts[i];
        if (p->interval < 1000.0)
            p->last = now - p->interval * (double)(i % 3) / 3.0;
    }
    LOG_D("gpu-home", "open parts=%d\n", g_part_count);
    return 0;
}

void gpu_home_close(void)
{
    if (!g_active) return;
    gl_release();
    g_active = 0;
    g_moving_now = 0;   /* no frame until open() re-primes */
    g_settled = 0;      /* a stale "settled" would freeze the next entry */
    g_last_draw = 0;
    g_next_draw = 0;
    /* Keep the CPU snapshots: returning to the home page usually repaints
     * the same blocks, and the next open only has to re-upload them. */
    for (int i = 0; i < g_part_count; i++) g_parts[i].uploaded = 0;
}

int gpu_home_active(void) { return g_active; }

void gpu_home_invalidate(void)
{
    /* Every caller invalidates because something on screen changed; without
     * clearing this a paused page ignored the change entirely (P1-03). */
    g_settled = 0;
    for (int i = 0; i < g_part_count; i++) {
        g_parts[i].dirty = 1;
        g_parts[i].uploaded = 0;
        g_parts[i].last = 0;
        g_parts[i].snap_fail = 0;
        g_parts[i].snap_version = 0;
    }
}

/* Is there snapshot/upload work left that a stationary page should finish?
 * Keeps the scene awake just long enough to pre-warm the folded layers and
 * then lets it settle again (no self-excitation: snapshot_part() clears the
 * flags it consumes). */
static int has_pending_work(void)
{
    for (int i = 0; i < g_part_count; i++) {
        Part *p = &g_parts[i];
        if (is_mask(p->kind) || !p->obj) continue;
        if (p->snap_fail >= PART_MAX_SNAP_FAIL && !p->dirty) continue;
        if (!p->buf || p->dirty || cover_changed(p) || (p->buf && !p->uploaded))
            return 1;
    }
    return 0;
}

/* Which dirty classes a part belongs to.  Kept explicit per part: a blanket
 * TRACK|PROGRESS made the 1 Hz progress tick re-raster the 448x448 cover and
 * every text label once a second (2026-11-26 review ①). */
static unsigned part_dirty_classes(PartKind k)
{
    switch (k) {
    case PART_COVER:
    case PART_COMPACT_ALBUM:
    case PART_EXPANDED_ALBUM:
    case PART_TITLE_COMPACT:
    case PART_TITLE_EXPANDED:
    case PART_COMPACT_ARTIST:
    case PART_COMPACT_FORMAT:
    case PART_EXPANDED_ARTIST:
    case PART_FORMAT:
    case PART_TOTAL:
        /* Static per track: only a new track changes them. */
        return GPU_HOME_DIRTY_TRACK;
    case PART_ELAPSED:
    case PART_PROGRESS:
        /* The row reads the time and the fill together; a track change also
         * resets the fill to zero. */
        return GPU_HOME_DIRTY_TRACK | GPU_HOME_DIRTY_PROGRESS;
    case PART_CONTROLS:
        return GPU_HOME_DIRTY_TRANSPORT;
    case PART_MINI:
        /* The mini bar carries title, glyph and its own progress line. */
        return GPU_HOME_DIRTY_TRACK | GPU_HOME_DIRTY_TRANSPORT |
               GPU_HOME_DIRTY_PROGRESS;
    case PART_QHEADER:
    case PART_TILES:
        return GPU_HOME_DIRTY_QUICK;
    case PART_STATUS:
        /* The transport line is policy state, not layout: the owner marks it
         * when the rendered text/icon really changed. */
        return GPU_HOME_DIRTY_STATUS;
    default:
        return 0;
    }
}

void gpu_home_mark_dirty(unsigned mask)
{
    if (!mask) return;
    /* A sub-page (library, playlist, settings) closes the home scene but keeps
     * the snapshots.  Marking them here is what makes the next open show the
     * track the user picked in that page (2026-11-26 review ②). */
    if (!g_parts_valid) {
        g_pending_dirty |= mask;
        return;
    }
    for (int i = 0; i < g_part_count; i++) {
        Part *p = &g_parts[i];
        if (!(part_dirty_classes(p->kind) & mask)) continue;
        p->dirty = 1;
        p->snap_fail = 0;
    }
    /* The page is about to have work: leave the settled short-circuit so the
     * next frame pre-warms even in a paused, animation-free state. */
    g_settled = 0;
}

/* A paused home page with no animation has nothing new to show.  Every
 * per-frame input is checked here so the app loop can also slow its poll
 * instead of waking at 3 ms forever (2026-11-24 review GPU-03). */
int gpu_home_idle(void)
{
    if (!g_active || !display_gpu_render()) return 0;
    /* LVGL repainted something since our last frame (clock, battery, volume
     * key, cover loaded, page transition ended): not idle, draw it once. */
    if (display_lvgl_dirty_seq() != g_seen_dirty) return 0;
    if (g_src.moving && g_src.moving(g_src.ctx)) return 0;
    if (g_src.playing && g_src.playing(g_src.ctx)) return 0;
    if (g_src.status_scanning && g_src.status_scanning(g_src.ctx)) return 0;
    /* Title marquee, toasts and page transitions are LVGL animations. */
    if (lv_anim_count_running() > 0) return 0;
    if (overlay_tex_visible()) return 0;
    /* Folded parts still to be pre-warmed keep the page awake a little longer;
     * once they are rasterised and uploaded this drops back to 1. */
    if (has_pending_work()) return 0;
    return 1;
}

int gpu_home_frame(double now_ms)
{
    g_moving_now = (g_src.moving && g_src.moving(g_src.ctx)) ? 1 : 0;
    if (!g_active) return 0;
    if (!display_gpu_render()) return 0;
    if (display_is_paused()) return 0;

    /* A suspend/resume cycle recreated the EGL context and its surface is
     * blank.  This has to be checked *before* the settled short-circuit: a
     * paused home page otherwise returned 0 forever and the screen stayed
     * black after wake (2026-11-26 review P0-07). */
    if (present_context_gen() != g_ctx_gen) {
        gl_drop_objects();
        overlay_tex_forget_gl();
        g_settled = 0;
        g_next_draw = 0;
        g_last_draw = 0;
    }

    /* Static and already settled: skip the whole frame (no LVGL layout pass,
     * no snapshot pass, no 60 fps buffer flip).  The first idle frame still
     * runs so the settled state is on screen. */
    int idle_now = gpu_home_idle();
    if (idle_now && g_settled) return 0;
    int was_idle = g_settled;

    /* Deadline pacing at 60 Hz.  `now-last >= interval` caught up by drawing
     * an immediate second frame after a late one, which reads as a hitch;
     * reset the deadline after a missed vsync instead. */
    const double interval = 1000.0 / 60.0;
    if (g_next_draw == 0) g_next_draw = now_ms;
    /* The app loop polls at 3 ms granularity (`player_ui_gpu_active` clamps
     * wait to 3 ms).  Waiting for the exact 16.67 ms deadline therefore woke
     * at 18-20 ms on one frame and at 13-15 ms on the next: 60 fps on average
     * but a visible 20 ms/13 ms sawtooth.  Submit up to 5 ms early instead. */
    if (now_ms + 5.0 < g_next_draw) {
        /* Leaving an idle period must present immediately, not wait for the
         * next 16.7 ms slot: the marquee/gesture start is exactly the moment
         * the user is looking at. */
        if (was_idle && !idle_now) g_next_draw = now_ms;
        else return 0;
    }
    double gap = g_last_draw > 0 ? now_ms - g_last_draw : interval;
    if (now_ms - g_next_draw > 8.0) g_next_draw = now_ms + interval;
    else g_next_draw += interval;
    if (g_last_draw == 0) g_first_frame = 1;
    g_last_draw = now_ms;

    if (present_context_gen() != g_ctx_gen) {
        /* Suspend/resume tore down the EGL context: every GL name is stale. */
        gl_drop_objects();
        overlay_tex_forget_gl();
        /* Snapshots are CPU-side; keep them for the rebuilt textures. */
    }
    if (!g_gl_ready && gl_init() != 0) return 0;

    /* Parking the LVGL refresh timer stops its layout pass as well as its
     * raster pass.  The GPU scene reads object coordinates, so without this
     * the cover/cards stayed at the old geometry while only the style alpha
     * changed - the pull looked like a text cross-fade. */
    double l0 = mono_ms();
    lv_obj_update_layout(lv_screen_active());
    double l1 = mono_ms();
    double o0 = mono_ms();
    overlay_tex_update(now_ms);
    double o1 = mono_ms();
    /* Anything that changed while the page was settled (clock tick, battery,
     * volume key, async cover, pause) has to be on screen *now*: the per-part
     * interval would otherwise swallow the wake frame and the settle below
     * would clear the dirty mark with the old pixels still drawn
     * (2026-11-26 follow-up review F-03). */
    unsigned cur_dirty = display_lvgl_dirty_seq();
    /* The forced pass runs exactly once per idle entry: it must not re-arm
     * itself, because the snapshot pass itself invalidates and would keep the
     * scene awake forever (livelock, caught on the desktop run). */
    int entering_idle = idle_now && !was_idle && !g_idle_pass_done;
    /* Only a frame that *left* the settled state (or the one that enters it)
     * bypasses the per-part interval.  Forcing it whenever the sequence moved
     * turned the whole page into a 31-snapshot-per-frame burn, because the
     * marquee and the snapshot pass itself invalidate constantly. */
    int force_now = (was_idle && cur_dirty != g_seen_dirty) || entering_idle;
    if (force_now && was_idle)
        LOG_D("gpu-home", "wake from settled (dirty %u->%u)\n", g_seen_dirty,
              cur_dirty);
    double s0 = mono_ms(), sc0 = cpu_ms();
    int taken = force_now ? refresh_snapshots_now(now_ms, g_part_count)
                          : refresh_snapshots(now_ms, MAX_SNAPSHOTS_PER_FRAME);
    double s1 = mono_ms(), sc1 = cpu_ms();

    double b0 = mono_ms();
    if (!gl_common_frame_begin()) return 0;
    double b1 = mono_ms();
    double d0 = mono_ms(), dc0 = cpu_ms();
    draw_scene();
    gl_common_frame_end(now_ms);
    /* Only claim "settled" once the frame actually reached the screen; a
     * failed present must be retried, not remembered as done.  Entering the
     * idle state is the last chance to refresh parts that are still throttled
     * (the play/pause glyph changes within the 100 ms budget), so the settle
     * waits for one clean pass (P1-03). */
    if (!idle_now) {
        g_idle_pass_done = 0;
    } else if (entering_idle) {
        g_idle_pass_done = 1;
    }
    /* The forced pass itself is never the settled frame: it has just refreshed
     * every snapshot, so one more frame puts them on screen. */
    g_settled = idle_now && !force_now;
    /* Read *after* the snapshot pass so our own snapshotting cannot re-arm the
     * wake condition on the next frame (self-excited redraw). */
    g_seen_dirty = display_lvgl_dirty_seq();
    double d1 = mono_ms(), dc1 = cpu_ms();

    static unsigned frames_iv, snaps_iv;
    static double last_stat;
    static double snap_acc, snap_max, draw_acc, draw_max, gap_acc, gap_max;
    static double ov_acc, ov_max, begin_acc, begin_max, layout_acc, layout_max;
    static double snap_cpu_acc, draw_cpu_acc;
    static unsigned slow20, slow33;
    static unsigned move_frames, move_slow20, idle_frames, idle_slow20;
    static double move_gap_acc, move_gap_max, idle_gap_acc, idle_gap_max;
    if (getenv("GPU_HOME_STATS")) {
        frames_iv++;
        snaps_iv += (unsigned)taken;
        if (g_moving_now) {
            move_frames++;
            move_gap_acc += gap;
            if (gap > move_gap_max) move_gap_max = gap;
            if (gap > 20.0) move_slow20++;
        } else {
            idle_frames++;
            idle_gap_acc += gap;
            if (gap > idle_gap_max) idle_gap_max = gap;
            if (gap > 20.0) idle_slow20++;
        }
        snap_acc += s1 - s0;
        draw_acc += d1 - d0;
        ov_acc += o1 - o0;
        begin_acc += b1 - b0;
        layout_acc += l1 - l0;
        if (l1 - l0 > layout_max) layout_max = l1 - l0;
        if (o1 - o0 > ov_max) ov_max = o1 - o0;
        if (b1 - b0 > begin_max) begin_max = b1 - b0;
        snap_cpu_acc += sc1 - sc0;
        draw_cpu_acc += dc1 - dc0;
        gap_acc += gap;
        if (gap > gap_max) gap_max = gap;
        if (gap > 20.0) slow20++;
        if (gap > 33.0) slow33++;
        if (s1 - s0 > snap_max) snap_max = s1 - s0;
        if (d1 - d0 > draw_max) draw_max = d1 - d0;
        if (g_first_frame) {
            g_first_frame = 0;
            last_stat = now_ms;
            frames_iv = snaps_iv = 0;
            snap_acc = snap_max = draw_acc = draw_max = gap_acc = gap_max = 0;
            ov_acc = ov_max = begin_acc = begin_max = 0;
            layout_acc = layout_max = 0;
            snap_cpu_acc = draw_cpu_acc = 0;
            slow20 = slow33 = 0;
            move_frames = move_slow20 = idle_frames = idle_slow20 = 0;
            move_gap_acc = move_gap_max = idle_gap_acc = idle_gap_max = 0;
        } else if (last_stat == 0) last_stat = now_ms;
        else if (now_ms - last_stat >= 5000.0) {
            double secs = (now_ms - last_stat) / 1000.0;
            LOG_D("gpu-home", "fps=%.1f gap=%.1f/%.1fms >20=%u >33=%u "
                    "move=%u/%.1f/%.1f/%u idle=%u/%.1f/%.1f/%u "
                    "layout=%.2f/%.2f ov=%.2f begin=%.2f snap=%.2f/%.2f draw=%.2f/%.2f snaps=%.1f/s fold=%.1f/s\n",
                    frames_iv / secs, gap_acc / frames_iv, gap_max,
                    slow20, slow33,
                    move_frames, move_frames ? move_gap_acc / move_frames : 0.0,
                    move_gap_max, move_slow20,
                    idle_frames, idle_frames ? idle_gap_acc / idle_frames : 0.0,
                    idle_gap_max, idle_slow20,
                    layout_acc / frames_iv, layout_max, ov_acc / frames_iv,
                    begin_acc / frames_iv, snap_acc / frames_iv,
                    snap_max, draw_acc / frames_iv, draw_max, snaps_iv / secs,
                    g_snaps_folded / secs);
            frames_iv = snaps_iv = 0;
            g_snaps_folded = 0;
            snap_acc = snap_max = draw_acc = draw_max = gap_acc = gap_max = 0;
            ov_acc = ov_max = begin_acc = begin_max = 0;
            layout_acc = layout_max = 0;
            snap_cpu_acc = draw_cpu_acc = 0;
            slow20 = slow33 = 0;
            last_stat = now_ms;
        }
    }
    return 1;
}
