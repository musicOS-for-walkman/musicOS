/* eq_pro.c - the Equalizer page: the graph with its five points and below it
 * everything about one band, or about the preamp.
 *
 * A point can be dragged, a slider moved or a value typed (eq_edit.c); all of
 * them only change ui->st.  Apply is the single hardware write path: the
 * service stops the stream for a moment to write the tone table, so writing
 * while a finger moves would stutter.
 */
#include "frontends/lvgl/eq/eq_internal.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define GRAPH_Y 4
#define TABS_Y  (GRAPH_Y + EQ_GRAPH_H + UI_GROUP_GAP)
#define PART_Y  (TABS_Y + UI_TOUCH + 8)

struct EqPro {
    lv_obj_t *page;
    EqCurve *curve;
    UiSegmented tabs;
    lv_obj_t *band;          /* one of these two is shown */
    lv_obj_t *pre;
    UiTune fc, gain, q, preamp;
    UiRow shape, band_row, peak;
    lv_obj_t *band_sw, *auto_sw;
    lv_obj_t *choice;
};

lv_obj_t *eq_pro_page(EqPro *v) { return v ? v->page : NULL; }

static EqBand *cur(EqUI *ui) {
    return ui->selected < EQ_BANDS ? &ui->st.band[ui->selected] : NULL;
}

static void tab_cb(lv_event_t *e) {
    eq_ui_select((EqUI *)lv_event_get_user_data(e),
                 (int)(intptr_t)lv_obj_get_user_data(
                     lv_event_get_current_target_obj(e)));
}

static void slide_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    EqPro *v = ui->pro;
    lv_obj_t *s = lv_event_get_target(e);
    EqBand *b = cur(ui);
    const double at = lv_slider_get_value(s);
    if (ui->updating) return;
    if (s == v->preamp.slider) {
        ui->st.preamp_manual = at / 10.0;
        ui->st.preamp_auto = 0;
    } else if (!b) {
        return;
    } else if (s == v->fc.slider) {
        b->fc = 20.0 * pow(1000.0, at / 1000.0);
    } else if (s == v->q.slider) {
        b->q = 0.1 * pow(100.0, at / 1000.0);
    } else {
        b->gain = at / 10.0;
    }
    eq_ui_mark_dirty(ui);
}

static void value_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    EqPro *v = ui->pro;
    lv_obj_t *hit = lv_event_get_current_target_obj(e);
    eq_edit_open_num(ui, hit == v->fc.hit ? EQ_NUM_FC : hit == v->q.hit ? EQ_NUM_Q
                         : hit == v->gain.hit ? EQ_NUM_GAIN : EQ_NUM_PREAMP,
                     ui->selected);
}

static void switch_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target(e);
    const int on = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0;
    if (ui->updating) return;
    if (sw == ui->pro->auto_sw) ui->st.preamp_auto = on;
    else if (cur(ui)) cur(ui)->on = on;
    eq_ui_mark_dirty(ui);
}

static void reset_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    eq_reset_flat(&ui->st);
    eq_ui_mark_dirty(ui);
}

/* ---- shape --------------------------------------------------------------- */

int eq_pro_close_choice(EqUI *ui) {
    if (!ui || !ui->pro || !ui->pro->choice) return 0;
    lv_obj_delete_async(ui->pro->choice);
    ui->pro->choice = NULL;
    return 1;
}

static void choice_close_cb(lv_event_t *e) {
    (void)eq_pro_close_choice((EqUI *)lv_event_get_user_data(e));
}

static void shape_pick_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    const int type = (int)(intptr_t)lv_obj_get_user_data(
        lv_event_get_current_target_obj(e));
    (void)eq_pro_close_choice(ui);
    if (!cur(ui) || (int)cur(ui)->type == type) return;
    cur(ui)->type = (EqType)type;
    eq_ui_mark_dirty(ui);
}

void eq_pro_open_choice(EqUI *ui) {
    if (!cur(ui) || ui->pro->choice) return;
    UiChoice c[EQ_TYPE_COUNT];
    char name[EQ_TYPE_COUNT][48];
    for (int i = 0; i < EQ_TYPE_COUNT; i++)
        c[i] = (UiChoice){
            .text = i18n_localize(eq_type_name((EqType)i), name[i], sizeof(name[i])),
            .kind = (int)cur(ui)->type == i ? UI_BTN_ACCENT : UI_BTN_OUTLINE,
            .cb = shape_pick_cb, .data = (void *)(intptr_t)i,
        };
    ui->pro->choice = ui_choice_open(ui->overlay, ui->fonts, TR(STR_EQ_SHAPE), NULL,
                                     c, EQ_TYPE_COUNT, choice_close_cb, ui);
}

static void shape_cb(lv_event_t *e) {
    eq_pro_open_choice((EqUI *)lv_event_get_user_data(e));
}

/* ---- create / update ------------------------------------------------------ */

