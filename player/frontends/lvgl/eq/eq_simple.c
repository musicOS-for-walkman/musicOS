/* eq_simple.c - 通用 view: curve, three macro knobs and preset chips.
 *
 * The layout follows the 480x800 prototype after subtracting the native
 * 48 px global status bar and the 84 px page header.  The curve is drawn
 * directly on the page (no card border/background) to match the 专业 view.
 */
#include "frontends/lvgl/eq/eq_internal.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KNOB_FACE 118
#define KNOB_X0 27
#define KNOB_STEP 154

static void knob_refresh(EqKnob *k, double value) {
    if (!k) return;
    k->db = value;
    int v = (int)lround(value * 10.0);
    if (v < -120) v = -120;
    if (v > 120) v = 120;
    if (k->arc) lv_arc_set_value(k->arc, v);

    double t = (value + 12.0) / 24.0;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    double deg = 135.0 + 270.0 * t;
    double rad = deg * 3.14159265358979323846 / 180.0;
    double cx = 59.0, cy = 59.0;
    int x1 = (int)lround(cx + 26.0 * cos(rad));
    int y1 = (int)lround(cy + 26.0 * sin(rad));
    int x2 = (int)lround(cx + 40.0 * cos(rad));
    int y2 = (int)lround(cy + 40.0 * sin(rad));
    if (k->line) {
        k->needle_pts[0].x = ui_sz(x1);
        k->needle_pts[0].y = ui_sz(y1);
        k->needle_pts[1].x = ui_sz(x2);
        k->needle_pts[1].y = ui_sz(y2);
        lv_line_set_points(k->line, k->needle_pts, 2);
    }
    if (k->value) {
        char buf[16];
        eq_fmt_db(value, buf, sizeof(buf));
        lv_label_set_text(k->value, buf);
        lv_obj_set_style_text_color(k->value,
                                    k->dragging ? C_ACCENT_HI : C_STRONG, 0);
    }
}

static void knob_set(EqKnob *k, double value) {
    if (!k || !k->box) return;
    EqUI *ui = (EqUI *)lv_obj_get_user_data(k->box);
    if (!ui) return;
    eq_set_knob(&ui->st, k->knob, value);
    eq_ui_mark_dirty(ui);
}

static void knob_pressed_cb(lv_event_t *e) {
    EqKnob *k = (EqKnob *)lv_event_get_user_data(e);
    if (!k) return;
    lv_indev_t *indev = lv_event_get_indev(e);
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    k->dragging = 1;
    k->moved = 0;
    k->start_y = p.y;
    k->start_value = k->db;
    EqUI *ui = (EqUI *)lv_obj_get_user_data(k->box);
    if (ui) eq_simple_update(ui);
}

static void knob_pressing_cb(lv_event_t *e) {
    EqKnob *k = (EqKnob *)lv_event_get_user_data(e);
    if (!k || !k->dragging) return;
    lv_indev_t *indev = lv_event_get_indev(e);
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    int dy = k->start_y - p.y;
    if (!k->moved && abs(dy) < 3) return;
    k->moved = 1;
    double nv = k->start_value + (double)dy * 0.12;
    nv = round(nv * 10.0) / 10.0;
    knob_set(k, nv);
}

static void knob_released_cb(lv_event_t *e) {
    EqKnob *k = (EqKnob *)lv_event_get_user_data(e);
    if (!k) return;
    int was_moved = k->moved;
    k->dragging = 0;
    k->moved = 0;
    EqUI *ui = (EqUI *)lv_obj_get_user_data(k->box);
    if (!was_moved) {
        uint32_t now = lv_tick_get();
        if (k->last_tap_ms && now - k->last_tap_ms < 320) {
            knob_set(k, 0.0);
            k->last_tap_ms = 0;
        } else {
            k->last_tap_ms = now;
        }
    } else {
        k->last_tap_ms = 0;
    }
    if (ui) eq_simple_update(ui);
}

