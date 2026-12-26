// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_gfx.c - 2D BGRA software rasterizer & metallic Classic casing. */
#include "classic_gfx.h"

#include <math.h>
#include <string.h>

static uint32_t blend_px(uint32_t dst, uint32_t src, uint32_t a) {
    if (a == 0) return dst;
    if (a >= 255) return 0xFF000000u | (src & 0x00FFFFFFu);
    uint32_t inv = 255u - a;
    uint32_t rb = ((src & 0x00FF00FFu) * a + (dst & 0x00FF00FFu) * inv + 0x00800080u) >> 8;
    uint32_t g  = ((src & 0x0000FF00u) * a + (dst & 0x0000FF00u) * inv + 0x00008000u) >> 8;
    return 0xFF000000u | (rb & 0x00FF00FFu) | (g & 0x0000FF00u);
}

static uint32_t lerp_col(uint32_t a, uint32_t b, int num, int den) {
    if (den <= 0) return a;
    if (num <= 0) return a;
    if (num >= den) return b;
    uint32_t t = (uint32_t)((num * 255) / den);
    uint32_t inv = 255u - t;
    uint32_t r = (((a >> 16) & 0xFFu) * inv + ((b >> 16) & 0xFFu) * t) / 255u;
    uint32_t g = (((a >> 8)  & 0xFFu) * inv + ((b >> 8)  & 0xFFu) * t) / 255u;
    uint32_t bl = ((a & 0xFFu) * inv + (b & 0xFFu) * t) / 255u;
    return 0xFF000000u | (r << 16) | (g << 8) | bl;
}

static inline void put_px_a(ClassicCanvas *c, int x, int y, uint32_t col, uint32_t a) {
    if (x < c->clip_x0 || x >= c->clip_x1 || y < c->clip_y0 || y >= c->clip_y1)
        return;
    uint32_t *p = &c->px[(size_t)y * (size_t)c->w + (size_t)x];
    *p = blend_px(*p, col, a);
}

void cg_init(ClassicCanvas *c, uint32_t *px, int w, int h) {
    c->px = px;
    c->w = w;
    c->h = h;
    cg_reset_clip(c);
}

void cg_set_clip(ClassicCanvas *c, int x, int y, int w, int h) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > c->w ? c->w : x + w;
    int y1 = y + h > c->h ? c->h : y + h;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    c->clip_x0 = x0;
    c->clip_y0 = y0;
    c->clip_x1 = x1;
    c->clip_y1 = y1;
}

void cg_reset_clip(ClassicCanvas *c) {
    c->clip_x0 = 0;
    c->clip_y0 = 0;
    c->clip_x1 = c->w;
    c->clip_y1 = c->h;
}

void cg_fill_rect(ClassicCanvas *c, int x, int y, int w, int h, uint32_t col) {
    int x0 = x < c->clip_x0 ? c->clip_x0 : x;
    int y0 = y < c->clip_y0 ? c->clip_y0 : y;
    int x1 = x + w > c->clip_x1 ? c->clip_x1 : x + w;
    int y1 = y + h > c->clip_y1 ? c->clip_y1 : y + h;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = c->px + (size_t)py * (size_t)c->w;
        for (int px = x0; px < x1; px++) row[px] = col;
    }
}

void cg_blend_rect(ClassicCanvas *c, int x, int y, int w, int h, uint32_t col) {
    uint32_t a = (col >> 24) & 0xFFu;
    if (a == 0) return;
    if (a == 255) { cg_fill_rect(c, x, y, w, h, col); return; }
    int x0 = x < c->clip_x0 ? c->clip_x0 : x;
    int y0 = y < c->clip_y0 ? c->clip_y0 : y;
    int x1 = x + w > c->clip_x1 ? c->clip_x1 : x + w;
    int y1 = y + h > c->clip_y1 ? c->clip_y1 : y + h;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = c->px + (size_t)py * (size_t)c->w;
        for (int px = x0; px < x1; px++) row[px] = blend_px(row[px], col, a);
    }
}

