/* visualizer/canvas.c - see canvas.h. */
#include "frontends/lvgl/visualizer/canvas.h"
#include "frontends/lvgl/ui/ui_scale.h"

#include <math.h>
#include <string.h>

static inline uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

uint32_t vis_rgb(lv_color_t c) {
    return ((uint32_t)c.red << 16) | ((uint32_t)c.green << 8) | c.blue;
}

uint32_t vis_color_lerp(uint32_t a, uint32_t b, double t) {
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
    int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    int r = (int)(ar + (br - ar) * t + 0.5);
    int g = (int)(ag + (bg - ag) * t + 0.5);
    int bl = (int)(ab + (bb - ab) * t + 0.5);
    return ((uint32_t)clamp_u8(r) << 16) | ((uint32_t)clamp_u8(g) << 8) |
           clamp_u8(bl);
}

double vis_db_frac(double db) {
    if (db < -60.0) db = -60.0;
    if (db > 0.0) db = 0.0;
    return (db + 60.0) / 60.0;
}

int vis_canvas_init(VisCanvas *c, lv_obj_t *parent, int x, int y, int w, int h) {
    if (!c || !parent || w <= 0 || h <= 0) return -1;
    *c = (VisCanvas){0};
    c->w = w;
    c->h = h;
    c->pw = ui_sz(w);
    c->ph = ui_sz(h);
    if (c->pw <= 0 || c->ph <= 0) return -1;
    /* c->w/c->h stay in design units (the layout code works in those); the
     * draw buffer and every pixel primitive use c->pw/c->ph. */
    c->buf = lv_draw_buf_create((uint32_t)c->pw, (uint32_t)c->ph,
                                LV_COLOR_FORMAT_ARGB8888, 0);
    if (!c->buf) return -1;
    c->data = c->buf->data;
    c->stride = (int)c->buf->header.stride;
    c->obj = lv_canvas_create(parent);
    if (!c->obj) {
        lv_draw_buf_destroy(c->buf);
        *c = (VisCanvas){0};
        return -1;
    }
    lv_obj_remove_style_all(c->obj);
    lv_obj_set_scrollable(c->obj, false);
    lv_obj_set_pos(c->obj, x, y);
    lv_obj_set_size(c->obj, w, h);
    lv_canvas_set_draw_buf(c->obj, c->buf);
    return 0;
}

void vis_canvas_destroy(VisCanvas *c) {
    if (!c) return;
    if (c->obj) {
        lv_obj_delete(c->obj);
        c->obj = NULL;
    }
    if (c->buf) {
        lv_draw_buf_destroy(c->buf);
        c->buf = NULL;
    }
    c->data = NULL;
    c->w = c->h = c->pw = c->ph = c->stride = 0;
}

void vis_canvas_flush(VisCanvas *c) {
    if (c && c->obj) lv_obj_invalidate(c->obj);
}

void vis_canvas_clear(VisCanvas *c, uint32_t rgb) {
    if (!c || !c->data) return;
    uint32_t v = 0xff000000u | (rgb & 0xffffffu);
    for (int y = 0; y < c->ph; y++) {
        uint32_t *row = (uint32_t *)(c->data + (size_t)y * (size_t)c->stride);
        for (int x = 0; x < c->pw; x++) row[x] = v;
    }
}

static inline void px_raw(VisCanvas *c, int x, int y, uint32_t rgb) {
    if (!c || !c->data || x < 0 || y < 0 || x >= c->pw || y >= c->ph) return;
    uint32_t *row = (uint32_t *)(c->data + (size_t)y * (size_t)c->stride);
    row[x] = 0xff000000u | (rgb & 0xffffffu);
}

