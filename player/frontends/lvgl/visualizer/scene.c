/* visualizer/scene.c - see scene.h.  The software side draws into the canvas. */
#include "frontends/lvgl/visualizer/scene.h"
#include "frontends/lvgl/ui/ui_scale.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

int vis_image_init(VisImage *img, int w, int h) {
    memset(img, 0, sizeof *img);
    if (w <= 0 || h <= 0) return -1;
    img->data = calloc((size_t)w * (size_t)h, 4);
    if (!img->data) return -1;
    img->w = w;
    img->h = h;
    img->stride = w * 4;
    img->version = 1;
    return 0;
}

void vis_image_free(VisImage *img) {
    vis_gpu_image_free(img);
    free(img->data);
    memset(img, 0, sizeof *img);
}

/* `a` is 0..256. */
static inline void blend(uint32_t *d, uint32_t rgb, uint32_t a) {
    uint32_t v = *d, k = 256 - a;
    uint32_t rb = ((v & 0xff00ff) * k + (rgb & 0xff00ff) * a) >> 8;
    uint32_t g = ((v & 0x00ff00) * k + (rgb & 0x00ff00) * a) >> 8;
    *d = 0xff000000u | (rb & 0xff00ff) | (g & 0x00ff00);
}

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* How much of pixel `i` lies between `lo` and `hi`. */
static float cover(int i, float lo, float hi) {
    float a = lo > (float)i ? lo : (float)i;
    float b = hi < (float)(i + 1) ? hi : (float)(i + 1);
    return b > a ? b - a : 0;
}

static void canvas_slice(VisCanvas *c, const VisSlice *q) {
    const float k = (float)ui_scale();
    const float x0 = q->x0 * k, x1 = q->x1 * k;
    if (x1 <= x0) return;
    int from = (int)floorf(x0), to = (int)ceilf(x1);
    if (from < 0) from = 0;
    if (to > c->pw) to = c->pw;
    for (int x = from; x < to; x++) {
        float u = clamp01(((float)x + 0.5f - x0) / (x1 - x0));
        float top = (q->top0 + (q->top1 - q->top0) * u) * k;
        float bottom = (q->bottom0 + (q->bottom1 - q->bottom0) * u) * k;
        if (bottom <= top) continue;
        float cx = cover(x, x0, x1);
        int y = (int)floorf(top), end = (int)ceilf(bottom);
        if (y < 0) y = 0;
        if (end > c->ph) end = c->ph;
        for (; y < end; y++) {
            float t = clamp01(((float)y + 0.5f - top) / (bottom - top));
            float a = (q->a_top + (q->a_bottom - q->a_top) * t) * cx *
                      cover(y, top, bottom);
            uint32_t *row = (uint32_t *)(c->data + (size_t)y * (size_t)c->stride);
            blend(&row[x], q->rgb, (uint32_t)(a * 256.0f + 0.5f));
        }
    }
}

static uint32_t texel(const VisImage *m, int x, int y) {
    if (x < 0 || y < 0 || x >= m->w || y >= m->h) return 0;
    return ((const uint32_t *)(m->data + (size_t)y * (size_t)m->stride))[x];
}

static void canvas_image(VisCanvas *c, const VisImage *m, const VisPlace *p,
                         float opa) {
    const float k = (float)ui_scale();
    const float a = p->a * k, b = p->b * k, cc = p->c * k, d = p->d * k;
    const float e = p->e * k, f = p->f * k, det = a * d - b * cc;
    if (fabsf(det) < 1e-6f) return;
    float lx = e, hx = e, ly = f, hy = f;
    const float px[3] = { a, cc, a + cc }, py[3] = { b, d, b + d };
    for (int i = 0; i < 3; i++) {
        lx = fminf(lx, e + px[i]); hx = fmaxf(hx, e + px[i]);
        ly = fminf(ly, f + py[i]); hy = fmaxf(hy, f + py[i]);
    }
    int x0 = (int)fmaxf(0, floorf(lx)), x1 = (int)fminf((float)c->pw, ceilf(hx));
    int y0 = (int)fmaxf(0, floorf(ly)), y1 = (int)fminf((float)c->ph, ceilf(hy));
    const float ux = d / det * (float)m->w, uy = -cc / det * (float)m->w;
    const float vx = -b / det * (float)m->h, vy = a / det * (float)m->h;
    for (int y = y0; y < y1; y++) {
        uint32_t *row = (uint32_t *)(c->data + (size_t)y * (size_t)c->stride);
        float dy = (float)y + 0.5f - f, dx = (float)x0 + 0.5f - e;
        float u = ux * dx + uy * dy - 0.5f, v = vx * dx + vy * dy - 0.5f;
        for (int x = x0; x < x1; x++, u += ux, v += vx) {
            if (u < -1 || v < -1 || u >= (float)m->w || v >= (float)m->h) continue;
            int iu = (int)floorf(u), iv = (int)floorf(v);
            float fu = u - (float)iu, fv = v - (float)iv;
            const float w[4] = { (1 - fu) * (1 - fv), fu * (1 - fv),
                                 (1 - fu) * fv, fu * fv };
            float sa = 0, sr = 0, sg = 0, sb = 0;
            for (int i = 0; i < 4; i++) {
                if (w[i] < 0.002f) continue;
                uint32_t t = texel(m, iu + (i & 1), iv + (i >> 1));
                float ta = (float)(t >> 24) * w[i];
                sa += ta;
                sr += ta * (float)((t >> 16) & 255);
                sg += ta * (float)((t >> 8) & 255);
                sb += ta * (float)(t & 255);
            }
            if (sa < 0.5f) continue;
            uint32_t rgb = (uint32_t)(sr / sa + 0.5f) << 16 |
                           (uint32_t)(sg / sa + 0.5f) << 8 |
                           (uint32_t)(sb / sa + 0.5f);
            blend(&row[x], rgb, (uint32_t)(sa * opa * (256.0f / 255.0f) + 0.5f));
        }
    }
}

void vis_scene_clear(VisScene *s, uint32_t rgb) {
    if (s->gpu) vis_gpu_clear(rgb);
    else vis_canvas_clear(s->canvas, rgb);
}

void vis_scene_slice(VisScene *s, const VisSlice *q) {
    if (s->gpu) vis_gpu_slice(q);
    else canvas_slice(s->canvas, q);
}

void vis_scene_rect(VisScene *s, float x, float y, float w, float h,
                    uint32_t rgb, float a_top, float a_bottom) {
    vis_scene_slice(s, &(VisSlice){ x, x + w, y, y + h, y, y + h, rgb, a_top,
                                    a_bottom });
}

void vis_scene_image(VisScene *s, VisImage *img, const VisPlace *p, float opa) {
    if (!img->data || opa <= 0.003f) return;
    if (s->gpu) vis_gpu_image(img, p, opa);
    else canvas_image(s->canvas, img, p, opa);
}
