/* visualizer/cassette.c - see cassette.h.
 *
 * The colours are those of the thing itself, so they stay the same in the
 * light theme.  Only the band and the arrow take the accent.
 */
#include "frontends/lvgl/visualizer/cassette.h"
#include "frontends/lvgl/visualizer/paint.h"
#include "frontends/lvgl/ui/ui_theme.h"

#include <math.h>
#include <string.h>

#define PACK_MIN 80.0f
#define PACK_MAX 166.0f
#define WHEEL_R  42.0f

/* The opening between the wheels. */
#define WIN_X 281
#define WIN_Y 169
#define WIN_W 191
#define WIN_H 92

#define IVORY 0xcfc5a9
#define CREAM 0xece5d0
#define SHELL 0x1c1a18
#define EDGE  0x5d5850

static void screw(const Paint *p, float x, float y, float r) {
    paint_circle(p, x, y, r, 0, INK(0x0b0b0b));
    paint_circle(p, x, y, r, 1.5f, INK(0x4a4744));
    paint_line(p, x - 6, y - 6, x + 6, y + 6, 3, 1, INK(0x34322f));
    paint_line(p, x + 6, y - 6, x - 6, y + 6, 3, 1, INK(0x34322f));
}

static void hole(const Paint *p, float x, float y) {
    paint_circle(p, x, y, 18, 0, INK(0x141312));
    paint_circle(p, x, y, 18, 1.5f, INK(0x5a5650));
    paint_circle(p, x, y, 11, 0, INK(0x000000));
}

static void roller(const Paint *p, float x, float y) {
    paint_circle(p, x, y, 29, 0, INK(0xb5a888));
    paint_circle(p, x, y, 20, 5, INK(0x8d8268));
    paint_circle(p, x, y, 11, 0, INK(0xd8ccab));
    paint_circle(p, x, y, 5, 0, INK(0x0b0b0b));
}

static void ring(const Paint *p, float x, float y) {
    paint_circle(p, x, y, 51, 0, INK(0x8b8168));
    paint_circle(p, x, y, 48, 0, INK(IVORY));
    paint_circle(p, x, y, 44, 0, INK(CREAM));
    paint_circle(p, x, y, 38, 0, INK(0x1b1613));
}

static void paint_label(const Paint *p) {
    const uint32_t accent = C_ACCENT_RGB;
    const float x = CASSETTE_LABEL_X, w = CASSETTE_LABEL_W;
    paint_rect(p, 37, 35, 678, 304, 10, 0, INK(0x151312));
    paint_rect(p, 37, 35, 678, 304, 10, 1.5f, INK(0x4a4641));
    paint_rect(p, x, 41, w, 292, 7, 0, (Ink){ 0xeceef0, 0xfafbfc, 0xe6e8eb,
                                              0.5f, 1.0f, 0.3f, 1.0f });
    paint_line(p, x, 74, x + w, 74, 1.2f, 0, INK(0x9aa0a8));
    paint_line(p, x, 110, x + w, 110, 1.2f, 0, INK(0x9aa0a8));
    paint_rect(p, x, 147, w, 139, 0, 0, INK(accent));
    /* The arrow between the format and the time. */
    paint_rect(p, 350, 302, 27, 16, 0, 0, INK(accent));
    paint_shape(p, (const float[][2]){ { 376, 291 }, { 400, 310 }, { 376, 329 } },
                3, 0, INK(accent));
}

static void paint_window_frame(const Paint *p) {
    paint_rect(p, 109, 154, 536, 124, 8, 0, INK(0x151211));
    paint_rect(p, 115, 160, 524, 112, 5, 0, INK(0x2b2624));
    paint_rect(p, 115, 160, 524, 112, 5, 1, INK(0x4a443f));
    ring(p, CASSETTE_LX, CASSETTE_CY);
    ring(p, CASSETTE_RX, CASSETTE_CY);
}