static inline void px_blend_raw(VisCanvas *c, int x, int y, uint32_t rgb,
                                int alpha) {
    if (!c || !c->data || x < 0 || y < 0 || x >= c->pw || y >= c->ph) return;
    if (alpha <= 0) return;
    if (alpha >= 255) { px_raw(c, x, y, rgb); return; }
    uint32_t *row = (uint32_t *)(c->data + (size_t)y * (size_t)c->stride);
    uint32_t dst = row[x];
    int dr = (dst >> 16) & 255, dg = (dst >> 8) & 255, db = dst & 255;
    int sr = (rgb >> 16) & 255, sg = (rgb >> 8) & 255, sb = rgb & 255;
    int r = (sr * alpha + dr * (255 - alpha)) / 255;
    int g = (sg * alpha + dg * (255 - alpha)) / 255;
    int b = (sb * alpha + db * (255 - alpha)) / 255;
    row[x] = 0xff000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static void hline_raw(VisCanvas *c, int x0, int x1, int y, uint32_t rgb) {
    if (!c || !c->data || y < 0 || y >= c->ph) return;
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (x0 < 0) x0 = 0;
    if (x1 >= c->pw) x1 = c->pw - 1;
    if (x0 > x1) return;
    uint32_t *row = (uint32_t *)(c->data + (size_t)y * (size_t)c->stride);
    uint32_t v = 0xff000000u | (rgb & 0xffffffu);
    for (int x = x0; x <= x1; x++) row[x] = v;
}

static void vline_raw(VisCanvas *c, int x, int y0, int y1, uint32_t rgb) {
    if (!c || !c->data || x < 0 || x >= c->pw) return;
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (y0 < 0) y0 = 0;
    if (y1 >= c->ph) y1 = c->ph - 1;
    if (y0 > y1) return;
    uint32_t v = 0xff000000u | (rgb & 0xffffffu);
    for (int y = y0; y <= y1; y++) {
        uint32_t *row = (uint32_t *)(c->data + (size_t)y * (size_t)c->stride);
        row[x] = v;
    }
}

static void fill_rect_raw(VisCanvas *c, int x, int y, int w, int h,
                          uint32_t rgb) {
    if (!c || !c->data || w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w - 1;
    int y1 = y + h - 1;
    if (x1 >= c->pw) x1 = c->pw - 1;
    if (y1 >= c->ph) y1 = c->ph - 1;
    if (x0 > x1 || y0 > y1) return;
    uint32_t v = 0xff000000u | (rgb & 0xffffffu);
    for (int yy = y0; yy <= y1; yy++) {
        uint32_t *row = (uint32_t *)(c->data + (size_t)yy * (size_t)c->stride);
        for (int xx = x0; xx <= x1; xx++) row[xx] = v;
    }
}

static void fill_circle_raw(VisCanvas *c, int cx, int cy, int r, uint32_t rgb) {
    if (r < 0) return;
    if (r == 0) { px_raw(c, cx, cy, rgb); return; }
    for (int dy = -r; dy <= r; dy++) {
        int dx = (int)(sqrt((double)(r * r - dy * dy)) + 0.5);
        hline_raw(c, cx - dx, cx + dx, cy + dy, rgb);
    }
}

static void line_raw(VisCanvas *c, int x0, int y0, int x1, int y1,
                     uint32_t rgb) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        px_raw(c, x0, y0, rgb);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* Public entry points: design units in, physical pixels once. */
void vis_canvas_px(VisCanvas *c, int x, int y, uint32_t rgb) {
    px_raw(c, ui_sz(x), ui_sz(y), rgb);
}

void vis_canvas_px_blend(VisCanvas *c, int x, int y, uint32_t rgb, int alpha) {
    px_blend_raw(c, ui_sz(x), ui_sz(y), rgb, alpha);
}

void vis_canvas_hline(VisCanvas *c, int x0, int x1, int y, uint32_t rgb) {
    hline_raw(c, ui_sz(x0), ui_sz(x1), ui_sz(y), rgb);
}

void vis_canvas_vline(VisCanvas *c, int x, int y0, int y1, uint32_t rgb) {
    vline_raw(c, ui_sz(x), ui_sz(y0), ui_sz(y1), rgb);
}

void vis_canvas_line(VisCanvas *c, int x0, int y0, int x1, int y1, uint32_t rgb) {
    line_raw(c, ui_sz(x0), ui_sz(y0), ui_sz(x1), ui_sz(y1), rgb);
}

void vis_canvas_line_w(VisCanvas *c, int x0, int y0, int x1, int y1,
                       uint32_t rgb, int width) {
    x0 = ui_sz(x0); y0 = ui_sz(y0);
    x1 = ui_sz(x1); y1 = ui_sz(y1);
    width = ui_sz(width);
    if (width <= 1) { line_raw(c, x0, y0, x1, y1, rgb); return; }
    int r = width / 2;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        fill_circle_raw(c, x0, y0, r, rgb);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void vis_canvas_fill_rect(VisCanvas *c, int x, int y, int w, int h, uint32_t rgb) {
    fill_rect_raw(c, ui_sz(x), ui_sz(y), ui_sz(w), ui_sz(h), rgb);
}

void vis_canvas_fill_rect_blend(VisCanvas *c, int x, int y, int w, int h,
                                uint32_t rgb, int alpha) {
    x = ui_sz(x); y = ui_sz(y);
    w = ui_sz(w); h = ui_sz(h);
    if (alpha <= 0) return;
    if (alpha >= 255) { fill_rect_raw(c, x, y, w, h, rgb); return; }
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            px_blend_raw(c, xx, yy, rgb, alpha);
}

void vis_canvas_rect(VisCanvas *c, int x, int y, int w, int h, uint32_t rgb) {
    x = ui_sz(x); y = ui_sz(y);
    w = ui_sz(w); h = ui_sz(h);
    if (w <= 0 || h <= 0) return;
    hline_raw(c, x, x + w - 1, y, rgb);
    hline_raw(c, x, x + w - 1, y + h - 1, rgb);
    vline_raw(c, x, y, y + h - 1, rgb);
    vline_raw(c, x + w - 1, y, y + h - 1, rgb);
}

void vis_canvas_fill_round_rect(VisCanvas *c, int x, int y, int w, int h,
                                int radius, uint32_t rgb) {
    x = ui_sz(x); y = ui_sz(y);
    w = ui_sz(w); h = ui_sz(h);
    int r = ui_sz(radius);
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r <= 0) { fill_rect_raw(c, x, y, w, h, rgb); return; }
    for (int yy = 0; yy < h; yy++) {
        int d = 0;
        if (yy < r) {
            int dy = r - yy;
            d = r - (int)(sqrt((double)(r * r - dy * dy)) + 0.5);
        } else if (yy >= h - r) {
            int dy = yy - (h - r - 1);
            d = r - (int)(sqrt((double)(r * r - dy * dy)) + 0.5);
        }
        hline_raw(c, x + d, x + w - 1 - d, y + yy, rgb);
    }
}

void vis_canvas_round_rect(VisCanvas *c, int x, int y, int w, int h,
                           int radius, uint32_t rgb) {
    x = ui_sz(x); y = ui_sz(y);
    w = ui_sz(w); h = ui_sz(h);
    int r = ui_sz(radius);
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r <= 0) {
        hline_raw(c, x, x + w - 1, y, rgb);
        hline_raw(c, x, x + w - 1, y + h - 1, rgb);
        vline_raw(c, x, y, y + h - 1, rgb);
        vline_raw(c, x + w - 1, y, y + h - 1, rgb);
        return;
    }
    hline_raw(c, x + r, x + w - 1 - r, y, rgb);
    hline_raw(c, x + r, x + w - 1 - r, y + h - 1, rgb);
    vline_raw(c, x, y + r, y + h - 1 - r, rgb);
    vline_raw(c, x + w - 1, y + r, y + h - 1 - r, rgb);
    for (int i = 0; i <= r; i++) {
        int dy = r - i;
        int dx = r - (int)(sqrt((double)(r * r - dy * dy)) + 0.5);
        px_raw(c, x + dx, y + dy, rgb);
        px_raw(c, x + w - 1 - dx, y + dy, rgb);
        px_raw(c, x + dx, y + h - 1 - dy, rgb);
        px_raw(c, x + w - 1 - dx, y + h - 1 - dy, rgb);
    }
}

void vis_canvas_fill_circle(VisCanvas *c, int cx, int cy, int r, uint32_t rgb) {
    fill_circle_raw(c, ui_sz(cx), ui_sz(cy), ui_sz(r), rgb);
}

void vis_canvas_circle(VisCanvas *c, int cx, int cy, int r, uint32_t rgb) {
    cx = ui_sz(cx); cy = ui_sz(cy); r = ui_sz(r);
    if (r <= 0) { px_raw(c, cx, cy, rgb); return; }
    for (int dy = -r; dy <= r; dy++) {
        int dx = (int)(sqrt((double)(r * r - dy * dy)) + 0.5);
        px_raw(c, cx - dx, cy + dy, rgb);
        px_raw(c, cx + dx, cy + dy, rgb);
    }
    for (int dx = -r; dx <= r; dx++) {
        int dy = (int)(sqrt((double)(r * r - dx * dx)) + 0.5);
        px_raw(c, cx + dx, cy - dy, rgb);
        px_raw(c, cx + dx, cy + dy, rgb);
    }
}

void vis_canvas_ring(VisCanvas *c, int cx, int cy, int r_out, int r_in,
                     uint32_t rgb) {
    cx = ui_sz(cx); cy = ui_sz(cy);
    r_out = ui_sz(r_out); r_in = ui_sz(r_in);
    if (r_out <= 0) return;
    if (r_in < 0) r_in = 0;
    if (r_in > r_out) { int t = r_in; r_in = r_out; r_out = t; }
    for (int dy = -r_out; dy <= r_out; dy++) {
        int xo = (int)(sqrt((double)(r_out * r_out - dy * dy)) + 0.5);
        int xi = -1;
        if (dy > -r_in && dy < r_in)
            xi = (int)(sqrt((double)(r_in * r_in - dy * dy)) + 0.5);
        if (xi < 0) hline_raw(c, cx - xo, cx + xo, cy + dy, rgb);
        else {
            hline_raw(c, cx - xo, cx - xi - 1, cy + dy, rgb);
            hline_raw(c, cx + xi + 1, cx + xo, cy + dy, rgb);
        }
    }
}

void vis_canvas_fill_vgradient(VisCanvas *c, int x, int y, int w, int h,
                               uint32_t top, uint32_t bottom) {
    x = ui_sz(x); y = ui_sz(y);
    w = ui_sz(w); h = ui_sz(h);
    if (!c || w <= 0 || h <= 0) return;
    int y1 = y + h - 1;
    for (int yy = y; yy <= y1; yy++) {
        double t = h > 1 ? (double)(yy - y) / (double)(h - 1) : 0.0;
        uint32_t col = vis_color_lerp(top, bottom, t);
        hline_raw(c, x, x + w - 1, yy, col);
    }
}

/* ------------------------------------------------------------------ */
/* text                                                               */
/* ------------------------------------------------------------------ */

static int utf8_decode(const char *s, uint32_t *cp) {
    const unsigned char *p = (const unsigned char *)s;
    if (p[0] < 0x80) { *cp = p[0]; return 1; }
    if ((p[0] & 0xe0) == 0xc0) {
        *cp = ((uint32_t)(p[0] & 0x1f) << 6) | (p[1] & 0x3f);
        return 2;
    }
    if ((p[0] & 0xf0) == 0xe0) {
        *cp = ((uint32_t)(p[0] & 0x0f) << 12) |
              ((uint32_t)(p[1] & 0x3f) << 6) | (p[2] & 0x3f);
        return 3;
    }
    if ((p[0] & 0xf8) == 0xf0) {
        *cp = ((uint32_t)(p[0] & 0x07) << 18) |
              ((uint32_t)(p[1] & 0x3f) << 12) |
              ((uint32_t)(p[2] & 0x3f) << 6) | (p[3] & 0x3f);
        return 4;
    }
    *cp = '?';
    return 1;
}


static int fit_text(const char *s, const lv_font_t *font, int max_w,
                    char *out, size_t cap) {
    /* Keep room for a trailing ellipsis so truncated rows read as truncated
     * instead of looking like they simply end. */
    int ell_w = lv_font_get_glyph_width(font, 0x2026, 0);
    int w = 0;
    size_t o = 0;
    const char *p = s;
    int truncated = 0;
    while (*p) {
        uint32_t cp = 0;
        int n = utf8_decode(p, &cp);
        int cw = lv_font_get_glyph_width(font, cp, 0);
        int reserve = p[n] ? ell_w : 0;
        if (w + cw + reserve > max_w) { truncated = 1; break; }
        if (o + (size_t)n + 1 >= cap) { truncated = 1; break; }
        memcpy(out + o, p, (size_t)n);
        o += (size_t)n;
        p += n;
        w += cw;
    }
    if (truncated && o + 4 <= cap) {
        memcpy(out + o, "\xE2\x80\xA6", 3);
        o += 3;
        w += ell_w;
    }
    out[o] = 0;
    return w;
}

void vis_text_begin(VisCanvas *c, VisText *t) {
    if (!c || !t || !c->obj) return;
    t->c = c;
    t->active = 1;
    t->used = 0;
    lv_canvas_init_layer(c->obj, &t->layer);
}

void vis_text_draw(VisText *t, const lv_font_t *font, uint32_t rgb,
                   int x, int y, int max_w, const char *text,
                   lv_text_align_t align) {
    if (!t || !t->active || !font || !text || !text[0] || max_w <= 0) return;
    if (t->used >= (int)(sizeof(t->storage) / sizeof(t->storage[0]))) return;
    /* Layout passes design units; the canvas buffer is design*scale. */
    x = ui_sz(x);
    y = ui_sz(y);
    max_w = ui_sz(max_w);
    char *fit = t->storage[t->used++];
    int w = fit_text(text, font, max_w, fit, sizeof(t->storage[0]));
    if (!fit[0]) return;
    int tx = x;
    if (align == LV_TEXT_ALIGN_CENTER) tx = x + (max_w - w) / 2;
    else if (align == LV_TEXT_ALIGN_RIGHT) tx = x + max_w - w;

    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.font = font;
    dsc.color = lv_color_hex(rgb);
    dsc.text = fit;
    dsc.text_length = (uint32_t)strlen(fit);
    dsc.align = LV_TEXT_ALIGN_LEFT;
    dsc.opa = LV_OPA_COVER;
    lv_area_t coords = { tx, y, tx + w + 1, y + lv_font_get_line_height(font) };
    lv_draw_label(&t->layer, &dsc, &coords);
}

void vis_text_end(VisText *t) {
    if (!t || !t->active || !t->c || !t->c->obj) return;
    /* With LV_USE_OS=0 the draw unit has no background dispatcher, so
     * lv_canvas_finish_layer() would block in its first
     * lv_draw_dispatch_wait_for_request().  Queue one dispatch first, exactly
     * like a refresh does before it drains a layer. */
    lv_draw_dispatch_request();
    lv_canvas_finish_layer(t->c->obj, &t->layer);
    t->active = 0;
}

void vis_canvas_rotate_90_at(const VisCanvas *src, VisCanvas *dst,
                             int dx, int dy) {
    if (!src || !dst || !src->data || !dst->data) return;
    if (src->ph != dst->pw) return;
    dx = ui_sz(dx);
    dy = ui_sz(dy);
    if (dx < 0 || dy < 0) return;
    if (dx + src->ph > dst->pw || dy + src->pw > dst->ph) return;
    for (int sy = 0; sy < src->ph; sy++) {
        const uint32_t *srow = (const uint32_t *)(src->data +
                                                  (size_t)sy * (size_t)src->stride);
        for (int sx = 0; sx < src->pw; sx++)
            px_raw(dst, dx + dst->pw - 1 - sy, dy + sx,
                   srow[sx] & 0xffffffu);
    }
}

void vis_canvas_rotate_90(const VisCanvas *src, VisCanvas *dst) {
    if (!src || !dst) return;
    if (src->pw != dst->ph || src->ph != dst->pw) return;
    vis_canvas_rotate_90_at(src, dst, 0, 0);
}
