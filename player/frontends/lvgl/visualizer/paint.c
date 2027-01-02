/* visualizer/paint.c - see paint.h. */
#include "frontends/lvgl/visualizer/paint.h"

#include <math.h>

typedef struct {
    enum { RECT, LINE, SHAPE } kind;
    float cx, cy, hx, hy, r;            /* RECT and circles */
    float ux, uy;                       /* LINE: direction; hx, hy half sizes */
    const float (*pt)[2];
    int n;
    float line;
} Form;

/* Distance to the edge, below 0 inside. */
static float distance(const Form *f, float x, float y) {
    float d;
    if (f->kind == SHAPE) {
        d = -1e9f;
        for (int i = 0; i < f->n; i++) {
            const float *a = f->pt[i], *b = f->pt[(i + 1) % f->n];
            float ex = b[0] - a[0], ey = b[1] - a[1];
            float e = ((x - a[0]) * ey - (y - a[1]) * ex) / sqrtf(ex * ex + ey * ey);
            if (e > d) d = e;
        }
    } else {
        float px = x - f->cx, py = y - f->cy;
        if (f->kind == LINE) {
            float t = px * f->ux + py * f->uy;
            py = py * f->ux - px * f->uy;
            px = t;
        }
        float qx = fabsf(px) - f->hx + f->r, qy = fabsf(py) - f->hy + f->r;
        float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
        float in = qx > qy ? qx : qy;
        d = sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - f->r;
    }
    return f->line > 0 ? fabsf(d) - f->line * 0.5f : d;
}

static uint32_t mix(uint32_t a, uint32_t b, float t) {
    return vis_color_lerp(a, b, t);
}

static void over(uint32_t *d, uint32_t rgb, float a) {
    if (a <= 0) return;
    float da = (float)(*d >> 24) / 255.0f, ra = a + da * (1 - a);
    uint32_t c = mix(*d & 0xffffff, rgb, a / ra);
    *d = (uint32_t)(ra * 255.0f + 0.5f) << 24 | c;
}

static uint32_t ink_at(const Ink *ink, float u, float v) {
    if (ink->stop <= 0) return ink->rgb;
    float t = (u * ink->dx + v * ink->dy) /
              (ink->dx * ink->dx + ink->dy * ink->dy);
    return t < ink->stop ? mix(ink->rgb, ink->mid, t / ink->stop)
                         : mix(ink->mid, ink->end, (t - ink->stop) / (1 - ink->stop));
}

/* The pixels of a box in drawing units, inside the picture and the clip. */
static int box(const Paint *p, float x0, float y0, float x1, float y1, int out[4]) {
    if (p->clip[2] > p->clip[0]) {
        x0 = fmaxf(x0, p->clip[0]); y0 = fmaxf(y0, p->clip[1]);
        x1 = fminf(x1, p->clip[2]); y1 = fminf(y1, p->clip[3]);
    }
    out[0] = (int)fmaxf(0, floorf((x0 - p->x) * p->scale));
    out[1] = (int)fmaxf(0, floorf((y0 - p->y) * p->scale));
    out[2] = (int)fminf((float)p->img->w, ceilf((x1 - p->x) * p->scale));
    out[3] = (int)fminf((float)p->img->h, ceilf((y1 - p->y) * p->scale));
    return out[2] > out[0] && out[3] > out[1];
}

static uint32_t *row_of(const Paint *p, int y) {
    return (uint32_t *)(p->img->data + (size_t)y * (size_t)p->img->stride);
}

static void paint(const Paint *p, const Form *f, const float b[4], Ink ink) {
    const float pad = f->line * 0.5f + 1.0f / p->scale;
    int px[4];
    if (!box(p, b[0] - pad, b[1] - pad, b[2] + pad, b[3] + pad, px)) return;
    const float inv = 1.0f / p->scale;
    for (int y = px[1]; y < px[3]; y++) {
        uint32_t *row = row_of(p, y);
        float uy = p->y + ((float)y + 0.5f) * inv;
        for (int x = px[0]; x < px[2]; x++) {
            float ux = p->x + ((float)x + 0.5f) * inv;
            float a = 0.5f - distance(f, ux, uy) * p->scale;
            if (a <= 0) continue;
            if (a > 1) a = 1;
            over(&row[x], ink_at(&ink, (ux - b[0]) / (b[2] - b[0]),
                                 (uy - b[1]) / (b[3] - b[1])), a * ink.opa);
        }
    }
}