void cg_vgrad_rect(ClassicCanvas *c, int x, int y, int w, int h,
                   uint32_t top, uint32_t bot) {
    if (h <= 0 || w <= 0) return;
    int x0 = x < c->clip_x0 ? c->clip_x0 : x;
    int y0 = y < c->clip_y0 ? c->clip_y0 : y;
    int x1 = x + w > c->clip_x1 ? c->clip_x1 : x + w;
    int y1 = y + h > c->clip_y1 ? c->clip_y1 : y + h;
    int den = h > 1 ? h - 1 : 1;
    for (int py = y0; py < y1; py++) {
        uint32_t col = lerp_col(top, bot, py - y, den);
        uint32_t *row = c->px + (size_t)py * (size_t)c->w;
        for (int px = x0; px < x1; px++) row[px] = col;
    }
}

void cg_gloss_bar(ClassicCanvas *c, int x, int y, int w, int h,
                  uint32_t t0, uint32_t t1, uint32_t b0, uint32_t b1) {
    int half = h / 2;
    cg_vgrad_rect(c, x, y, w, half, t0, t1);
    cg_vgrad_rect(c, x, y + half, w, h - half, b0, b1);
}

static float round_rect_alpha(int px, int py, int x, int y, int w, int h, int r) {
    float cx0 = (float)(x + r);
    float cy0 = (float)(y + r);
    float cx1 = (float)(x + w - 1 - r);
    float cy1 = (float)(y + h - 1 - r);
    float fx = (float)px;
    float fy = (float)py;
    float dx = fx < cx0 ? cx0 - fx : (fx > cx1 ? fx - cx1 : 0.0f);
    float dy = fy < cy0 ? cy0 - fy : (fy > cy1 ? fy - cy1 : 0.0f);
    if (dx == 0.0f && dy == 0.0f) return 1.0f;
    float dist = sqrtf(dx * dx + dy * dy) - (float)r;
    if (dist <= -0.5f) return 1.0f;
    if (dist >= 0.5f) return 0.0f;
    return 0.5f - dist;
}

void cg_round_rect(ClassicCanvas *c, int x, int y, int w, int h,
                   int r, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    uint32_t base_a = (col >> 24) & 0xFFu;
    int x0 = x < c->clip_x0 ? c->clip_x0 : x;
    int y0 = y < c->clip_y0 ? c->clip_y0 : y;
    int x1 = x + w > c->clip_x1 ? c->clip_x1 : x + w;
    int y1 = y + h > c->clip_y1 ? c->clip_y1 : y + h;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = c->px + (size_t)py * (size_t)c->w;
        for (int px = x0; px < x1; px++) {
            float cov = round_rect_alpha(px, py, x, y, w, h, r);
            if (cov <= 0.0f) continue;
            uint32_t a = (uint32_t)(cov * (float)base_a + 0.5f);
            row[px] = blend_px(row[px], col, a);
        }
    }
}

void cg_round_vgrad(ClassicCanvas *c, int x, int y, int w, int h,
                    int r, uint32_t top, uint32_t bot) {
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int x0 = x < c->clip_x0 ? c->clip_x0 : x;
    int y0 = y < c->clip_y0 ? c->clip_y0 : y;
    int x1 = x + w > c->clip_x1 ? c->clip_x1 : x + w;
    int y1 = y + h > c->clip_y1 ? c->clip_y1 : y + h;
    int den = h > 1 ? h - 1 : 1;
    for (int py = y0; py < y1; py++) {
        uint32_t col = lerp_col(top, bot, py - y, den);
        uint32_t *row = c->px + (size_t)py * (size_t)c->w;
        for (int px = x0; px < x1; px++) {
            float cov = round_rect_alpha(px, py, x, y, w, h, r);
            if (cov <= 0.0f) continue;
            uint32_t a = (uint32_t)(cov * 255.0f + 0.5f);
            row[px] = blend_px(row[px], col, a);
        }
    }
}

