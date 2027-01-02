/* visualizer/scene.h - the two things every visualizer is drawn with.
 *
 * A view draws slices (a column with a straight top and bottom edge and one
 * colour that may fade from top to bottom) and images (a picture placed
 * anywhere, turned or resized).  It does not know whether the GPU or the
 * software canvas takes them, so each view exists once.
 *
 * Every coordinate is in design units of the upright panel.
 */
#ifndef PLAYER_VISUALIZER_SCENE_H
#define PLAYER_VISUALIZER_SCENE_H

#include "frontends/lvgl/visualizer/canvas.h"

#include <stdint.h>

typedef struct {
    float x0, x1;           /* left and right edge                          */
    float top0, bottom0;    /* at x0                                        */
    float top1, bottom1;    /* at x1                                        */
    uint32_t rgb;
    float a_top, a_bottom;  /* opacity along the two edges, 0..1            */
} VisSlice;

/* A picture with straight alpha, in physical pixels. */
typedef struct {
    uint8_t *data;
    int stride, w, h;
    unsigned version;       /* bump it after painting */
    unsigned tex, seen;     /* the GPU side's copy */
    int tex_w, tex_h;
} VisImage;

int  vis_image_init(VisImage *img, int w, int h);   /* cleared; 0 when ready */
void vis_image_free(VisImage *img);

/* (u, v) in the picture, 0..1, lands on (a*u + c*v + e, b*u + d*v + f). */
typedef struct { float a, b, c, d, e, f; } VisPlace;

typedef struct {
    int gpu;
    VisCanvas *canvas;      /* software only */
} VisScene;

void vis_scene_clear(VisScene *s, uint32_t rgb);
void vis_scene_slice(VisScene *s, const VisSlice *q);
void vis_scene_rect(VisScene *s, float x, float y, float w, float h,
                    uint32_t rgb, float a_top, float a_bottom);
void vis_scene_image(VisScene *s, VisImage *img, const VisPlace *p, float opa);

/* ---- gpu_draw.c (gpu_draw_stub.c without a GPU) ---- */
int  vis_gpu_open(void);            /* 0 when the surface can be drawn on */
void vis_gpu_close(void);
int  vis_gpu_context_lost(void);
int  vis_gpu_frame(double now_ms, void (*draw)(VisScene *s, void *ctx), void *ctx);
void vis_gpu_clear(uint32_t rgb);
void vis_gpu_slice(const VisSlice *q);
void vis_gpu_image(VisImage *img, const VisPlace *p, float opa);
void vis_gpu_image_free(VisImage *img);

#endif /* PLAYER_VISUALIZER_SCENE_H */
