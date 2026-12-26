/* visualizer/canvas.h - tiny software drawing surface for the visualizer.
 *
 * A 480x800 LVGL canvas is one image and one object, so the scope, spectrum
 * and cassette can repaint many primitives without creating hundreds of
 * widgets.  The buffer is ARGB8888 and is written directly; call
 * vis_canvas_flush() once after a frame so LVGL uploads it.
 */
#ifndef PLAYER_VISUALIZER_CANVAS_H
#define PLAYER_VISUALIZER_CANVAS_H

#include "lvgl/lvgl.h"

#include <stdint.h>

typedef struct {
    lv_obj_t *obj;
    lv_draw_buf_t *buf;
    uint8_t *data;
    int w;              /* design units (layout) */
    int h;
    int pw;             /* physical buffer/widget pixels (w*scale) */
    int ph;
    int stride;
} VisCanvas;

int  vis_canvas_init(VisCanvas *c, lv_obj_t *parent, int x, int y, int w, int h);
void vis_canvas_destroy(VisCanvas *c);
void vis_canvas_clear(VisCanvas *c, uint32_t rgb);
void vis_canvas_flush(VisCanvas *c);

void vis_canvas_px(VisCanvas *c, int x, int y, uint32_t rgb);
void vis_canvas_px_blend(VisCanvas *c, int x, int y, uint32_t rgb, int alpha);
void vis_canvas_hline(VisCanvas *c, int x0, int x1, int y, uint32_t rgb);
void vis_canvas_vline(VisCanvas *c, int x, int y0, int y1, uint32_t rgb);
void vis_canvas_line(VisCanvas *c, int x0, int y0, int x1, int y1, uint32_t rgb);
void vis_canvas_line_w(VisCanvas *c, int x0, int y0, int x1, int y1,
                       uint32_t rgb, int width);
void vis_canvas_fill_rect(VisCanvas *c, int x, int y, int w, int h, uint32_t rgb);
void vis_canvas_fill_rect_blend(VisCanvas *c, int x, int y, int w, int h,
                                uint32_t rgb, int alpha);
void vis_canvas_rect(VisCanvas *c, int x, int y, int w, int h, uint32_t rgb);
void vis_canvas_fill_round_rect(VisCanvas *c, int x, int y, int w, int h,
                                int radius, uint32_t rgb);
void vis_canvas_round_rect(VisCanvas *c, int x, int y, int w, int h,
                           int radius, uint32_t rgb);
void vis_canvas_fill_circle(VisCanvas *c, int cx, int cy, int r, uint32_t rgb);
void vis_canvas_circle(VisCanvas *c, int cx, int cy, int r, uint32_t rgb);
void vis_canvas_ring(VisCanvas *c, int cx, int cy, int r_out, int r_in,
                     uint32_t rgb);
void vis_canvas_fill_vgradient(VisCanvas *c, int x, int y, int w, int h,
                               uint32_t top, uint32_t bottom);
/* Rotate a full ARGB canvas 90 deg clockwise into a swapped-size destination
 * (used by the landscape cassette deck). */
void vis_canvas_rotate_90(const VisCanvas *src, VisCanvas *dst);
/* Same rotation, offset into a taller destination (WM1A's 480x854 panel
 * keeps the 800 px wide cassette scene centred with 27 px bars). */
void vis_canvas_rotate_90_at(const VisCanvas *src, VisCanvas *dst,
                             int dx, int dy);

/* One text layer for all labels of a frame (FreeType through LVGL's draw
 * engine, then the pixels live in the canvas). */
typedef struct {
    VisCanvas *c;
    lv_layer_t layer;
    int active;
    /* lv_draw_label keeps the text pointer until the layer is dispatched;
     * these slots keep every label alive until vis_text_end(). */
    char storage[48][384];
    int used;
} VisText;

void vis_text_begin(VisCanvas *c, VisText *t);
void vis_text_draw(VisText *t, const lv_font_t *font, uint32_t rgb,
                   int x, int y, int max_w, const char *text,
                   lv_text_align_t align);
void vis_text_end(VisText *t);

/* Theme colour (lv_color_t) to the canvas' raw 0xRRGGBB. */
uint32_t vis_rgb(lv_color_t c);
uint32_t vis_color_lerp(uint32_t a, uint32_t b, double t);
/* 0..1 for a -60..0 dB value, clamped. */
double vis_db_frac(double db);

#endif /* PLAYER_VISUALIZER_CANVAS_H */
