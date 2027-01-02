/* gpu_row.c - see gpu_row.h. */
#include "frontends/lvgl/ui/gpu_row.h"
#include "frontends/lvgl/ui/assets/note_icon.h"
#include "frontends/lvgl/ui/ui_geometry.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "shared/log.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NOTE_PX 40          /* as in cover_thumb_create() */

void gpu_row_cover_release(GpuRowCover *cv) {
    if (cv->pin >= 0) cover_thumbs_release(cv->pin);
    cv->pin = -1;
    cv->key[0] = 0;
}

static const lv_image_dsc_t *cover_for(const UiListRow *r, GpuRowCover *cv) {
    /* The same order as cover_thumb_set_track_group(). */
    const char *given = r->cover[0] ? r->cover : r->group[0] ? r->group : NULL;
    const char *key = given ? given : r->track;
    if (cv->pin >= 0 && strcmp(cv->key, key)) gpu_row_cover_release(cv);
    if (cv->pin < 0 && key[0]) {
        cv->pin = cover_thumbs_acquire_key(given, r->cover, r->track, NULL);
        snprintf(cv->key, sizeof(cv->key), "%s", key);
    }
    if (cv->pin < 0) return NULL;
    const lv_image_dsc_t *dsc = cover_thumbs_dsc(cv->pin);
    if (!dsc) cover_thumbs_ensure(cv->pin, r->cover, r->track);
    if (!dsc && getenv("COVER_DEBUG"))
        LOG_D("gpu-row", "no cover pin=%d key=%.60s\n", cv->pin, key);
    return dsc;
}

/* How much of pixel x, y is inside a square with round corners, 0..255. */
static int inside(int x, int y, int size, int radius) {
    int cx = x < radius ? radius : x >= size - radius ? size - radius : -1;
    int cy = y < radius ? radius : y >= size - radius ? size - radius : -1;
    if (cx < 0 || cy < 0) return 255;
    float dx = (float)x + 0.5f - (float)cx, dy = (float)y + 0.5f - (float)cy;
    float a = (float)radius + 0.5f - sqrtf(dx * dx + dy * dy);
    return a <= 0 ? 0 : a >= 1 ? 255 : (int)(a * 255.0f);
}

static void blend(uint8_t *dst, const uint8_t *src, int a) {
    for (int i = 0; i < 3; i++)
        dst[i] = (uint8_t)(dst[i] + (src[i] - dst[i]) * a / 255);
}

/* The thumbnail, cropped to a square and averaged between its pixels. */
static void paint_cover(VisCanvas *c, const lv_image_dsc_t *dsc, int x0, int y0,
                        int size) {
    int sw = (int)dsc->header.w, sh = (int)dsc->header.h;
    int stride = (int)dsc->header.stride, radius = ui_sz(UI_RADIUS_S);
    if (!dsc->data || sw < 2 || sh < 2 || stride <= 0) return;
    int side = sw < sh ? sw : sh, left = (sw - side) / 2, top = (sh - side) / 2;
    int step = (side << 8) / size;
    for (int y = 0; y < size && y0 + y < c->ph; y++) {
        int fy = y * step + step / 2 - 128;
        if (fy < 0) fy = 0;
        int sy = fy >> 8, wy = fy & 255, sy1 = sy + 1 < side ? sy + 1 : sy;
        const uint8_t *a = dsc->data + (size_t)(top + sy) * (size_t)stride;
        const uint8_t *b = dsc->data + (size_t)(top + sy1) * (size_t)stride;
        uint8_t *dst = c->data + (size_t)(y0 + y) * (size_t)c->stride + x0 * 4;
        for (int x = 0; x < size; x++, dst += 4) {
            int fx = x * step + step / 2 - 128;
            if (fx < 0) fx = 0;
            int sx = fx >> 8, wx = fx & 255, sx1 = sx + 1 < side ? sx + 1 : sx;
            int p = (left + sx) * 4, q = (left + sx1) * 4;
            uint8_t px[3];
            for (int i = 0; i < 3; i++) {
                int u = a[p + i] * (256 - wx) + a[q + i] * wx;
                int v = b[p + i] * (256 - wx) + b[q + i] * wx;
                px[i] = (uint8_t)((u * (256 - wy) + v * wy) >> 16);
            }
            blend(dst, px, inside(x, y, size, radius));
        }
    }
}

/* The dark tile with a note, for a cover that is missing or on its way. */
static void paint_note(VisCanvas *c, int x, int y, int size) {
    vis_canvas_fill_round_rect(c, x, y, size, size, UI_RADIUS_S, C_ART_BG_RGB);
    const lv_image_dsc_t *d = ui_scale() >= 2 ? &note_icon_80 : &note_icon_40;
    int px = ui_sz(NOTE_PX), sc = ui_scale() > 0 ? ui_scale() : 1;
    int x0 = ui_sz(x + (size - NOTE_PX) / 2), y0 = ui_sz(y + (size - NOTE_PX) / 2);
    int sw = (int)d->header.w, sh = (int)d->header.h;
    for (int dy = 0; dy < px; dy++) {
        const uint8_t *row = d->data + (size_t)(dy * sh / px) * d->header.stride;
        for (int dx = 0; dx < px; dx++) {
            int a = row[dx * sw / px];
            if (a) vis_canvas_px_blend(c, (x0 + dx) / sc, (y0 + dy) / sc,
                                       C_ART_INK_RGB, a);
        }
    }
}

void gpu_row_paint(VisCanvas *c, const UiListRow *r, const UiFonts *fonts,
                   int pressed, GpuRowCover *cv) {
    UiListRowDraw d;
    ui_list_row_draw(&d, r, fonts);
    vis_canvas_clear(c, pressed ? C_HOVER_RGB : C_BG_RGB);
    if (d.cover) {
        const lv_image_dsc_t *dsc = cover_for(r, cv);
        if (dsc) paint_cover(c, dsc, ui_sz(d.cover_x), ui_sz(d.cover_y),
                             ui_sz(d.cover));
        else paint_note(c, d.cover_x, d.cover_y, d.cover);
    } else {
        gpu_row_cover_release(cv);
    }
    if (d.line_w)
        vis_canvas_fill_rect(c, d.line_x, d.h - 1, d.line_w, 1,
                             ui_theme_rgb(d.line));
    VisText tx;
    vis_text_begin(c, &tx);
    for (int i = 0; i < d.texts; i++) {
        const UiListRowText *t = &d.text[i];
        vis_text_draw(&tx, t->font, ui_theme_rgb(t->color), t->x, t->y, t->w,
                      t->text, t->align);
    }
    vis_text_end(&tx);
}
