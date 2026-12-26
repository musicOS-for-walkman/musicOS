// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_gfx.h - 2D BGRA software canvas & procedural metallic casing/wheel. */
#ifndef MUSICOS_CLASSIC_GFX_H
#define MUSICOS_CLASSIC_GFX_H

#include <stdbool.h>
#include <stdint.h>

#include "classic_app.h"

/* Little-endian BGRA (matches ARGB8888 in memory for present_upload_rect_bgra). */
static inline uint32_t cg_rgb(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline uint32_t cg_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) |
           ((uint32_t)g << 8) | (uint32_t)b;
}

typedef struct ClassicCanvas {
    uint32_t *px;
    int       w;
    int       h;
    int       clip_x0;
    int       clip_y0;
    int       clip_x1;
    int       clip_y1;
} ClassicCanvas;

void cg_init(ClassicCanvas *c, uint32_t *px, int w, int h);
void cg_set_clip(ClassicCanvas *c, int x, int y, int w, int h);
void cg_reset_clip(ClassicCanvas *c);

void cg_fill_rect(ClassicCanvas *c, int x, int y, int w, int h, uint32_t col);
void cg_blend_rect(ClassicCanvas *c, int x, int y, int w, int h, uint32_t col);
void cg_vgrad_rect(ClassicCanvas *c, int x, int y, int w, int h,
                   uint32_t top, uint32_t bot);
void cg_gloss_bar(ClassicCanvas *c, int x, int y, int w, int h,
                  uint32_t t0, uint32_t t1, uint32_t b0, uint32_t b1);
void cg_round_rect(ClassicCanvas *c, int x, int y, int w, int h,
                   int r, uint32_t col);
void cg_round_vgrad(ClassicCanvas *c, int x, int y, int w, int h,
                    int r, uint32_t top, uint32_t bot);
void cg_hline(ClassicCanvas *c, int x, int y, int w, uint32_t col);
void cg_vline(ClassicCanvas *c, int x, int y, int h, uint32_t col);
void cg_rect_outline(ClassicCanvas *c, int x, int y, int w, int h, uint32_t col);

/* Bilinear/box blit of a square/rect BGRA source buffer into (dx,dy,dw,dh). */
void cg_blit_scaled(ClassicCanvas *c, const uint32_t *src, int sw, int sh,
                    int dx, int dy, int dw, int dh);
/* Vertically flipped, alpha-faded floor reflection below an album cover. */
void cg_blit_reflection(ClassicCanvas *c, const uint32_t *src, int sw, int sh,
                        int dx, int dy, int dw, int refl_h, uint8_t max_alpha);

/* Crisp procedural vector icons (play, pause, chevron, battery, diamond). */
void cg_icon_play(ClassicCanvas *c, int x, int y, int sz, uint32_t col);
void cg_icon_pause(ClassicCanvas *c, int x, int y, int sz, uint32_t col);
void cg_icon_chevron(ClassicCanvas *c, int x, int y, int sz, uint32_t col);
void cg_icon_battery(ClassicCanvas *c, int x, int y, int pct, bool charging);
void cg_icon_diamond(ClassicCanvas *c, int cx, int cy, int r, uint32_t col);
/* Anti-aliased procedural vinyl disc album sleeve placeholder. */
void cg_draw_cover_placeholder(ClassicCanvas *c, int x, int y, int sz,
                               bool dark_bg);

/* Pre-bake the metallic casing, recessed bezel and Click Wheel into `bg`. */
void cg_bake_shell(uint32_t *bg, const ClassicLayout *lay, ClassicTheme theme);
/* Overlay live Click Wheel button press & spin-glow onto `fb`. */
void cg_draw_wheel_feedback(ClassicCanvas *c, const ClassicLayout *lay,
                            ClassicTheme theme, ClassicWheelZone pressed,
                            float glow_angle, float glow_alpha);

#endif /* MUSICOS_CLASSIC_GFX_H */
