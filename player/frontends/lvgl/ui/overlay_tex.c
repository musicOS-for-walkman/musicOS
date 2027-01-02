/* ui/overlay_tex.c - snapshot floating LVGL widgets into GPU textures.
 *
 * A GPU scene owns the surface, so LVGL never presents while it runs.  Static
 * chrome is captured as one strip; floating widgets (volume popover, toast)
 * move and animate, so each is snapshotted on its own at <=30 Hz and drawn as
 * a blended quad over the scene.  Snapshots are taken into a CPU buffer and
 * uploaded inside the scene's GL frame, so no GL call happens outside
 * present_gpu_begin()/present_gpu_end().
 */
#include "frontends/lvgl/ui/overlay_tex.h"
#include "frontends/lvgl/ui/ui_geometry.h"

#include "musicos_platform/present.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "frontends/lvgl/ui/gl_common.h"
#include "frontends/lvgl/ui/gl_es2.h"

/* Physical pixels, not design units: every coordinate the scenes consume comes
 * from lv_obj_get_coords()/lv_obj_get_width(), which are scaled.  Using the
 * design constants here put the whole scene in one quarter of a MUSICOS_SCALE=2
 * window (2026-11-26 report). */
#define SCR_W (UI_SCREEN_W * ui_scale())
#define SCR_H (UI_SCREEN_H * ui_scale())

typedef struct {
    lv_obj_t *obj;
    unsigned tex;
    int tex_w, tex_h;
    int ext_x, ext_y;   /* lv_snapshot_take() pads by the ext draw size */
    int w, h;
    uint8_t *buf;
    int dirty;
    double last;
    int was_hidden;
    int hide_owned;
    int stale;          /* parts only */
} Entry;

static Entry g_e[OVERLAY_TEX_MAX];
static int g_n;
static Entry g_part[OVERLAY_TEX_MAX];   /* obj NULL: free */
static int g_moving, g_listening;
static unsigned g_prog, g_vbo;
static int g_a_pos = -1, g_a_uv = -1, g_u_mvp = -1, g_u_tex = -1, g_u_uvr = -1;

/* The scene sets these through overlay_tex_bind_gl() after creating its own
 * program; keeping one program per scene would duplicate shaders. */
void overlay_tex_bind_gl(unsigned prog, unsigned vbo, int a_pos, int a_uv,
                         int u_mvp, int u_tex, int u_uvr) {
    g_prog = prog;
    g_vbo = vbo;
    g_a_pos = a_pos;
    g_a_uv = a_uv;
    g_u_mvp = u_mvp;
    g_u_tex = u_tex;
    g_u_uvr = u_uvr;
}

void overlay_tex_register(lv_obj_t *obj) {
    if (!obj || g_n >= OVERLAY_TEX_MAX) return;
    Entry *e = &g_e[g_n++];
    memset(e, 0, sizeof *e);
    e->obj = obj;
}

/* LVGL says which area of the screen has to be drawn again. */
static void invalidated_cb(lv_event_t *ev) {
    const lv_area_t *a = lv_event_get_param(ev);
    if (g_moving || !a) return;
    for (int i = 0; i < OVERLAY_TEX_MAX; i++) {
        Entry *e = &g_part[i];
        if (!e->obj || e->stale) continue;
        lv_area_t o;
        lv_obj_get_coords(e->obj, &o);
        if (a->x1 <= o.x2 && a->x2 >= o.x1 && a->y1 <= o.y2 && a->y2 >= o.y1)
            e->stale = 1;
    }
}

void overlay_tex_add_part(lv_obj_t *obj) {
    if (!obj) return;
    if (!g_listening) {
        lv_display_add_event_cb(lv_obj_get_display(obj), invalidated_cb,
                                LV_EVENT_INVALIDATE_AREA, NULL);
        g_listening = 1;
    }
    for (int i = 0; i < OVERLAY_TEX_MAX; i++) {
        Entry *e = &g_part[i];
        if (e->obj) continue;
        free(e->buf);
        e->buf = NULL;
        e->obj = obj;
        e->stale = 1;
        return;
    }
}

void overlay_tex_drop(lv_obj_t *obj) {
    for (int i = 0; obj && i < OVERLAY_TEX_MAX; i++) {
        Entry *e = &g_part[i];
        if (e->obj != obj) continue;
        e->obj = NULL;      /* the texture waits for the next part */
        free(e->buf);
        e->buf = NULL;
    }
}

void overlay_tex_moving(int on) { g_moving = on; }

static int shown(const Entry *e) {
    return e->obj && !lv_obj_has_flag(e->obj, LV_OBJ_FLAG_HIDDEN);
}

int overlay_tex_parts_stale(void) {
    for (int i = 0; i < OVERLAY_TEX_MAX; i++)
        if (shown(&g_part[i]) && g_part[i].stale) return 1;
    return 0;
}

static void snapshot(Entry *e) {
    lv_draw_buf_t *buf = lv_snapshot_take(e->obj, LV_COLOR_FORMAT_ARGB8888);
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
    free(e->buf);
    e->buf = copy;
    e->w = w;
    e->h = h;
    e->ext_x = (w - (int)lv_obj_get_width(e->obj)) / 2;
    e->ext_y = (h - (int)lv_obj_get_height(e->obj)) / 2;
    e->dirty = 1;
}