static void paint_foot(const Paint *p) {
    static const float foot[][2] = {
        { 117, 474 }, { 134, 362 }, { 136.5f, 356.5f }, { 144, 354 },
        { 608, 354 }, { 615.5f, 356.5f }, { 618, 362 }, { 635, 474 },
    };
    paint_shape(p, foot, 8, 0, INK_A(0x1a1816, 0.55f));
    paint_shape(p, foot, 8, 2, INK(EDGE));
    paint_line(p, 143, 363, 609, 363, 1.5f, 0, INK_A(0x6f665a, 0.6f));
    paint_line(p, 269, 438, 269, 423, 2, 0, INK_A(0x857a69, 0.7f));
    paint_line(p, 269, 424, 480, 424, 2, 0, INK_A(0x857a69, 0.7f));
    paint_line(p, 480, 438, 480, 423, 2, 0, INK_A(0x857a69, 0.7f));
    screw(p, 375, 395, 17);
    hole(p, 197, 449);
    hole(p, 269, 437);
    hole(p, 480, 437);
    hole(p, 556, 449);
    roller(p, 76, 430);
    roller(p, 676, 430);
}

static void paint_shell(const Paint *p) {
    for (int i = 0; i < 2; i++) {       /* the lugs at both sides */
        float x = i ? 744.0f : 1.0f;
        paint_rect(p, x, 309, 7, 125, 0, 0, INK(SHELL));
        paint_rect(p, x, 309, 7, 125, 0, 1.5f, INK(0x4a4641));
    }
    paint_rect(p, 6, 1, 740, 474, 16, 0, (Ink){ 0x35312d, SHELL, 0x121110,
                                                0.45f, 1, 1, 1 });
    paint_mesh(p, 16, 11, 720, 454, 8);
    paint_rect(p, 6, 1, 740, 474, 16, 1.5f, INK(EDGE));
    paint_label(p);
    paint_window_frame(p);
    paint_foot(p);
    screw(p, 27, 23, 15);
    screw(p, 725, 23, 15);
    screw(p, 27, 453, 15);
    screw(p, 725, 453, 15);
}

static void reel(const Paint *p, float x, float r) {
    paint_circle(p, x, CASSETTE_CY, r, 0, INK(0x24160f));
    paint_circle(p, x, CASSETTE_CY, r, 2, INK(0x8a5f43));
    paint_circle(p, x, CASSETTE_CY, fmaxf(PACK_MIN, r - 9), 2, INK(0x3d271b));
    paint_circle(p, x, CASSETTE_CY, fmaxf(PACK_MIN, r - 20), 1.5f, INK(0x3d271b));
}

static void paint_window(Cassette *c) {
    static const struct { float x, half; } mark[] = {
        { 299, 9 }, { 318, 5 }, { 337, 10 }, { 357, 5 }, { 376.5f, 21 },
        { 396, 5 }, { 416, 10 }, { 435, 5 }, { 454, 9 },
    };
    const Paint p = { &c->window, c->scale, WIN_X - 1, WIN_Y - 1, { 0 } };
    memset(c->window.data, 0, (size_t)c->window.stride * (size_t)c->window.h);
    Paint in = p;
    in.clip[0] = WIN_X; in.clip[1] = WIN_Y;
    in.clip[2] = WIN_X + WIN_W; in.clip[3] = WIN_Y + WIN_H;
    paint_rect(&p, WIN_X, WIN_Y, WIN_W, WIN_H, 1, 0, INK(0x3b3632));
    paint_mesh(&in, WIN_X, WIN_Y, WIN_W, WIN_H, 0);
    reel(&in, CASSETTE_LX, c->packs[0]);
    reel(&in, CASSETTE_RX, c->packs[1]);
    paint_circle(&in, CASSETTE_LX, CASSETTE_CY, 76, 0, INK(IVORY));
    paint_circle(&in, CASSETTE_RX, CASSETTE_CY, 76, 0, INK(IVORY));
    paint_rect(&p, WIN_X, WIN_Y, WIN_W, WIN_H, 1, 1.5f, INK(0x7c746a));
    paint_line(&p, 299, CASSETTE_CY, 454, CASSETTE_CY, 2, 0, INK(0xa79f94));
    for (size_t i = 0; i < sizeof mark / sizeof mark[0]; i++)
        paint_line(&p, mark[i].x, CASSETTE_CY - mark[i].half, mark[i].x,
                   CASSETTE_CY + mark[i].half, 2, 0, INK(0xa79f94));
    c->window.version++;
}