static void make_tick(EqKnob *k, int index) {
    double deg = 135.0 + (double)index * 27.0;
    double rad = deg * 3.14159265358979323846 / 180.0;
    int x1 = (int)lround(59.0 + 41.0 * cos(rad));
    int y1 = (int)lround(59.0 + 41.0 * sin(rad));
    int x2 = (int)lround(59.0 + 46.0 * cos(rad));
    int y2 = (int)lround(59.0 + 46.0 * sin(rad));
    lv_obj_t *line = lv_line_create(k->box);
    lv_obj_remove_style_all(line);
    lv_obj_set_pos(line, 0, 0);
    lv_obj_set_size(line, KNOB_FACE, KNOB_FACE);
    k->tick_pts[index][0].x = ui_sz(x1);
    k->tick_pts[index][0].y = ui_sz(y1);
    k->tick_pts[index][1].x = ui_sz(x2);
    k->tick_pts[index][1].y = ui_sz(y2);
    lv_line_set_points(line, k->tick_pts[index], 2);
    lv_obj_set_style_line_width(line, 1, 0);
    lv_obj_set_style_line_color(line, index == 5 ? C_DIM : C_CHEVRON, 0);
    lv_obj_set_style_line_opa(line, LV_OPA_COVER, 0);
}

static EqKnob *make_knob(EqUI *ui, lv_obj_t *parent, int index, int x, int y,
                         const char *name) {
    EqKnob *k = &ui->simple->knob[index];
    memset(k, 0, sizeof(*k));
    k->knob = index;

    k->box = ui_obj_new(parent, x, y, KNOB_FACE, 146);
    lv_obj_add_flag(k->box, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(k->box);
    lv_obj_set_user_data(k->box, ui);

    k->arc = lv_arc_create(k->box);
    lv_obj_remove_style_all(k->arc);
    lv_obj_set_pos(k->arc, 11, 11);
    lv_obj_set_size(k->arc, 96, 96);
    lv_arc_set_rotation(k->arc, 135);
    lv_arc_set_bg_angles(k->arc, 0, 270);
    lv_arc_set_angles(k->arc, 0, 270);
    lv_arc_set_range(k->arc, -120, 120);
    lv_arc_set_value(k->arc, 0);
    lv_obj_set_style_arc_width(k->arc, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_color(k->arc, C_LINE, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(k->arc, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(k->arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_width(k->arc, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(k->arc, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(k->arc, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(k->arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(k->arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_border_width(k->arc, 0, LV_PART_KNOB);
    lv_obj_remove_flag(k->arc, LV_OBJ_FLAG_CLICKABLE);

    /* Ticks must be created after the arc so they draw above its track. */
    for (int i = 0; i < 11; i++) make_tick(k, i);

    k->line = lv_line_create(k->box);
    lv_obj_remove_style_all(k->line);
    lv_obj_set_pos(k->line, 0, 0);
    lv_obj_set_size(k->line, KNOB_FACE, KNOB_FACE);
    lv_obj_set_style_line_width(k->line, 2, 0);
    lv_obj_set_style_line_color(k->line, C_ACCENT, 0);
    lv_obj_set_style_line_opa(k->line, LV_OPA_COVER, 0);

    k->value = ui_label_new_overflow(k->box, "0.0", ui->fonts->text_lg,
                                     C_STRONG, 0, 42);
    lv_obj_set_size(k->value, KNOB_FACE, 34);
    lv_obj_set_style_text_align(k->value, LV_TEXT_ALIGN_CENTER, 0);

    k->name = ui_label_new(k->box, name, ui->fonts->text_sm, C_DIM, 0, 120);
    lv_obj_set_size(k->name, KNOB_FACE, 24);
    lv_obj_set_style_text_align(k->name, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_add_event_cb(k->box, knob_pressed_cb, LV_EVENT_PRESSED, k);
    lv_obj_add_event_cb(k->box, knob_pressing_cb, LV_EVENT_PRESSING, k);
    lv_obj_add_event_cb(k->box, knob_released_cb, LV_EVENT_RELEASED, k);
    lv_obj_add_event_cb(k->box, knob_released_cb, LV_EVENT_PRESS_LOST, k);
    return k;
}

static void preset_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    if (idx < 0 || idx >= EQ_PRESET_COUNT) return;
    eq_apply_preset(&ui->st, idx);
    eq_ui_mark_dirty(ui);
}

static void apply_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (ui) eq_ui_apply(ui);
}

EqSimpleView *eq_simple_create(EqUI *ui, lv_obj_t *parent) {
    if (!ui || !parent) return NULL;
    EqSimpleView *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    ui->simple = v;
    v->root = ui_obj_new(parent, 0, 0, EQ_UI_W, UI_BODY_H);
    lv_obj_set_style_bg_opa(v->root, LV_OPA_TRANSP, 0);

    /* frequency plot: no card border/background, just the graph on the page */
    lv_obj_t *card = ui_obj_new(v->root, 14, 8, 452, 198 + EQ_UI_EXTRA);
    lv_obj_t *head = ui_label_new(card, TR(STR_EQ_RESPONSE), ui->fonts->text_xs, C_CHEVRON,
                                  12, 6);
    (void)head;
    lv_obj_t *unit = ui_label_new(card, TR(STR_EQ_RANGE_SPEC),
                                  ui->fonts->text_xs, C_CHEVRON, 180, 6);
    lv_obj_set_width(unit, 260);
    lv_obj_set_style_text_align(unit, LV_TEXT_ALIGN_RIGHT, 0);

    v->curve = eq_curve_create(ui, card, 10, 28, 432, 156 + EQ_UI_EXTRA);
    if (v->curve) v->curve->pro = 0;

    /* three macro knobs */
    make_knob(ui, v->root, 0, KNOB_X0, 226 + EQ_UI_EXTRA, TR(STR_EQ_KNOB_BASS));
    make_knob(ui, v->root, 1, KNOB_X0 + KNOB_STEP, 226 + EQ_UI_EXTRA, TR(STR_EQ_KNOB_MID));
    make_knob(ui, v->root, 2, KNOB_X0 + KNOB_STEP * 2, 226 + EQ_UI_EXTRA, TR(STR_EQ_KNOB_TREBLE));

    /* preset chips */
    static const UiStrId names[5] = {
        STR_EQ_PRESET_FLAT, STR_EQ_PRESET_BASS, STR_EQ_PRESET_VOCAL,
        STR_EQ_PRESET_TREBLE, STR_CUSTOM
    };
    for (int i = 0; i < 5; i++) {
        v->chip[i] = eq_pill(v->root, 24 + i * 88, 386 + EQ_UI_EXTRA, 80, 40, TR(names[i]),
                             ui->fonts->text_sm, preset_cb, ui);
        lv_obj_set_user_data(v->chip[i], (void *)(intptr_t)i);
    }

    /* footer */
    lv_obj_t *line = ui_obj_new(v->root, 0, 604, EQ_UI_W, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    v->apply_state = ui_label_new(v->root, TR(STR_EQ_APPLIED_PREVIEW),
                                  ui->fonts->text_xs, C_DIM, 16, 621 + EQ_UI_EXTRA);
    lv_obj_set_width(v->apply_state, 190);
    v->apply_btn = ui_button(v->root, 218, 612 + EQ_UI_EXTRA, 246, 48, TR(STR_APPLY),
                             ui->fonts->text_base, UI_BTN_ACCENT, apply_cb, ui);
    lv_obj_set_style_radius(v->apply_btn, 12, 0);
    return v;
}

void eq_simple_show(EqSimpleView *v, int on) {
    if (v && v->root) ui_set_hidden(v->root, on ? 0 : 1);
}

void eq_simple_update(EqUI *ui) {
    if (!ui || !ui->simple) return;
    EqSimpleView *v = ui->simple;
    EqChain chain;
    eq_compute_chain(&ui->st, &chain);

    for (int i = 0; i < 3; i++)
        knob_refresh(&v->knob[i], eq_knob_value(&ui->st, i));

    int preset = eq_active_preset(&ui->st);
    for (int i = 0; i < EQ_PRESET_COUNT; i++)
        eq_pill_style(v->chip[i], preset == i ? 1 : 0);
    eq_pill_style(v->chip[EQ_PRESET_COUNT], preset < 0 ? 2 : 0);

    const char *state;
    lv_color_t color;
    if (ui->applying) {
        state = TR(STR_EQ_APPLYING);
        color = C_ACCENT;
    } else if (ui->error[0]) {
        state = TR(STR_EQ_UNAPPLIED);
        color = C_WARN;
    } else if (ui->st.dirty) {
        state = TR(STR_EQ_UNAPPLIED);
        color = C_ACCENT;
    } else {
        state = eq_apply_label(ui);
        color = C_DIM;
    }
    lv_label_set_text(v->apply_state, state);
    lv_obj_set_style_text_color(v->apply_state, color, 0);

    int disabled = ui->applying || !ui->st.dirty;
    eq_button_set(v->apply_btn, ui->applying ? TR(STR_EQ_APPLYING) : TR(STR_APPLY),
                  disabled, 1);

    if (v->curve) eq_curve_draw(v->curve, &chain);
}

void eq_simple_destroy(EqSimpleView *v) {
    if (!v) return;
    if (v->curve) {
        eq_curve_destroy(v->curve);
        v->curve = NULL;
    }
    if (v->root) {
        lv_obj_delete(v->root);
        v->root = NULL;
    }
    free(v);
}