void overlay_tex_update(double now_ms) {
    for (int i = 0; i < OVERLAY_TEX_MAX; i++) {
        Entry *e = &g_part[i];
        /* Nothing reports a change inside a hidden widget. */
        if (e->obj && !shown(e)) e->stale = 1;
        if (!shown(e) || !e->stale) continue;
        e->stale = 0;
        snapshot(e);
    }
    for (int i = 0; i < g_n; i++) {
        Entry *e = &g_e[i];
        if (!e->obj) continue;
        if (lv_obj_has_flag(e->obj, LV_OBJ_FLAG_HIDDEN)) continue;
        /* Large dialogs (the power menu is 480x760) cost ~10 ms to snapshot;
         * 10 Hz is enough for a static menu.  Small popovers keep 30 Hz. */
        double interval = 33.0;
        if (e->buf && (long)e->w * e->h > 100000) interval = 100.0;
        if (now_ms - e->last < interval) continue;
        e->last = now_ms;
        snapshot(e);
    }
}

int overlay_tex_visible(void) {
    for (int i = 0; i < g_n; i++) {
        Entry *e = &g_e[i];
        if (e->obj && !lv_obj_has_flag(e->obj, LV_OBJ_FLAG_HIDDEN)) return 1;
    }
    return 0;
}

void overlay_tex_hide(int hide) {
    for (int i = 0; i < g_n; i++) {
        Entry *e = &g_e[i];
        if (!e->obj) continue;
        if (hide) {
            if (e->hide_owned) continue;
            e->was_hidden = lv_obj_has_flag(e->obj, LV_OBJ_FLAG_HIDDEN);
            if (!e->was_hidden) {
                lv_obj_add_flag(e->obj, LV_OBJ_FLAG_HIDDEN);
                e->hide_owned = 1;
            }
        } else if (e->hide_owned) {
            lv_obj_remove_flag(e->obj, LV_OBJ_FLAG_HIDDEN);
            e->hide_owned = 0;
        }
    }
}

static void draw_entry(Entry *e) {
    if (!e->obj || !e->buf || e->w <= 0 || e->h <= 0) return;
    if (lv_obj_has_flag(e->obj, LV_OBJ_FLAG_HIDDEN)) return;

    lv_area_t a;
    lv_obj_get_coords(e->obj, &a);
    float x = (float)(a.x1 - e->ext_x), y = (float)(a.y1 - e->ext_y);
    float w = (float)e->w, h = (float)e->h;

    if (!e->tex || e->tex_w != e->w || e->tex_h != e->h || e->dirty) {
        gl_common_upload_rgba(&e->tex, &e->tex_w, &e->tex_h, e->w, e->h,
                              e->buf, 1);
        e->dirty = 0;
    }

    float m[16] = {0};
    gl_common_ortho_rect(m, x, y, w, h, SCR_W, SCR_H);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(g_prog);
    glUniformMatrix4fv(g_u_mvp, 1, 0, m);
    glUniform1i(g_u_tex, 0);
    glUniform4f(g_u_uvr, 0, 0, 1, 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, e->tex);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glEnableVertexAttribArray((unsigned)g_a_pos);
    glVertexAttribPointer((unsigned)g_a_pos, 2, GL_FLOAT, 0, 16, (const void *)0);
    glEnableVertexAttribArray((unsigned)g_a_uv);
    glVertexAttribPointer((unsigned)g_a_uv, 2, GL_FLOAT, 0, 16,
                          (const void *)(2 * sizeof(float)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_BLEND);
}

void overlay_tex_draw(void) {
    for (int i = 0; i < OVERLAY_TEX_MAX; i++) draw_entry(&g_part[i]);
    for (int i = 0; i < g_n; i++) draw_entry(&g_e[i]);
}

void overlay_tex_release_gl(void) {
    for (int i = 0; i < g_n + OVERLAY_TEX_MAX; i++) {
        Entry *e = i < g_n ? &g_e[i] : &g_part[i - g_n];
        glBindTexture(GL_TEXTURE_2D, 0);
        if (e->tex) glDeleteTextures(1, &e->tex);
        e->tex = 0;
        e->tex_w = e->tex_h = 0;
        e->dirty = 0;
    }
    /* draw_entry() leaves the quad VBO bound; the LVGL presenter draws with
     * client-side arrays and must not inherit that binding. */
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisable(GL_BLEND);
}

void overlay_tex_forget_gl(void) {
    /* Only the bookkeeping: the caller reaches this after the EGL context was
     * destroyed, where any gl* call is undefined (P1-03).  The program/VBO are
     * re-bound by the next scene through overlay_tex_bind_gl(). */
    for (int i = 0; i < g_n + OVERLAY_TEX_MAX; i++) {
        Entry *e = i < g_n ? &g_e[i] : &g_part[i - g_n];
        e->tex = 0;
        e->tex_w = e->tex_h = 0;
        e->dirty = 0;
    }
    g_prog = 0;
    g_vbo = 0;
}

void overlay_tex_shutdown(void) {
    for (int i = 0; i < g_n + OVERLAY_TEX_MAX; i++) {
        Entry *e = i < g_n ? &g_e[i] : &g_part[i - g_n];
        glBindTexture(GL_TEXTURE_2D, 0);
        if (e->tex) glDeleteTextures(1, &e->tex);
        free(e->buf);
        memset(e, 0, sizeof *e);
    }
    g_n = 0;
}