static void paint_wheel(Cassette *c) {
    const Paint p = { &c->wheel, c->scale, -WHEEL_R, -WHEEL_R, { 0 } };
    for (int i = 0; i < 6; i++) {
        float a = (float)(M_PI / 6 + i * M_PI / 3), x = cosf(a), y = sinf(a);
        paint_line(&p, 29 * x, 29 * y, 40 * x, 40 * y, 10, 0, INK(CREAM));
    }
    paint_circle(&p, 0, 0, 27, 0, INK(0x050505));
    paint_circle(&p, 0, 0, 16, 1.5f, INK(0x2c2a28));
    for (int i = 0; i < 3; i++) {
        float a = (float)(M_PI / 2 + i * 2 * M_PI / 3), x = cosf(a), y = sinf(a);
        paint_line(&p, 4 * x, 4 * y, 15 * x, 15 * y, 5.5f, 0, INK(0xdedad2));
    }
    c->wheel.version++;
}

static int px(float units, float scale) { return (int)ceilf(units * scale - 0.01f); }

int cassette_open(Cassette *c, float scale, float top, float bottom) {
    memset(c, 0, sizeof *c);
    c->scale = scale;
    c->top = top;
    if (vis_image_init(&c->shell, px(CASSETTE_W, scale), px(bottom - top, scale)) ||
        vis_image_init(&c->window, px(WIN_W + 2, scale), px(WIN_H + 2, scale)) ||
        vis_image_init(&c->wheel, px(2 * WHEEL_R, scale), px(2 * WHEEL_R, scale))) {
        cassette_close(c);
        return -1;
    }
    paint_shell(&(Paint){ &c->shell, scale, 0, top, { 0 } });
    paint_wheel(c);
    c->shell.version++;
    return 0;
}

void cassette_close(Cassette *c) {
    vis_image_free(&c->shell);
    vis_image_free(&c->window);
    vis_image_free(&c->wheel);
}

/* The tape on a reel is an area, so its radius is a square root. */
float cassette_pack(float share) {
    share = share < 0 ? 0 : share > 1 ? 1 : share;
    return sqrtf(PACK_MIN * PACK_MIN +
                 (PACK_MAX * PACK_MAX - PACK_MIN * PACK_MIN) * share);
}

void cassette_set_tape(Cassette *c, float progress) {
    const float l = cassette_pack(1 - progress), r = cassette_pack(progress);
    if (!c->window.data || (fabsf(l - c->packs[0]) < 0.25f &&
                            fabsf(r - c->packs[1]) < 0.25f)) return;
    c->packs[0] = l;
    c->packs[1] = r;
    paint_window(c);
}

VisPlace cassette_place(const VisPlace *m, float x, float y, float w, float h) {
    return (VisPlace){ m->a * w, m->b * w, m->c * h, m->d * h,
                       m->a * x + m->c * y + m->e, m->b * x + m->d * y + m->f };
}

static VisPlace whole(const Cassette *c, const VisPlace *m, const VisImage *i,
                      float x, float y) {
    return cassette_place(m, x, y, (float)i->w / c->scale, (float)i->h / c->scale);
}

void cassette_draw(Cassette *c, VisScene *s, const VisPlace *m,
                   const float turn[2]) {
    VisPlace at = whole(c, m, &c->shell, 0, c->top);
    vis_scene_image(s, &c->shell, &at, 1);
    at = whole(c, m, &c->window, WIN_X - 1, WIN_Y - 1);
    vis_scene_image(s, &c->window, &at, 1);
    const float size = (float)c->wheel.w / c->scale;
    for (int i = 0; i < 2; i++) {
        const float x = i ? CASSETTE_RX : CASSETTE_LX;
        const float cs = cosf(turn[i]), sn = sinf(turn[i]);
        const VisPlace turned = { m->a * cs + m->c * sn, m->b * cs + m->d * sn,
                                  m->c * cs - m->a * sn, m->d * cs - m->b * sn,
                                  m->a * x + m->c * CASSETTE_CY + m->e,
                                  m->b * x + m->d * CASSETTE_CY + m->f };
        at = cassette_place(&turned, -WHEEL_R, -WHEEL_R, size, size);
        vis_scene_image(s, &c->wheel, &at, 1);
    }
}