void paint_rect(const Paint *p, float x, float y, float w, float h, float r,
                float line, Ink ink) {
    Form f = { .kind = RECT, .cx = x + w / 2, .cy = y + h / 2, .hx = w / 2,
               .hy = h / 2, .r = r, .line = line };
    paint(p, &f, (float[4]){ x, y, x + w, y + h }, ink);
}

void paint_circle(const Paint *p, float cx, float cy, float r, float line, Ink ink) {
    paint_rect(p, cx - r, cy - r, 2 * r, 2 * r, r, line, ink);
}

void paint_line(const Paint *p, float x0, float y0, float x1, float y1, float w,
                int round, Ink ink) {
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
    if (len <= 0) return;
    Form f = { .kind = LINE, .cx = (x0 + x1) / 2, .cy = (y0 + y1) / 2,
               .hx = len / 2 + (round ? w / 2 : 0), .hy = w / 2,
               .r = round ? w / 2 : 0, .ux = dx / len, .uy = dy / len };
    float m = w / 2;
    paint(p, &f, (float[4]){ fminf(x0, x1) - m, fminf(y0, y1) - m,
                             fmaxf(x0, x1) + m, fmaxf(y0, y1) + m }, ink);
}

void paint_shape(const Paint *p, const float (*pt)[2], int n, float line, Ink ink) {
    float b[4] = { pt[0][0], pt[0][1], pt[0][0], pt[0][1] };
    for (int i = 1; i < n; i++) {
        b[0] = fminf(b[0], pt[i][0]); b[1] = fminf(b[1], pt[i][1]);
        b[2] = fmaxf(b[2], pt[i][0]); b[3] = fmaxf(b[3], pt[i][1]);
    }
    Form f = { .kind = SHAPE, .pt = pt, .n = n, .line = line };
    paint(p, &f, b, ink);
}

/* Holes of 6.5 x 5.5 in cells of 11 x 10, with a bright rim. */
void paint_mesh(const Paint *p, float x, float y, float w, float h, float r) {
    const Form all = { .kind = RECT, .cx = x + w / 2, .cy = y + h / 2,
                       .hx = w / 2, .hy = h / 2, .r = r };
    const Form hole = { .kind = RECT, .cx = 5.25f, .cy = 4.75f, .hx = 3.25f,
                        .hy = 2.75f, .r = 1.5f };
    int px[4];
    if (!box(p, x, y, x + w, y + h, px)) return;
    const float inv = 1.0f / p->scale;
    for (int j = px[1]; j < px[3]; j++) {
        uint32_t *row = row_of(p, j);
        float uy = p->y + ((float)j + 0.5f) * inv, my = fmodf(uy, 10.0f);
        int edge = uy < y + r + 1 || uy > y + h - r - 1;
        for (int i = px[0]; i < px[2]; i++) {
            float ux = p->x + ((float)i + 0.5f) * inv;
            float d = distance(&hole, fmodf(ux, 11.0f), my);
            float a = 0.5f - d * p->scale;
            float rim = 0.5f - (fabsf(d) - 0.5f) * p->scale;
            if (a <= 0 && rim <= 0) continue;
            float in = 1;
            if (edge || ux < x + 2 || ux > x + w - 2)
                in = fminf(1, fmaxf(0, 0.5f - distance(&all, ux, uy) * p->scale));
            over(&row[i], 0x0d0c0b, fminf(a, 1) * in);
            over(&row[i], 0x45413c, fminf(rim, 1) * in);
        }
    }
}