void cg_hline(ClassicCanvas *c, int x, int y, int w, uint32_t col) {
    cg_blend_rect(c, x, y, w, 1, col);
}

void cg_vline(ClassicCanvas *c, int x, int y, int h, uint32_t col) {
    cg_blend_rect(c, x, y, 1, h, col);
}

void cg_rect_outline(ClassicCanvas *c, int x, int y, int w, int h, uint32_t col) {
    cg_hline(c, x, y, w, col);
    cg_hline(c, x, y + h - 1, w, col);
    cg_vline(c, x, y, h, col);
    cg_vline(c, x + w - 1, y, h, col);
}

void cg_blit_scaled(ClassicCanvas *c, const uint32_t *src, int sw, int sh,
                    int dx, int dy, int dw, int dh) {
    if (!src || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    int x0 = dx < c->clip_x0 ? c->clip_x0 : dx;
    int y0 = dy < c->clip_y0 ? c->clip_y0 : dy;
    int x1 = dx + dw > c->clip_x1 ? c->clip_x1 : dx + dw;
    int y1 = dy + dh > c->clip_y1 ? c->clip_y1 : dy + dh;
    /* 16.8 fixed-point bilinear filter for crisp scaled album covers. */
    int64_t step_x = ((int64_t)sw << 8) / dw;
    int64_t step_y = ((int64_t)sh << 8) / dh;
    for (int py = y0; py < y1; py++) {
        int64_t fy = (int64_t)(py - dy) * step_y;
        int sy0 = (int)(fy >> 8);
        int wy = (int)(fy & 0xFF);
        if (sy0 >= sh) sy0 = sh - 1;
        int sy1 = sy0 + 1 < sh ? sy0 + 1 : sy0;
        const uint32_t *r0 = src + (size_t)sy0 * (size_t)sw;
        const uint32_t *r1 = src + (size_t)sy1 * (size_t)sw;
        uint32_t *drow = c->px + (size_t)py * (size_t)c->w;
        for (int px = x0; px < x1; px++) {
            int64_t fx = (int64_t)(px - dx) * step_x;
            int sx0 = (int)(fx >> 8);
            int wx = (int)(fx & 0xFF);
            if (sx0 >= sw) sx0 = sw - 1;
            int sx1 = sx0 + 1 < sw ? sx0 + 1 : sx0;
            uint32_t c00 = r0[sx0], c10 = r0[sx1];
            uint32_t c01 = r1[sx0], c11 = r1[sx1];
            uint32_t iwx = (uint32_t)(256 - wx), iwy = (uint32_t)(256 - wy);
            uint32_t w00 = iwx * iwy, w10 = (uint32_t)wx * iwy;
            uint32_t w01 = iwx * (uint32_t)wy, w11 = (uint32_t)wx * (uint32_t)wy;
            uint32_t r = (((c00 >> 16) & 0xFFu) * w00 + ((c10 >> 16) & 0xFFu) * w10 +
                          ((c01 >> 16) & 0xFFu) * w01 + ((c11 >> 16) & 0xFFu) * w11) >> 16;
            uint32_t g = (((c00 >> 8) & 0xFFu) * w00 + ((c10 >> 8) & 0xFFu) * w10 +
                          ((c01 >> 8) & 0xFFu) * w01 + ((c11 >> 8) & 0xFFu) * w11) >> 16;
            uint32_t b = ((c00 & 0xFFu) * w00 + (c10 & 0xFFu) * w10 +
                          (c01 & 0xFFu) * w01 + (c11 & 0xFFu) * w11) >> 16;
            drow[px] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
}

void cg_blit_reflection(ClassicCanvas *c, const uint32_t *src, int sw, int sh,
                        int dx, int dy, int dw, int refl_h, uint8_t max_alpha) {
    if (!src || sw <= 0 || sh <= 0 || dw <= 0 || refl_h <= 0) return;
    int x0 = dx < c->clip_x0 ? c->clip_x0 : dx;
    int y0 = dy < c->clip_y0 ? c->clip_y0 : dy;
    int x1 = dx + dw > c->clip_x1 ? c->clip_x1 : dx + dw;
    int y1 = dy + refl_h > c->clip_y1 ? c->clip_y1 : dy + refl_h;
    for (int py = y0; py < y1; py++) {
        int ry = py - dy;
        int sy = sh - 1 - (int)((int64_t)ry * sh / dw);
        if (sy < 0) sy = 0;
        uint32_t a = (uint32_t)max_alpha * (uint32_t)(refl_h - ry) /
                     (uint32_t)refl_h;
        const uint32_t *srow = src + (size_t)sy * (size_t)sw;
        uint32_t *drow = c->px + (size_t)py * (size_t)c->w;
        for (int px = x0; px < x1; px++) {
            int sx = (int)((int64_t)(px - dx) * sw / dw);
            if (sx >= sw) sx = sw - 1;
            drow[px] = blend_px(drow[px], srow[sx], a);
        }
    }
}

void cg_icon_play(ClassicCanvas *c, int x, int y, int sz, uint32_t col) {
    int half = sz / 2;
    for (int row = 0; row < sz; row++) {
        int dist = row < half ? row : (sz - 1 - row);
        int w = (dist * sz) / (half > 0 ? half : 1) + 1;
        cg_fill_rect(c, x, y + row, w, 1, col);
    }
}

void cg_icon_pause(ClassicCanvas *c, int x, int y, int sz, uint32_t col) {
    int bw = sz / 3;
    if (bw < 2) bw = 2;
    cg_fill_rect(c, x, y, bw, sz, col);
    cg_fill_rect(c, x + sz - bw, y, bw, sz, col);
}

static float seg_dist(float px, float py, float ax, float ay,
                      float bx, float by) {
    float vx = bx - ax, vy = by - ay;
    float wx = px - ax, wy = py - ay;
    float len2 = vx * vx + vy * vy;
    float t = (len2 > 1e-6f) ? ((wx * vx + wy * vy) / len2) : 0.0f;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    float dx = wx - vx * t, dy = wy - vy * t;
    return sqrtf(dx * dx + dy * dy);
}

void cg_icon_chevron(ClassicCanvas *c, int x, int y, int sz, uint32_t col) {
    /* Sleek SDF anti-aliased rounded-cap chevron (authentic Retina Classic look). */
    float h = (float)sz;
    float w = h * 0.56f;
    float x0 = (float)x + 1.5f;
    float x1 = x0 + w;
    float y0 = (float)y + 1.5f;
    float y1 = (float)y + h - 1.5f;
    float ym = 0.5f * (y0 + y1);
    float rad = 1.05f;
    int bx0 = x - 1, bx1 = x + (int)w + 4;
    int by0 = y - 1, by1 = y + sz + 2;
    for (int py = by0; py <= by1; py++) {
        for (int px = bx0; px <= bx1; px++) {
            float fx = (float)px + 0.5f;
            float fy = (float)py + 0.5f;
            float d1 = seg_dist(fx, fy, x0, y0, x1, ym);
            float d2 = seg_dist(fx, fy, x1, ym, x0, y1);
            float d = d1 < d2 ? d1 : d2;
            float cov = rad + 0.55f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            put_px_a(c, px, py, col, (uint32_t)(cov * 255.0f + 0.5f));
        }
    }
}

void cg_draw_cover_placeholder(ClassicCanvas *c, int x, int y, int sz,
                               bool dark_bg) {
    /* Refined studio album sleeve with anti-aliased pressed vinyl disc,
     * micro-grooves, subtle diagonal sheen, and brushed metallic label. */
    uint32_t bg_top = dark_bg ? cg_rgb(44, 49, 60)   : cg_rgb(232, 237, 245);
    uint32_t bg_bot = dark_bg ? cg_rgb(20, 23, 30)   : cg_rgb(204, 212, 226);
    cg_vgrad_rect(c, x, y, sz, sz, bg_top, bg_bot);

    float cx = (float)x + (float)sz * 0.5f;
    float cy = (float)y + (float)sz * 0.5f;
    float r_disc  = (float)sz * 0.37f;
    float r_label = (float)sz * 0.145f;
    float r_hole  = (float)sz * 0.032f;

    int x0 = x < c->clip_x0 ? c->clip_x0 : x;
    int y0 = y < c->clip_y0 ? c->clip_y0 : y;
    int x1 = x + sz > c->clip_x1 ? c->clip_x1 : x + sz;
    int y1 = y + sz > c->clip_y1 ? c->clip_y1 : y + sz;

    for (int py = y0; py < y1; py++) {
        float dy = ((float)py + 0.5f) - cy;
        float sdy = dy - 3.0f;
        for (int px = x0; px < x1; px++) {
            float dx = ((float)px + 0.5f) - cx;
            float sd = sqrtf(dx * dx + sdy * sdy);
            if (sd > r_disc - 2.0f && sd < r_disc + 9.0f) {
                float sa = 1.0f - (sd - (r_disc - 2.0f)) / 11.0f;
                if (sa > 0.0f) {
                    uint32_t sh_a = (uint32_t)(sa * sa * (dark_bg ? 95.0f : 52.0f));
                    put_px_a(c, px, py, cg_rgb(8, 10, 14), sh_a);
                }
            }

            float d = sqrtf(dx * dx + dy * dy);
            if (d > r_disc + 1.0f) continue;

            float cov = r_disc + 0.5f - d;
            if (cov > 1.0f) cov = 1.0f;
            if (cov <= 0.0f) continue;

            /* Vinyl base with micro-grooves + diagonal anisotropic sheen */
            float ang = atan2f(dy, dx);
            float sheen = cosf(2.0f * (ang + 0.72f));
            if (sheen < 0.0f) sheen = 0.0f;
            sheen = sheen * sheen;
            float groove = 0.5f + 0.5f * sinf(d * 1.45f);
            int base = dark_bg ? 26 : 42;
            int v = base + (int)(sheen * (dark_bg ? 34.0f : 42.0f)) +
                    (int)(groove * 5.0f);
            if (d > r_disc - 1.6f) v += 18;
            if (v > 255) v = 255;
            uint32_t vinyl_col = cg_rgb((uint8_t)v,
                                        (uint8_t)(v + 2 > 255 ? 255 : v + 2),
                                        (uint8_t)(v + 6 > 255 ? 255 : v + 6));

            uint32_t col = vinyl_col;
            if (d < r_label + 1.0f) {
                float t = (dy + r_label) / (2.0f * r_label);
                if (t < 0.0f) t = 0.0f;
                if (t > 1.0f) t = 1.0f;
                uint32_t lt = dark_bg ? cg_rgb(92, 152, 226) : cg_rgb(96, 166, 240);
                uint32_t lb = dark_bg ? cg_rgb(46, 98, 174)  : cg_rgb(44, 114, 206);
                uint32_t lcol = lerp_col(lt, lb, (int)(t * 100.0f), 100);
                float lcov = r_label + 0.5f - d;
                if (lcov > 1.0f) lcov = 1.0f;
                if (lcov > 0.0f)
                    col = blend_px(vinyl_col, lcol, (uint32_t)(lcov * 255.0f + 0.5f));
            }
            if (d < r_hole + 1.0f) {
                uint32_t hcol = dark_bg ? cg_rgb(22, 26, 34) : cg_rgb(218, 224, 234);
                float hcov = r_hole + 0.5f - d;
                if (hcov > 1.0f) hcov = 1.0f;
                if (hcov > 0.0f)
                    col = blend_px(col, hcol, (uint32_t)(hcov * 255.0f + 0.5f));
            }
            put_px_a(c, px, py, col, (uint32_t)(cov * 255.0f + 0.5f));
        }
    }

    cg_rect_outline(c, x, y, sz, sz,
                    dark_bg ? cg_rgba(255, 255, 255, 34) : cg_rgba(0, 0, 0, 38));
    cg_hline(c, x + 1, y + 1, sz - 2,
             dark_bg ? cg_rgba(255, 255, 255, 22) : cg_rgba(255, 255, 255, 160));
}

void cg_icon_battery(ClassicCanvas *c, int x, int y, int pct, bool charging) {
    int bw = 34, bh = 17;
    cg_rect_outline(c, x, y, bw, bh, cg_rgb(72, 80, 92));
    cg_fill_rect(c, x + bw, y + 5, 3, 7, cg_rgb(72, 80, 92));
    cg_fill_rect(c, x + 1, y + 1, bw - 2, bh - 2, cg_rgb(232, 236, 240));
    if (pct < 0) pct = 50;
    if (pct > 100) pct = 100;
    int fw = ((bw - 4) * pct) / 100;
    if (fw < 2 && pct > 0) fw = 2;
    uint32_t top = pct <= 15 ? cg_rgb(245, 96, 86) : cg_rgb(138, 224, 96);
    uint32_t bot = pct <= 15 ? cg_rgb(198, 42, 34) : cg_rgb(66, 168, 42);
    if (fw > 0) cg_vgrad_rect(c, x + 2, y + 2, fw, bh - 4, top, bot);
    if (charging) {
        int cx = x + bw / 2;
        cg_fill_rect(c, cx, y + 3, 2, 6, cg_rgb(255, 244, 150));
        cg_fill_rect(c, cx - 2, y + 8, 6, 2, cg_rgb(255, 244, 150));
        cg_fill_rect(c, cx - 1, y + 9, 2, 5, cg_rgb(255, 244, 150));
    }
}

void cg_icon_diamond(ClassicCanvas *c, int cx, int cy, int r, uint32_t col) {
    for (int dy = -r; dy <= r; dy++) {
        int span = r - (dy < 0 ? -dy : dy);
        cg_fill_rect(c, cx - span, cy + dy, span * 2 + 1, 1, col);
    }
}

static void draw_skip_glyph(ClassicCanvas *c, int cx, int cy, int dir, uint32_t col) {
    /* Classic |<< or >>| icon sized for 245-301 PPI panels */
    int sz = 14;
    if (dir > 0) {
        cg_icon_play(c, cx - 15, cy - sz / 2, sz, col);
        cg_icon_play(c, cx - 2, cy - sz / 2, sz, col);
        cg_fill_rect(c, cx + 12, cy - sz / 2, 3, sz, col);
    } else {
        cg_fill_rect(c, cx - 16, cy - sz / 2, 3, sz, col);
        for (int row = 0; row < sz; row++) {
            int half = sz / 2;
            int dist = row < half ? row : (sz - 1 - row);
            int w = (dist * sz) / (half > 0 ? half : 1) + 1;
            cg_fill_rect(c, cx - 12 + (sz - w), cy - half + row, w, 1, col);
            cg_fill_rect(c, cx + 1 + (sz - w), cy - half + row, w, 1, col);
        }
    }
}

void cg_bake_shell(uint32_t *bg, const ClassicLayout *lay, ClassicTheme theme) {
    ClassicCanvas c;
    cg_init(&c, bg, lay->panel_w, lay->panel_h);

    bool dark = (theme == CLASSIC_THEME_BLACK);
    uint32_t body_top = dark ? cg_rgb(54, 58, 66)  : cg_rgb(226, 229, 234);
    uint32_t body_bot = dark ? cg_rgb(28, 31, 36)  : cg_rgb(194, 198, 206);
    cg_vgrad_rect(&c, 0, 0, lay->panel_w, lay->panel_h, body_top, body_bot);

    /* Subtle brushed anodized horizontal micro-grain */
    uint32_t grain = dark ? cg_rgba(255, 255, 255, 5) : cg_rgba(255, 255, 255, 16);
    for (int y = 0; y < lay->panel_h; y += 3) {
        if (((y * 2654435761u) >> 29) & 1u)
            cg_hline(&c, 0, y, lay->panel_w, grain);
    }
    /* Subtle edge metallic bevel */
    cg_hline(&c, 0, 0, lay->panel_w,
             dark ? cg_rgb(90, 96, 108) : cg_rgb(246, 248, 250));
    cg_vline(&c, 0, 0, lay->panel_h,
             dark ? cg_rgba(255, 255, 255, 18) : cg_rgba(255, 255, 255, 90));
    cg_vline(&c, lay->panel_w - 1, 0, lay->panel_h, cg_rgba(0, 0, 0, 48));

    /* Recessed glossy black bezel whose 4 corner arcs are centered exactly on
     * the 4 sharp corners of the LCD viewport (uniform thickness = BEZEL_R). */
    cg_round_rect(&c, CLASSIC_BEZEL_X - 2, CLASSIC_BEZEL_Y - 2,
                  CLASSIC_BEZEL_W + 4, CLASSIC_BEZEL_H + 4,
                  CLASSIC_BEZEL_R + 2,
                  dark ? cg_rgba(255, 255, 255, 24) : cg_rgba(255, 255, 255, 130));
    cg_round_rect(&c, CLASSIC_BEZEL_X, CLASSIC_BEZEL_Y,
                  CLASSIC_BEZEL_W, CLASSIC_BEZEL_H, CLASSIC_BEZEL_R,
                  cg_rgb(12, 14, 18));
    cg_fill_rect(&c, CLASSIC_LCD_X - 1, CLASSIC_LCD_Y - 1,
                 CLASSIC_LCD_W + 2, CLASSIC_LCD_H + 2, cg_rgb(6, 7, 10));

    /* Anti-aliased SDF Click Wheel */
    int cx = lay->wheel_cx, cy = lay->wheel_cy;
    float r_out = (float)lay->wheel_r_out;
    float r_in  = (float)lay->wheel_r_in;
    float r_btn = (float)lay->center_r;
    uint32_t ring_col   = dark ? cg_rgb(38, 41, 47)   : cg_rgb(247, 248, 250);
    uint32_t rim_shadow = dark ? cg_rgb(14, 16, 20)   : cg_rgb(154, 160, 170);
    uint32_t btn_top    = dark ? cg_rgb(32, 35, 41)   : cg_rgb(230, 233, 238);
    uint32_t btn_bot    = dark ? cg_rgb(52, 57, 65)   : cg_rgb(186, 191, 200);
    uint32_t icon_col   = dark ? cg_rgb(212, 218, 226) : cg_rgb(112, 118, 128);

    int y0 = cy - lay->wheel_r_out - 4;
    int y1 = cy + lay->wheel_r_out + 4;
    int x0 = cx - lay->wheel_r_out - 4;
    int x1 = cx + lay->wheel_r_out + 4;
    for (int py = y0; py <= y1; py++) {
        if (py < 0 || py >= lay->panel_h) continue;
        float dy = (float)(py - cy);
        for (int px = x0; px <= x1; px++) {
            if (px < 0 || px >= lay->panel_w) continue;
            float dx = (float)(px - cx);
            float d = sqrtf(dx * dx + dy * dy);
            if (d > r_out + 3.0f) continue;

            if (d >= r_out - 0.5f && d <= r_out + 2.5f) {
                float a = 1.0f - fabsf(d - (r_out + 0.5f)) / 2.0f;
                if (a > 0.0f)
                    put_px_a(&c, px, py, rim_shadow, (uint32_t)(a * 160.0f));
            }
            if (d <= r_out + 0.5f && d >= r_in - 0.5f) {
                float cov = 1.0f;
                if (d > r_out - 0.5f) cov = r_out + 0.5f - d;
                else if (d < r_in + 0.5f) cov = d - (r_in - 0.5f);
                if (cov > 0.0f) {
                    /* Gentle vertical shading across the wheel ring */
                    int shad = (int)((dy / r_out) * 8.0f);
                    uint32_t col = ring_col;
                    if (!dark) {
                        int v = 247 - shad;
                        if (v > 255) v = 255;
                        col = cg_rgb((uint8_t)v, (uint8_t)v, (uint8_t)(v + 2 > 255 ? 255 : v + 2));
                    }
                    put_px_a(&c, px, py, col, (uint32_t)(cov * 255.0f));
                }
            }
            if (d <= r_in + 1.0f && d >= r_btn - 1.0f) {
                float mid = 0.5f * (r_in + r_btn);
                float hw = 0.5f * (r_in - r_btn) + 0.8f;
                float a = 1.0f - fabsf(d - mid) / hw;
                if (a > 0.0f)
                    put_px_a(&c, px, py, rim_shadow, (uint32_t)(a * 170.0f));
            }
            if (d <= r_btn + 0.5f) {
                float cov = d > r_btn - 0.5f ? (r_btn + 0.5f - d) : 1.0f;
                uint32_t bcol = lerp_col(btn_top, btn_bot,
                                         (int)(dy + r_btn), (int)(2.0f * r_btn));
                put_px_a(&c, px, py, bcol, (uint32_t)(cov * 255.0f));
            }
        }
    }

    int mid_r = (lay->wheel_r_out + lay->wheel_r_in) / 2;
    draw_skip_glyph(&c, cx - mid_r, cy, -1, icon_col);
    draw_skip_glyph(&c, cx + mid_r, cy, +1, icon_col);
    cg_icon_play(&c, cx - 14, cy + mid_r - 7, 14, icon_col);
    cg_icon_pause(&c, cx + 4, cy + mid_r - 7, 14, icon_col);
}

void cg_draw_wheel_feedback(ClassicCanvas *c, const ClassicLayout *lay,
                            ClassicTheme theme, ClassicWheelZone pressed,
                            float glow_angle, float glow_alpha) {
    int cx = lay->wheel_cx, cy = lay->wheel_cy;
    int mid_r = (lay->wheel_r_out + lay->wheel_r_in) / 2;

    if (pressed == WHEEL_CENTER) {
        float r = (float)(lay->center_r - 2);
        uint32_t tint = theme == CLASSIC_THEME_BLACK
                            ? cg_rgba(255, 255, 255, 28)
                            : cg_rgba(0, 0, 0, 32);
        for (int dy = -(int)r; dy <= (int)r; dy++) {
            for (int dx = -(int)r; dx <= (int)r; dx++) {
                if ((float)(dx * dx + dy * dy) <= r * r)
                    put_px_a(c, cx + dx, cy + dy, tint, (tint >> 24) & 0xFFu);
            }
        }
    } else if (pressed >= WHEEL_MENU && pressed <= WHEEL_NEXT) {
        int bx = cx, by = cy;
        if (pressed == WHEEL_MENU) by -= mid_r;
        else if (pressed == WHEEL_PLAY) by += mid_r;
        else if (pressed == WHEEL_PREV) bx -= mid_r;
        else if (pressed == WHEEL_NEXT) bx += mid_r;
        cg_round_rect(c, bx - 30, by - 20, 60, 40, 18, cg_rgba(48, 134, 232, 46));
    }

    if (glow_alpha > 0.02f) {
        int gx = cx + (int)(cosf(glow_angle) * (float)(lay->wheel_r_out - 10));
        int gy = cy + (int)(sinf(glow_angle) * (float)(lay->wheel_r_out - 10));
        uint8_t a = (uint8_t)(glow_alpha * 165.0f);
        cg_round_rect(c, gx - 8, gy - 8, 16, 16, 8, cg_rgba(64, 152, 248, a));
    }
}