static lv_obj_t *part(EqPro *v, int h) {
    lv_obj_t *o = ui_obj_new(v->page, 0, PART_Y, UI_SCREEN_W, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

EqPro *eq_pro_create(EqUI *ui) {
    EqPro *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    const UiFonts *f = ui->fonts;
    ui->pro = v;
    v->page = eq_ui_page(ui);
    v->curve = eq_curve_create(ui, v->page, UI_MARGIN, GRAPH_Y, 1);
    const char *tab[EQ_BANDS + 1] = { "1", "2", "3", "4", "5", TR(STR_EQ_TAB_PRE) };
    ui_segmented(&v->tabs, v->page, UI_MARGIN, TABS_Y, UI_SCREEN_W - 2 * UI_MARGIN,
                 UI_TOUCH, tab, EQ_BANDS + 1, f->text_base, tab_cb, ui);

    v->band = part(v, 3 * UI_TUNE_H + 3 * UI_ROW_M + UI_GAP);
    v->fc = ui_tune(v->band, 0, f, TR(STR_EQ_FIELD_FREQ), UI_TUNE_NAME_L, 0, 1000,
                    slide_cb, value_cb, ui);
    v->gain = ui_tune(v->band, UI_TUNE_H, f, TR(STR_EQ_FIELD_GAIN), UI_TUNE_NAME_L,
                      -120, 120, slide_cb, value_cb, ui);
    v->q = ui_tune(v->band, 2 * UI_TUNE_H, f, "Q", UI_TUNE_NAME_L, 0, 1000,
                   slide_cb, value_cb, ui);
    int y = 3 * UI_TUNE_H;
    v->shape = ui_row(v->band, y, f,
                      &(UiRowParams){ .title = TR(STR_EQ_SHAPE), .value = "",
                                      .chevron = 1, .cb = shape_cb, .user = ui });
    y += v->shape.h;
    v->band_row = ui_row(v->band, y, f, &(UiRowParams){ .title = TR(STR_EQ_BAND_1) });
    v->band_sw = ui_row_switch(&v->band_row, 1, switch_cb, ui);
    y += v->band_row.h;
    (void)ui_row(v->band, y, f,
                 &(UiRowParams){ .title = TR(STR_EQ_RESET_FLAT), .cb = reset_cb,
                                 .user = ui });

    v->pre = part(v, UI_ROW_L + UI_TUNE_H + UI_ROW_S + UI_GAP);
    UiRow a = ui_row(v->pre, 0, f, &(UiRowParams){ .title = TR(STR_AUTO),
                                                   .sub = TR(STR_EQ_AUTO_HINT) });
    v->auto_sw = ui_row_switch(&a, 1, switch_cb, ui);
    v->preamp = ui_tune(v->pre, a.h, f, TR(STR_EQ_PREAMP), UI_TUNE_NAME_L, -240, 0,
                        slide_cb, value_cb, ui);
    v->peak = ui_fact_row(v->pre, a.h + UI_TUNE_H, f, TR(STR_EQ_PEAK), "", NULL, NULL);
    return v;
}

static int log_pos(double v, double low, double span) {
    const int p = (int)lround(log(v / low) / log(span) * 1000.0);
    return p < 0 ? 0 : p > 1000 ? 1000 : p;
}

static void update_band(EqUI *ui, EqPro *v, const EqBand *b) {
    char text[48], name[48];
    eq_fmt_hz(b->fc, text, sizeof(text));
    ui_tune_set(&v->fc, log_pos(b->fc, 20.0, 1000.0), text, !b->on);
    eq_db_text(b->gain, name, sizeof(name));
    snprintf(text, sizeof(text), "%s dB", name);
    ui_tune_set(&v->gain, (int)lround(b->gain * 10.0), text,
                !b->on || b->type == EQ_TYPE_NOTCH || b->type == EQ_TYPE_AP);
    snprintf(text, sizeof(text), "%.2f", b->q);
    ui_tune_set(&v->q, log_pos(b->q, 0.1, 100.0), text, !b->on);
    ui_label_set_if_changed(v->shape.value,
                            i18n_localize(eq_type_name(b->type), name, sizeof(name)));
    snprintf(text, sizeof(text), TR(STR_EQ_BAND_FMT), ui->selected + 1);
    ui_label_set_if_changed(v->band_row.title, text);
    lv_obj_set_state(v->band_sw, LV_STATE_CHECKED, b->on ? 1 : 0);
}

void eq_pro_update(EqUI *ui) {
    EqPro *v = ui->pro;
    if (!v) return;
    EqChain chain;
    eq_compute_chain(&ui->st, &chain);
    ui_segmented_select(&v->tabs, ui->selected);
    for (int i = 0; i < EQ_BANDS; i++)
        if (!ui->st.band[i].on)
            lv_obj_set_style_text_color(lv_obj_get_child(v->tabs.item[i], 0),
                                        C_CHEVRON, 0);
    const EqBand *b = cur(ui);
    ui_set_hidden(v->band, !b);
    ui_set_hidden(v->pre, b != NULL);
    if (b) {
        update_band(ui, v, b);
    } else {
        const double db = ui->st.preamp_auto ? chain.preamp : ui->st.preamp_manual;
        char num[24], text[32];
        eq_db_text(db, num, sizeof(num));
        snprintf(text, sizeof(text), "%s dB", num);
        int at = (int)lround(db * 10.0);
        ui_tune_set(&v->preamp, at < -240 ? -240 : at > 0 ? 0 : at, text, 0);
        lv_obj_set_state(v->auto_sw, LV_STATE_CHECKED, ui->st.preamp_auto ? 1 : 0);
        eq_db_text(chain.peak, num, sizeof(num));
        snprintf(text, sizeof(text), "%s dBFS", num);
        ui_label_set_if_changed(v->peak.value, text);
        lv_obj_set_style_text_color(v->peak.value, chain.peak > 0.5 ? C_WARN : C_TEXT,
                                    0);
    }
    eq_curve_draw(v->curve, &ui->st, &chain, ui->selected);
}

void eq_pro_destroy(EqPro *v) {
    if (!v) return;
    eq_curve_destroy(v->curve);
    if (v->choice) lv_obj_delete(v->choice);
    if (v->page) lv_obj_delete(v->page);
    free(v);
}
