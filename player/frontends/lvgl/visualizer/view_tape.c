/* visualizer/view_tape.c - the cassette, for a player held sideways.
 *
 * The tape is where the song is: the left reel empties, the right one fills.
 * Everything else follows from that, so a button on the side of the player has
 * the same effect as one on the screen: pausing stops the wheels, a new place
 * in the song winds the tape, and a new song changes the label.
 */
#include "frontends/lvgl/visualizer/internal.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define LAND_W   UI_SCREEN_H
#define LAND_H   UI_SCREEN_W
#define WIDE     744.0f                     /* the cassette on the screen */
#define SCALE    (WIDE / CASSETTE_W)
#define SMALL    0.6f                       /* with the controls out */
#define CENTER_Y (4.0f + CASSETTE_H * SCALE / 2)
#define JUMP     0.012                      /* of the song: wind, do not hop */

enum { ABOVE, BELOW, TIME, TEXTS };
/* Where the three text pictures sit, in cassette units. */
static const struct { float x, y, w, h; } AREA[TEXTS] = {
    { CASSETTE_LABEL_X, 42, CASSETTE_LABEL_W, 104 },
    { CASSETTE_LABEL_X, 287, CASSETTE_LABEL_W, 46 },
    { 448, 287, 124, 46 },
};
#define DARK  0x1d1b1a
#define GLASS 8          /* steps in the light on the glass */

/* Capital letters for the alphabets that have them. */
static void capitals(char *out, size_t cap, const char *in) {
    size_t n = 0;
    while (*in && n + 3 < cap) {
        uint8_t a = (uint8_t)*in++, b = (uint8_t)*in;
        if (a < 0x80) {
            out[n++] = (char)(a >= 'a' && a <= 'z' ? a - 32 : a);
            continue;
        }
        if ((a & 0xe0) == 0xc0 && b) {
            unsigned c = (unsigned)(a & 31) << 6 | (b & 63);
            if ((c >= 0xe0 && c <= 0xfe && c != 0xf7) || (c >= 0x3b1 && c <= 0x3c9 && c != 0x3c2) ||
                (c >= 0x430 && c <= 0x44f)) c -= 32;
            else if (c >= 0x450 && c <= 0x45f) c -= 80;
            else if (c >= 0x100 && c <= 0x137 && c != 0x131) c &= ~1u;
            out[n++] = (char)(0xc0 | c >> 6);
            out[n++] = (char)(0x80 | (c & 63));
            in++;
            continue;
        }
        out[n++] = (char)a;
        while (((uint8_t)*in & 0xc0) == 0x80 && n + 1 < cap) out[n++] = *in++;
    }
    out[n] = '\0';
}

/* `base` is where the letters stand, `x` the left or right end of the text. */
static void put(VisText *t, int i, const lv_font_t *font, uint32_t rgb, float x,
                float base, float w, const char *text, lv_text_align_t align) {
    const float up = (float)(lv_font_get_line_height(font) - font->base_line) /
                     (float)ui_scale();
    float left = align == LV_TEXT_ALIGN_LEFT ? x
               : align == LV_TEXT_ALIGN_RIGHT ? x - w : x - w / 2;
    vis_text_draw(t, font, rgb, (int)lroundf((left - AREA[i].x) * SCALE),
                  (int)lroundf((base - AREA[i].y) * SCALE - up),
                  (int)(w * SCALE), text, align);
}

static void begin(Visualizer *v, int i, VisText *t) {
    VisCanvas *c = &v->tape.canvas[i];
    memset(c->data, 0, (size_t)c->stride * (size_t)c->ph);
    vis_text_begin(c, t);
}

