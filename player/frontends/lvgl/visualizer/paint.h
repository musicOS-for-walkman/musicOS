/* visualizer/paint.h - smooth-edged shapes on a picture.
 *
 * For things that are drawn once and then shown many times: every shape looks
 * at each pixel of its box, which is exact and slow.  Coordinates are in the
 * units of the drawing; `scale` and the origin say where they land.
 */
#ifndef PLAYER_VISUALIZER_PAINT_H
#define PLAYER_VISUALIZER_PAINT_H

#include "frontends/lvgl/visualizer/scene.h"

typedef struct {
    VisImage *img;
    float scale, x, y;      /* (x, y) is the corner of the picture */
    float clip[4];          /* x0, y0, x1, y1; all 0: everything */
} Paint;

/* One colour, or three along a slanted line through the box of the shape. */
typedef struct {
    uint32_t rgb, mid, end;
    float stop;             /* where `mid` is; 0: one colour */
    float dx, dy;
    float opa;
} Ink;

#define INK(c)      ((Ink){ .rgb = (c), .opa = 1.0f })
#define INK_A(c, a) ((Ink){ .rgb = (c), .opa = (a) })

/* `line` > 0 draws only the outline, that wide. */
void paint_rect(const Paint *p, float x, float y, float w, float h, float r,
                float line, Ink ink);
void paint_circle(const Paint *p, float cx, float cy, float r, float line, Ink ink);
void paint_line(const Paint *p, float x0, float y0, float x1, float y1, float w,
                int round, Ink ink);
/* Corners in order, clockwise, without a dent. */
void paint_shape(const Paint *p, const float (*pt)[2], int n, float line, Ink ink);
/* The perforated steel of the cassette, inside a rounded box. */
void paint_mesh(const Paint *p, float x, float y, float w, float h, float r);

#endif /* PLAYER_VISUALIZER_PAINT_H */
