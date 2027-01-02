/* visualizer/chooser.c - the page with a card for each view.
 *
 * The pictures on the cards stand still: three moving ones would keep a large
 * part of the page drawing all the time.
 */
#include "frontends/lvgl/visualizer/internal.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "shared/i18n.h"

#include <math.h>

#define CARD_H 200
#define PAD    20
#define PIC_W  (VIS_WIDE - 2 * PAD)
#define PIC_H  96
#define CROP   56          /* what the card leaves out of the cassette above */

static void back_cb(lv_event_t *e) {
    vis_chooser_close(lv_event_get_user_data(e));
}

static void pick_cb(lv_event_t *e) {
    Visualizer *v = lv_event_get_user_data(e);
    vis_show(v, (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
}

static void draw_bars(VisScene *s) {
    enum { N = 48 };
    const float pitch = (float)PIC_W / N;
    for (int i = 0; i < N; i++) {
        double u = (double)i / (N - 1);
        double up = (0.74 - 0.46 * u) * (0.72 + 0.28 * sin(i * 2.4) * sin(i * 0.9 + 1.0));
        float h = (float)(up * (PIC_H - 6)), x = roundf((float)i * pitch);
        uint32_t rgb = vis_color_lerp(C_ACCENT_RGB, C_SCOPE_R_RGB, u);
        vis_scene_rect(s, x, PIC_H - h, 5, h, rgb, 0.75f, 0.06f);
        vis_scene_rect(s, x, PIC_H - h, 5, 2, rgb, 1, 1);
    }
}

static float wave_at(int x) {
    double u = x / 36.0;
    return (float)(PIC_H / 2.0 - 0.9 * (PIC_H / 2.0 - 4) *
                   (0.44 * sin(u * 1.1 + 1.2) + 0.24 * sin(u * 2.9 - 0.8) +
                    0.13 * sin(u * 6.7 + 1.9) + 0.06 * sin(u * 15 + 0.6)));
}

static void draw_wave(VisScene *s) {
    const float mid = PIC_H / 2.0f;
    vis_scene_rect(s, 0, mid, PIC_W, 1, C_LINE_RGB, 1, 1);
    for (int x = 0; x < PIC_W; x += 2) {
        float a = wave_at(x), b = wave_at(x + 2), m = (a + b) / 2;
        float k = sqrtf(1 + (b - a) * (b - a) / 4);
        float opa = 0.42f * fabsf(m - mid) / mid;
        if (m < mid) vis_scene_rect(s, (float)x, m, 2, mid - m, C_ACCENT_RGB, opa, 0);
        else vis_scene_rect(s, (float)x, mid, 2, m - mid, C_ACCENT_RGB, 0, opa);
        for (int e = -1; e <= 1; e += 2) {
            float y0 = a + (float)e * 0.9f * k, y1 = b + (float)e * 0.9f * k;
            float t = e < 0 ? 0.8f * k : 0, d = e < 0 ? 0 : 0.8f * k;
            vis_scene_slice(s, &(VisSlice){ (float)x, (float)(x + 2), y0 - t, y0 + d,
                                            y1 - t, y1 + d, C_ACCENT_RGB,
                                            e < 0 ? 0 : 1, e < 0 ? 1 : 0 });
        }
        vis_scene_slice(s, &(VisSlice){ (float)x, (float)(x + 2), a - 0.9f * k,
                                        a + 0.9f * k, b - 0.9f * k, b + 0.9f * k,
                                        C_ACCENT_RGB, 1, 1 });
    }
}

/* Only the rows around the window. */
static void draw_cassette(VisScene *s) {
    const float k = (float)PIC_W / CASSETTE_W, top = CROP / k;
    const VisPlace m = { k, 0, 0, k, 0, -CROP };
    const float turn[2] = { 0.3f, 0.7f };
    Cassette c;
    if (cassette_open(&c, k * (float)ui_scale(), top, top + PIC_H / k) != 0) return;
    cassette_set_tape(&c, 0.36f);
    cassette_draw(&c, s, &m, turn);
    cassette_close(&c);
}

static void card(Visualizer *v, lv_obj_t *host, int i, int mode, UiStrId title,
                 UiStrId sub, void (*draw)(VisScene *s)) {
    const UiFonts *f = v->fonts;
    lv_obj_t *c = ui_card(host, UI_MARGIN, i * (CARD_H + UI_GAP), VIS_WIDE, CARD_H);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(c, (void *)(intptr_t)mode);
    lv_obj_add_event_cb(c, pick_cb, LV_EVENT_CLICKED, v);
    ui_mark_interactive(c);
    ui_style_pressed(c, C_HOVER);
    VisCanvas *pic = &v->preview[i];
    if (vis_canvas_init(pic, c, PAD, PAD, PIC_W, PIC_H) == 0) {
        vis_canvas_clear(pic, C_ELEV_RGB);
        VisScene s = { .canvas = pic };
        draw(&s);
        lv_obj_remove_flag(pic->obj, LV_OBJ_FLAG_CLICKABLE);
    }
    ui_label_new_overflow(c, TR(title), f->text_md, C_TEXT, PAD, 127);
    ui_label_new_overflow(c, TR(sub), f->text_xs, C_DIM, PAD, 159);
    lv_obj_t *go = ui_label_new_overflow(c, LV_SYMBOL_RIGHT, ui_icon(24), C_CHEVRON, 0, 0);
    lv_obj_align(go, LV_ALIGN_BOTTOM_RIGHT, -PAD, -18);
}

void vis_chooser_open(Visualizer *v, int animate) {
    if (v->page) return;
    UiShell sh;
    ui_shell_create(&sh, v->content, &(UiShellParams){
        .title = TR(STR_VIS_TITLE), .fonts = v->fonts, .back_cb = back_cb, .user = v });
    v->page = sh.overlay;
    card(v, sh.host, 0, VIS_MODE_FFT, STR_VIS_MODE_FFT, STR_VIS_FFT_SUB, draw_bars);
    card(v, sh.host, 1, VIS_MODE_SCOPE, STR_VIS_MODE_SCOPE, STR_VIS_SCOPE_SUB, draw_wave);
    card(v, sh.host, 2, VIS_MODE_TAPE, STR_VIS_MODE_TAPE, STR_VIS_TAPE_SUB, draw_cassette);
    ui_set_hidden(v->page, 0);
    lv_obj_move_foreground(v->page);
    if (v->hooks.on_page) v->hooks.on_page(v->hooks.ctx, 1);
    if (animate) ui_transition_slide_in(v->page);
}

void vis_chooser_close(Visualizer *v) {
    if (!v->page) return;
    for (int i = 0; i < 3; i++) vis_canvas_destroy(&v->preview[i]);
    lv_anim_delete(v->page, NULL);
    lv_obj_delete(v->page);
    v->page = NULL;
    if (v->hooks.on_page) v->hooks.on_page(v->hooks.ctx, 0);
}