static void paint_label(Visualizer *v) {
    const UiFonts *f = v->fonts;
    const VisPlayback *p = &v->info;
    static VisText t;
    char line[256], time[24];
    begin(v, ABOVE, &t);
    put(&t, ABOVE, f->text_xs, 0x5b5f66, 60, 66, 630, p->album, LV_TEXT_ALIGN_LEFT);
    capitals(line, sizeof line, p->title[0] ? p->title : TR(STR_VIS_NOT_PLAYING));
    put(&t, ABOVE, f->text_md, DARK, 60, 102, 630, line, LV_TEXT_ALIGN_LEFT);
    capitals(line, sizeof line, p->artist);
    put(&t, ABOVE, f->text_md, DARK, 60, 138, 630, line, LV_TEXT_ALIGN_LEFT);
    vis_text_end(&t);
    begin(v, BELOW, &t);
    put(&t, BELOW, f->text_base, DARK, 112, 308, 230, p->codec, LV_TEXT_ALIGN_LEFT);
    put(&t, BELOW, f->text_xs, DARK, 112, 328, 230, p->format, LV_TEXT_ALIGN_LEFT);
    vis_time_text(time, sizeof time, p->duration, 0);
    put(&t, BELOW, f->text_lg, DARK, 690, 321, 112, time, LV_TEXT_ALIGN_RIGHT);
    vis_text_end(&t);
    v->tape.text[ABOVE].version++;
    v->tape.text[BELOW].version++;
}

static void paint_time(Visualizer *v, int second) {
    static VisText t;
    char time[24];
    vis_time_text(time, sizeof time, second, 0);
    begin(v, TIME, &t);
    /* A light accent would be lost on the white label. */
    put(&t, TIME, v->fonts->text_lg, vis_color_lerp(C_ACCENT_RGB, DARK, 0.4), 568, 321, 116, time,
        LV_TEXT_ALIGN_RIGHT);
    vis_text_end(&t);
    v->tape.text[TIME].version++;
    v->tape.second = second;
}

static void label_key(const Visualizer *v, char *out, size_t cap) {
    snprintf(out, cap, "%s\n%s\n%s\n%d", v->info.title, v->info.artist,
             v->info.album, v->info.duration);
}

static void build(Visualizer *v) {
    VisTapeView *t = &v->tape;
    for (int i = 0; i < TEXTS; i++) {
        VisCanvas *c = &t->canvas[i];
        if (vis_canvas_init(c, v->full, 0, 0, (int)ceilf(AREA[i].w * SCALE),
                            (int)ceilf(AREA[i].h * SCALE)) != 0) continue;
        ui_set_hidden(c->obj, 1);
        t->text[i] = (VisImage){ .data = c->data, .stride = c->stride,
                                 .w = c->pw, .h = c->ph, .version = 1 };
    }
    cassette_open(&t->cassette, SCALE * (float)ui_scale(), 0, CASSETTE_H);
    t->at = t->to = vis_progress(v);
    t->speed = v->info.playing;
    t->ink = 1;
    t->turn[1] = 0.4f;
    if (!t->text[ABOVE].data || !t->text[BELOW].data || !t->text[TIME].data) return;
    label_key(v, t->label, sizeof t->label);
    paint_label(v);
    paint_time(v, (int)(t->at * v->info.duration + 0.01));
    cassette_set_tape(&t->cassette, (float)t->at);
}

static void destroy(Visualizer *v) {
    VisTapeView *t = &v->tape;
    cassette_close(&t->cassette);
    for (int i = 0; i < TEXTS; i++) {
        vis_gpu_image_free(&t->text[i]);
        vis_canvas_destroy(&t->canvas[i]);
    }
}

static void layout(Visualizer *v, float open) { (void)v; (void)open; }

/* Slow start, slow end, like UI_EASE_IN_OUT. */
static double ease(double u) { return u * u * (3.0 - 2.0 * u); }

/* Follow the finger, wind to a new place, or keep up with the song. */
static void move_tape(Visualizer *v, double dt) {
    VisTapeView *t = &v->tape;
    const double to = vis_progress(v);
    if (v->held) {
        t->secs = 0;
        t->at += (to - t->at) * (1.0 - exp(-dt * 2000.0 / UI_T_FAST));
        return;
    }
    if (fabs(to - (t->secs > 0 ? t->to : t->at)) > JUMP) {
        t->from = t->at;
        t->u = 0;
        t->secs = (UI_T_SLOW + (UI_T_WIND - UI_T_SLOW) * sqrt(fabs(to - t->at))) /
                  1000.0;
    }
    t->to = to;
    if (t->secs <= 0) {
        t->at = to;
        return;
    }
    t->u += dt / t->secs;
    if (t->u >= 1) { t->u = 1; t->secs = 0; }
    t->at = t->from + (to - t->from) * ease(t->u);
}

/* The fuller reel turns slower: the tape runs at one speed. */
static void turn_wheels(Visualizer *v, double was, double dt) {
    VisTapeView *t = &v->tape;
    const int winding = t->secs > 0 || v->held;
    const double slow = dt * 1000.0 / UI_T_SLOW;
    if (v->info.playing && !winding) t->speed = fmin(1.0, t->speed + slow);
    else t->speed = fmax(0.0, t->speed - slow);
    const double tape = t->speed * (2.0 - t->speed) * UI_M_TAPE_MM * CASSETTE_MM;
    double rush = winding ? (t->at - was) / dt * 60.0 : 0.0;
    rush = fmax(-UI_M_SPIN, fmin(UI_M_SPIN, rush));
    for (int i = 0; i < 2; i++) {
        double r = cassette_pack((float)(i ? t->at : 1.0 - t->at));
        t->turn[i] = (float)fmod(t->turn[i] - (tape / r + rush) * dt, 2.0 * M_PI);
    }
}

/* A new song: the label fades out, changes and fades in. */
static int change_label(Visualizer *v, double dt) {
    VisTapeView *t = &v->tape;
    char key[sizeof t->label];
    label_key(v, key, sizeof key);
    const int same = !strcmp(key, t->label);
    const double d = dt * 1000.0 / UI_T_FAST;
    if (same && t->ink >= 1) return 0;
    t->ink = same ? fmin(1.0, t->ink + d) : fmax(0.0, t->ink - d);
    if (!same && t->ink <= 0) {
        memcpy(t->label, key, sizeof key);
        paint_label(v);
    }
    return 1;
}

static int step(Visualizer *v, double dt) {
    VisTapeView *t = &v->tape;
    if (!t->cassette.shell.data || !t->text[TIME].data) return 0;
    const double was = t->at;
    move_tape(v, dt);
    turn_wheels(v, was, dt);
    int moving = change_label(v, dt);
    cassette_set_tape(&t->cassette, (float)t->at);
    int second = (int)(t->at * v->info.duration + 0.01);
    if (second != t->second) {
        paint_time(v, second);
        moving = 1;
    }
    return moving || t->speed > 0 || t->secs > 0 || t->at != was;
}

static void draw(Visualizer *v, VisScene *s) {
    VisTapeView *t = &v->tape;
    const float size = 1.0f - (1.0f - SMALL) * (float)v->controls.shrink / 1000.0f;
    const float k = SCALE * size;
    const float x = LAND_W / 2.0f - CASSETTE_W * k / 2;
    const float y = CENTER_Y - CASSETTE_H * k / 2;
    /* Turned by 90 degrees: right is down, down is left. */
    const VisPlace m = { 0, k, -k, 0, LAND_H - y, x };
    cassette_draw(&t->cassette, s, &m, t->turn);
    /* The light on the glass, from its upper edge down. */
    for (int i = 0; i < GLASS; i++) {
        const float h = (float)CASSETTE_GLASS_H / GLASS;
        const float a = 0.1f * (1.0f - ((float)i + 0.5f) / GLASS);
        vis_scene_rect(s, LAND_H - y - (CASSETTE_GLASS_Y + (float)(i + 1) * h) * k,
                       x + CASSETTE_GLASS_X * k, h * k, CASSETTE_GLASS_W * k,
                       0xffffff, a, a);
    }
    for (int i = 0; i < TEXTS; i++) {
        const VisPlace at = cassette_place(&m, AREA[i].x, AREA[i].y,
                                           (float)t->text[i].w / (SCALE * ui_scale()),
                                           (float)t->text[i].h / (SCALE * ui_scale()));
        vis_scene_image(s, &t->text[i], &at, i == TIME ? 1.0f : (float)t->ink);
    }
}

const VisView vis_tape_view = { build, destroy, layout, step, draw };
