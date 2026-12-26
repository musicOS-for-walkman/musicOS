/* eq_pro.c - 专业 view: draggable curve and five PEQ slots.
 *
 * The five slots are compact rows (number, enabled dot, type, chevron) with no
 * parameter read-out: the details live in one shared modal so the list keeps
 * natural spacing.  The modal edits the band selected by ui->open_band and
 * shares the same EqState/curve as the 通用 view.
 */
#include "frontends/lvgl/eq/eq_internal.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIST_X 14
#define LIST_Y 214
#define LIST_W 452
#define LIST_H 380

#define ROW_H 58
#define ROW_GAP 10

#define DLG_X 12
#define DLG_Y (UI_BODY_H - 388)
#define DLG_W 456
#define DLG_H 380

static void preamp_row_cb(lv_event_t *e);

static int band_index(lv_event_t *e) {
    lv_obj_t *target = lv_event_get_current_target_obj(e);
    return (int)(intptr_t)lv_obj_get_user_data(target);
}

static void pro_apply_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (ui) eq_ui_apply(ui);
}

static void pro_reset_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui) return;
    eq_reset_flat(&ui->st);
    eq_ui_mark_dirty(ui);
}

static void preamp_sw_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui || ui->updating || !ui->pro) return;
    ui->st.preamp_auto =
        lv_obj_has_state(ui->pro->pdlg.sw, LV_STATE_CHECKED) ? 1 : 0;
    eq_ui_mark_dirty(ui);
}

static void preamp_slider_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui || ui->updating || !ui->pro) return;
    int v = lv_slider_get_value(ui->pro->pdlg.slider);
    ui->st.preamp_manual = (double)v / 10.0;
    ui->st.preamp_auto = 0;
    eq_ui_mark_dirty(ui);
}

void eq_pro_show(EqProView *v, int on) {
    if (!v) return;
    if (!on) {
        if (v->ui) v->ui->open_band = -1;
        if (v->dlg.shade) ui_set_hidden(v->dlg.shade, 1);
        if (v->pdlg.shade) ui_set_hidden(v->pdlg.shade, 1);
    }
    if (v->root) ui_set_hidden(v->root, on ? 0 : 1);
}

/* ------------------------------------------------------------------ */
/* rows                                                                */
/* ------------------------------------------------------------------ */

static void band_head_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui || !ui->pro) return;
    eq_pro_open_dialog(ui, band_index(e));
}

static void make_band_row(EqUI *ui, EqProView *v, int index, int y) {
    EqBandRow *r = &v->row[index];
    memset(r, 0, sizeof(*r));
    r->card = eq_card(v->list, 0, y, LIST_W, ROW_H, 12, C_PANEL,
                      index == ui->selected ? C_ACCENT_EDGE : C_LINE);

    r->head = ui_obj_new(r->card, 0, 0, LIST_W, ROW_H);
    lv_obj_add_flag(r->head, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(r->head);
    ui_style_pressed(r->head, C_HOVER);
    lv_obj_set_user_data(r->head, (void *)(intptr_t)index);
    lv_obj_add_event_cb(r->head, band_head_cb, LV_EVENT_CLICKED, ui);

    char idx[8];
    snprintf(idx, sizeof(idx), "%d", index + 1);
    lv_obj_t *num = ui_label_new(r->head, idx, ui->fonts->text_xs, C_CHEVRON,
                                 14, 18);
    lv_obj_set_size(num, 18, 22);

    r->dot = ui_obj_new(r->head, 42, 25, 8, 8);
    lv_obj_set_style_radius(r->dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(r->dot, C_ACCENT, 0);
    lv_obj_set_style_bg_opa(r->dot, LV_OPA_COVER, 0);

    r->type = ui_label_new(r->head, "", ui->fonts->text_base, C_TEXT, 60, 16);
    lv_obj_set_size(r->type, 200, 24);
    r->chev = ui_label_new(r->head, LV_SYMBOL_RIGHT, ui->fonts->icon_sm,
                           C_CHEVRON, 424, 18);
    lv_obj_set_size(r->chev, 18, 20);
}

static void make_preamp_row(EqUI *ui, EqProView *v, int y) {
    EqPreampRow *r = &v->preamp;
    memset(r, 0, sizeof(*r));
    r->card = eq_card(v->list, 0, y, LIST_W, ROW_H, 12, C_PANEL, C_LINE);
    r->head = ui_obj_new(r->card, 0, 0, LIST_W, ROW_H);
    lv_obj_add_flag(r->head, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(r->head);
    ui_style_pressed(r->head, C_HOVER);
    lv_obj_add_event_cb(r->head, preamp_row_cb, LV_EVENT_CLICKED, ui);

    lv_obj_t *p = ui_label_new(r->head, "P", ui->fonts->text_xs, C_CHEVRON,
                               14, 18);
    lv_obj_set_size(p, 18, 22);
    r->dot = ui_obj_new(r->head, 42, 25, 8, 8);
    lv_obj_set_style_radius(r->dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(r->dot, C_ACCENT, 0);
    lv_obj_set_style_bg_opa(r->dot, LV_OPA_COVER, 0);
    r->label = ui_label_new(r->head, "Preamp", ui->fonts->text_base, C_TEXT,
                            60, 16);
    lv_obj_set_size(r->label, 120, 24);
    r->state = ui_label_new(r->head, "", ui->fonts->text_xs, C_MUTED,
                            180, 18);
    lv_obj_set_size(r->state, 230, 22);
    lv_obj_set_style_text_align(r->state, LV_TEXT_ALIGN_RIGHT, 0);
    r->chev = ui_label_new(r->head, LV_SYMBOL_RIGHT, ui->fonts->icon_sm,
                           C_CHEVRON, 424, 18);
    lv_obj_set_size(r->chev, 18, 20);
}

void eq_pro_rebuild_rows(EqUI *ui) {
    if (!ui || !ui->pro) return;
    EqProView *v = ui->pro;
    lv_obj_clean(v->list);
    memset(v->row, 0, sizeof(v->row));
    for (int i = 0; i < EQ_BANDS; i++)
        make_band_row(ui, v, i, i * (ROW_H + ROW_GAP));
    make_preamp_row(ui, v, EQ_BANDS * (ROW_H + ROW_GAP));
}

/* ------------------------------------------------------------------ */
/* band dialog                                                         */
/* ------------------------------------------------------------------ */

static void dialog_field_label(EqUI *ui, lv_obj_t *parent, const char *text,
                               int y) {
    lv_obj_t *l = ui_label_new(parent, text, ui->fonts->text_xs, C_CHEVRON,
                               20, y);
    lv_obj_set_size(l, 56, 24);
}

/* Value read-out doubles as the exact-entry button.  The slider stays for
 * coarse changes; this target is large enough for a finger (80x32). */
static lv_obj_t *dialog_value_btn(EqUI *ui, lv_obj_t *parent, int x, int y,
                                  int w, int h, EqNumField field,
                                  lv_event_cb_t cb) {
    lv_obj_t *o = eq_card(parent, x, y, w, h, 8, C_PANEL_DEEP, C_LINE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(o);
    ui_style_pressed(o, C_HOVER);
    lv_obj_set_user_data(o, (void *)(intptr_t)field);
    lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, ui);
    lv_obj_t *l = ui_label_new(o, "", ui->fonts->text_xs, C_TEXT, 0, 0);
    lv_obj_set_size(l, w, h);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    return o;
}

static void dialog_value_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui) return;
    EqNumField f =
        (EqNumField)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    eq_edit_open_num(ui, f, ui->open_band);
}

static void dialog_close_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (ui) eq_pro_close_dialog(ui);
}

static void dialog_shade_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui || !ui->pro) return;
    /* Clicks on the card/children bubble up to the shade; only a click on the
     * shade itself should dismiss the dialog. */
    if (lv_event_get_target(e) != ui->pro->dlg.shade) return;
    eq_pro_close_dialog(ui);
}

static void dlg_type_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui || !ui->pro || ui->open_band < 0) return;
    EqBand *b = &ui->st.band[ui->open_band];
    b->type = (EqType)(((int)b->type + 1) % EQ_TYPE_COUNT);
    eq_ui_mark_dirty(ui);
}

static void dlg_fc_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui || ui->updating || !ui->pro || ui->open_band < 0) return;
    double t = (double)lv_slider_get_value(ui->pro->dlg.fc_slider) / 1000.0;
    ui->st.band[ui->open_band].fc = 20.0 * pow(1000.0, t);
    eq_ui_mark_dirty(ui);
}

static void dlg_q_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui || ui->updating || !ui->pro || ui->open_band < 0) return;
    double t = (double)lv_slider_get_value(ui->pro->dlg.q_slider) / 1000.0;
    ui->st.band[ui->open_band].q = 0.1 * pow(100.0, t);
    eq_ui_mark_dirty(ui);
}

static void dlg_gain_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui || ui->updating || !ui->pro || ui->open_band < 0) return;
    ui->st.band[ui->open_band].gain =
        (double)lv_slider_get_value(ui->pro->dlg.g_slider) / 10.0;
    eq_ui_mark_dirty(ui);
}

static void dlg_enable_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui || ui->updating || !ui->pro || ui->open_band < 0) return;
    ui->st.band[ui->open_band].on =
        lv_obj_has_state(ui->pro->dlg.sw, LV_STATE_CHECKED) ? 1 : 0;
    eq_ui_mark_dirty(ui);
}

static void make_dialog(EqUI *ui, EqProView *v, lv_obj_t *parent) {
    EqBandDialog *d = &v->dlg;
    d->shade = ui_obj_new(parent, 0, 0, EQ_UI_W, UI_BODY_H);
    lv_obj_set_style_bg_color(d->shade, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(d->shade, LV_OPA_70, 0);
    lv_obj_add_flag(d->shade, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(d->shade);
    lv_obj_add_event_cb(d->shade, dialog_shade_cb, LV_EVENT_CLICKED, ui);
    ui_set_hidden(d->shade, 1);

    d->card = eq_card(d->shade, DLG_X, DLG_Y, DLG_W, DLG_H, 18, C_PANEL,
                      C_LINE);
    lv_obj_add_flag(d->card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(d->card);

    d->title = ui_label_new(d->card, TR(STR_EQ_BAND_1), ui->fonts->text_lg, C_STRONG,
                            20, 18);
    lv_obj_set_size(d->title, 340, 32);
    lv_label_set_long_mode(d->title, LV_LABEL_LONG_CLIP);

    d->close_btn = ui_obj_new(d->card, 398, 10, 44, 44);
    lv_obj_add_flag(d->close_btn, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(d->close_btn);
    lv_obj_set_style_radius(d->close_btn, LV_RADIUS_CIRCLE, 0);
    ui_style_pressed(d->close_btn, C_HOVER);
    lv_obj_add_event_cb(d->close_btn, dialog_close_cb, LV_EVENT_CLICKED, ui);
    lv_obj_t *x = ui_label_new(d->close_btn, LV_SYMBOL_CLOSE,
                               ui->fonts->icon_md, C_MUTED, 0, 0);
    lv_obj_center(x);

    dialog_field_label(ui, d->card, TR(STR_EQ_FIELD_TYPE), 70);
    d->type_btn = eq_pill(d->card, 84, 62, 150, 40, "", ui->fonts->text_sm,
                          NULL, ui);
    eq_pill_style(d->type_btn, 0);
    lv_obj_add_event_cb(d->type_btn, dlg_type_cb, LV_EVENT_CLICKED, ui);

    dialog_field_label(ui, d->card, TR(STR_EQ_FIELD_FREQ), 120);
    d->fc_slider = eq_slider(d->card, 84, 126, 264, 0, 1000, 0);
    lv_obj_add_event_cb(d->fc_slider, dlg_fc_cb, LV_EVENT_VALUE_CHANGED, ui);
    d->fc_val = dialog_value_btn(ui, d->card, 356, 120, 82, 32, EQ_NUM_FC,
                                 dialog_value_cb);

    dialog_field_label(ui, d->card, "Q", 164);
    d->q_slider = eq_slider(d->card, 84, 170, 264, 0, 1000, 0);
    lv_obj_add_event_cb(d->q_slider, dlg_q_cb, LV_EVENT_VALUE_CHANGED, ui);
    d->q_val = dialog_value_btn(ui, d->card, 356, 164, 82, 32, EQ_NUM_Q,
                                dialog_value_cb);

    dialog_field_label(ui, d->card, TR(STR_EQ_FIELD_GAIN), 208);
    d->g_slider = eq_slider(d->card, 84, 214, 264, -120, 120, 0);
    lv_obj_add_event_cb(d->g_slider, dlg_gain_cb, LV_EVENT_VALUE_CHANGED, ui);
    d->g_val = dialog_value_btn(ui, d->card, 356, 208, 82, 32, EQ_NUM_GAIN,
                                dialog_value_cb);

    dialog_field_label(ui, d->card, TR(STR_ENABLE), 252);
    d->sw = eq_switch(d->card, 84, 248, 1, dlg_enable_cb, ui);

    d->done_btn = ui_button(d->card, 20, 316, 416, 44, TR(STR_EQ_DONE),
                            ui->fonts->text_base, UI_BTN_ACCENT,
                            dialog_close_cb, ui);
    lv_obj_set_style_radius(d->done_btn, 10, 0);
}

static void preamp_close_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (ui) eq_pro_close_preamp_dialog(ui);
}

static void preamp_row_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (ui) eq_pro_open_preamp_dialog(ui);
}

static void preamp_shade_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui || !ui->pro) return;
    if (lv_event_get_target(e) != ui->pro->pdlg.shade) return;
    eq_pro_close_preamp_dialog(ui);
}

static void make_preamp_dialog(EqUI *ui, EqProView *v, lv_obj_t *parent) {
    EqPreampDialog *d = &v->pdlg;
    d->shade = ui_obj_new(parent, 0, 0, EQ_UI_W, UI_BODY_H);
    lv_obj_set_style_bg_color(d->shade, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(d->shade, LV_OPA_70, 0);
    lv_obj_add_flag(d->shade, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(d->shade);
    lv_obj_add_event_cb(d->shade, preamp_shade_cb, LV_EVENT_CLICKED, ui);
    ui_set_hidden(d->shade, 1);

    d->card = eq_card(d->shade, DLG_X, UI_BODY_H - 236, DLG_W, 228, 18, C_PANEL,
                      C_LINE);
    lv_obj_add_flag(d->card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(d->card);

    d->title = ui_label_new(d->card, "Preamp", ui->fonts->text_lg, C_STRONG,
                            20, 18);
    lv_obj_set_size(d->title, 340, 32);

    d->close_btn = ui_obj_new(d->card, 398, 10, 44, 44);
    lv_obj_add_flag(d->close_btn, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(d->close_btn);
    lv_obj_set_style_radius(d->close_btn, LV_RADIUS_CIRCLE, 0);
    ui_style_pressed(d->close_btn, C_HOVER);
    lv_obj_add_event_cb(d->close_btn, preamp_close_cb, LV_EVENT_CLICKED, ui);
    lv_obj_t *x = ui_label_new(d->close_btn, LV_SYMBOL_CLOSE,
                               ui->fonts->icon_md, C_MUTED, 0, 0);
    lv_obj_center(x);

    lv_obj_t *auto_l = ui_label_new(d->card, TR(STR_AUTO), ui->fonts->text_xs,
                                    C_CHEVRON, 20, 68);
    lv_obj_set_size(auto_l, 56, 24);
    d->sw = eq_switch(d->card, 84, 64, 1, preamp_sw_cb, ui);
    lv_obj_t *auto_hint = ui_label_new(d->card, TR(STR_EQ_AUTO_HINT),
                                       ui->fonts->text_xs, C_CHEVRON,
                                       148, 68);
    lv_obj_set_size(auto_hint, 220, 24);

    lv_obj_t *man_l = ui_label_new(d->card, TR(STR_EQ_MANUAL), ui->fonts->text_xs,
                                   C_CHEVRON, 20, 112);
    lv_obj_set_size(man_l, 56, 24);
    d->slider = eq_slider(d->card, 84, 118, 236, -240, 0, -30);
    lv_obj_add_event_cb(d->slider, preamp_slider_cb,
                        LV_EVENT_VALUE_CHANGED, ui);
    d->value = dialog_value_btn(ui, d->card, 330, 112, 108, 32, EQ_NUM_PREAMP,
                                dialog_value_cb);

    d->done_btn = ui_button(d->card, 20, 164, 416, 44, TR(STR_EQ_DONE),
                            ui->fonts->text_base, UI_BTN_ACCENT,
                            preamp_close_cb, ui);
    lv_obj_set_style_radius(d->done_btn, 10, 0);
}

void eq_pro_open_dialog(EqUI *ui, int index) {
    if (!ui || !ui->pro || index < 0 || index >= EQ_BANDS) return;
    EqProView *v = ui->pro;
    ui->open_band = index;
    ui->selected = index;
    if (v->pdlg.shade) ui_set_hidden(v->pdlg.shade, 1);
    ui_set_hidden(v->dlg.shade, 0);
    lv_obj_move_foreground(v->dlg.shade);
    eq_ui_refresh(ui);
}

void eq_pro_close_dialog(EqUI *ui) {
    if (!ui || !ui->pro) return;
    ui->open_band = -1;
    if (ui->pro->dlg.shade) ui_set_hidden(ui->pro->dlg.shade, 1);
    eq_ui_refresh(ui);
}

int eq_pro_dialog_open(const EqUI *ui) {
    if (!ui || !ui->pro || !ui->pro->dlg.shade || ui->open_band < 0) return 0;
    return !lv_obj_is_hidden(ui->pro->dlg.shade);
}

void eq_pro_open_preamp_dialog(EqUI *ui) {
    if (!ui || !ui->pro) return;
    EqProView *v = ui->pro;
    ui->open_band = -1;
    if (v->dlg.shade) ui_set_hidden(v->dlg.shade, 1);
    ui_set_hidden(v->pdlg.shade, 0);
    lv_obj_move_foreground(v->pdlg.shade);
    eq_ui_refresh(ui);
}

void eq_pro_close_preamp_dialog(EqUI *ui) {
    if (!ui || !ui->pro) return;
    if (ui->pro->pdlg.shade) ui_set_hidden(ui->pro->pdlg.shade, 1);
    eq_ui_refresh(ui);
}

int eq_pro_preamp_dialog_open(const EqUI *ui) {
    if (!ui || !ui->pro || !ui->pro->pdlg.shade) return 0;
    return !lv_obj_is_hidden(ui->pro->pdlg.shade);
}

/* ------------------------------------------------------------------ */
/* create / update                                                     */
/* ------------------------------------------------------------------ */

EqProView *eq_pro_create(EqUI *ui, lv_obj_t *parent) {
    if (!ui || !parent) return NULL;
    EqProView *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    ui->pro = v;
    v->ui = ui;
    v->root = ui_obj_new(parent, 0, 0, EQ_UI_W, UI_BODY_H);
    lv_obj_set_style_bg_opa(v->root, LV_OPA_TRANSP, 0);

    /* curve: same geometry and transparent chrome as the 通用 view */
    lv_obj_t *card = ui_obj_new(v->root, 14, 8, 452, 198);
    lv_obj_t *head = ui_label_new(card, TR(STR_EQ_RESPONSE), ui->fonts->text_xs, C_CHEVRON,
                                  12, 6);
    (void)head;
    v->curve = eq_curve_create(ui, card, 10, 28, 432, 156);
    if (v->curve) v->curve->pro = 1;

    /* five compact slots */
    v->list = ui_obj_new(v->root, LIST_X, LIST_Y, LIST_W, LIST_H + EQ_UI_EXTRA);
    lv_obj_add_flag(v->list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(v->list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(v->list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_opa(v->list, LV_OPA_TRANSP, 0);

    /* footer */
    lv_obj_t *line = ui_obj_new(v->root, 0, 596 + EQ_UI_EXTRA, EQ_UI_W, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);

    v->apply_state = ui_label_new(v->root, TR(STR_EQ_APPLIED_PREVIEW),
                                  ui->fonts->text_xs, C_DIM, 16, 598 + EQ_UI_EXTRA);
    lv_obj_set_size(v->apply_state, 190, 22);
    v->peak_label = ui_label_new(v->root, "", ui->fonts->text_xs, C_CHEVRON,
                                 200, 598 + EQ_UI_EXTRA);
    lv_obj_set_size(v->peak_label, 164, 22);
    lv_obj_set_style_text_align(v->peak_label, LV_TEXT_ALIGN_RIGHT, 0);
    v->seg_count = ui_label_new(v->root, "", ui->fonts->text_xs, C_CHEVRON,
                                368, 598 + EQ_UI_EXTRA);
    lv_obj_set_size(v->seg_count, 96, 22);
    lv_obj_set_style_text_align(v->seg_count, LV_TEXT_ALIGN_RIGHT, 0);

    v->reset_btn = ui_button(v->root, 16, 620 + EQ_UI_EXTRA, 112, 42, TR(STR_EQ_RESET_FLAT),
                             ui->fonts->text_sm, UI_BTN_OUTLINE, pro_reset_cb,
                             ui);
    v->apply_btn = ui_button(v->root, 136, 620 + EQ_UI_EXTRA, 328, 42, TR(STR_APPLY),
                             ui->fonts->text_base, UI_BTN_ACCENT, pro_apply_cb,
                             ui);
    lv_obj_set_style_radius(v->reset_btn, 10, 0);
    lv_obj_set_style_radius(v->apply_btn, 10, 0);

    make_dialog(ui, v, parent);
    make_preamp_dialog(ui, v, parent);
    eq_pro_rebuild_rows(ui);
    return v;
}

static void update_row(EqUI *ui, EqProView *v, int i) {
    EqBandRow *r = &v->row[i];
    const EqBand *b = &ui->st.band[i];
    if (!r->card) return;
    lv_obj_set_style_bg_color(r->dot, b->on ? C_ACCENT : C_TRACK, 0);
    lv_obj_set_style_text_color(r->type, b->on ? C_TEXT : C_DIM, 0);
    char tloc[48];
    lv_label_set_text(r->type, i18n_localize(eq_type_name(b->type), tloc, sizeof(tloc)));
    lv_obj_set_style_border_color(r->card,
                                  i == ui->selected ? C_ACCENT_EDGE : C_LINE,
                                  0);
}

static void update_dialog(EqUI *ui, EqProView *v) {
    EqBandDialog *d = &v->dlg;
    int i = ui->open_band;
    if (i < 0 || i >= EQ_BANDS || !d->card) return;
    const EqBand *b = &ui->st.band[i];

    char title[64], tloc[48];
    const char *tname = i18n_localize(eq_type_name(b->type), tloc, sizeof(tloc));
    snprintf(title, sizeof(title), TR(STR_EQ_BAND_TITLE_FMT), i + 1, tname);
    lv_label_set_text(d->title, title);

    lv_obj_t *tl = lv_obj_get_child(d->type_btn, 0);
    if (tl) lv_label_set_text(tl, tname);

    int fc_v = (int)lround(log(b->fc / 20.0) / log(1000.0) * 1000.0);
    int q_v = (int)lround(log(b->q / 0.1) / log(100.0) * 1000.0);
    int g_v = (int)lround(b->gain * 10.0);
    if (fc_v < 0) fc_v = 0;
    if (fc_v > 1000) fc_v = 1000;
    if (q_v < 0) q_v = 0;
    if (q_v > 1000) q_v = 1000;
    if (g_v < -120) g_v = -120;
    if (g_v > 120) g_v = 120;
    if (lv_slider_get_value(d->fc_slider) != fc_v)
        lv_slider_set_value(d->fc_slider, fc_v, LV_ANIM_OFF);
    if (lv_slider_get_value(d->q_slider) != q_v)
        lv_slider_set_value(d->q_slider, q_v, LV_ANIM_OFF);
    if (lv_slider_get_value(d->g_slider) != g_v)
        lv_slider_set_value(d->g_slider, g_v, LV_ANIM_OFF);

    char hz[24], db[24], qbuf[16], gbuf[40];
    eq_fmt_hz(b->fc, hz, sizeof(hz));
    eq_fmt_db(b->gain, db, sizeof(db));
    snprintf(qbuf, sizeof(qbuf), "%.2f", b->q);
    snprintf(gbuf, sizeof(gbuf), "%s dB", db);
    lv_obj_t *l;
    if ((l = lv_obj_get_child(d->fc_val, 0)) != NULL) lv_label_set_text(l, hz);
    if ((l = lv_obj_get_child(d->q_val, 0)) != NULL) lv_label_set_text(l, qbuf);
    if ((l = lv_obj_get_child(d->g_val, 0)) != NULL) lv_label_set_text(l, gbuf);

    lv_obj_set_state(d->sw, LV_STATE_CHECKED, b->on ? 1 : 0);
    int gain_off = !b->on || b->type == EQ_TYPE_NOTCH || b->type == EQ_TYPE_AP;
    eq_slider_set_disabled(d->g_slider, gain_off);
}

void eq_pro_update(EqUI *ui) {
    if (!ui || !ui->pro) return;
    EqProView *v = ui->pro;
    EqChain chain;
    eq_compute_chain(&ui->st, &chain);

    double pv = ui->st.preamp_auto ? chain.preamp : ui->st.preamp_manual;
    int pv_i = (int)lround(pv * 10.0);
    if (pv_i < -240) pv_i = -240;
    if (pv_i > 0) pv_i = 0;
    char pbuf[24], prow[48];
    snprintf(pbuf, sizeof(pbuf), "%.1f dB", pv);
    snprintf(prow, sizeof(prow), "%s · %s",
             ui->st.preamp_auto ? TR(STR_AUTO) : TR(STR_EQ_MANUAL), pbuf);
    if (v->preamp.state) lv_label_set_text(v->preamp.state, prow);

    lv_obj_set_state(v->pdlg.sw, LV_STATE_CHECKED,
                     ui->st.preamp_auto ? 1 : 0);
    if (lv_slider_get_value(v->pdlg.slider) != pv_i)
        lv_slider_set_value(v->pdlg.slider, pv_i, LV_ANIM_OFF);
    eq_slider_set_disabled(v->pdlg.slider, ui->st.preamp_auto);
    if (v->pdlg.value) {
        lv_obj_set_state(v->pdlg.value, LV_STATE_DISABLED,
                         ui->st.preamp_auto ? 1 : 0);
        lv_obj_set_style_opa(v->pdlg.value,
                             ui->st.preamp_auto ? LV_OPA_50 : LV_OPA_COVER, 0);
    }
    lv_obj_t *pvl = lv_obj_get_child(v->pdlg.value, 0);
    if (pvl) lv_label_set_text(pvl, pbuf);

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

    char peak[64];
    snprintf(peak, sizeof(peak), TR(STR_EQ_PEAK_FMT), chain.peak);
    lv_label_set_text(v->peak_label, peak);
    lv_obj_set_style_text_color(v->peak_label,
                                chain.peak > 0.5 ? C_WARN : C_CHEVRON, 0);
    char cnt[24];
    snprintf(cnt, sizeof(cnt), TR(STR_EQ_BANDS_COUNT_FMT), chain.enabled_count);
    lv_label_set_text(v->seg_count, cnt);

    int disabled = ui->applying || !ui->st.dirty;
    eq_button_set(v->apply_btn, ui->applying ? TR(STR_EQ_APPLYING) : TR(STR_APPLY),
                  disabled, 1);
    eq_button_set(v->reset_btn, TR(STR_EQ_RESET_FLAT), ui->applying, 0);

    for (int i = 0; i < EQ_BANDS; i++) update_row(ui, v, i);
    if (ui->view == EQ_VIEW_PRO && ui->open_band >= 0)
        update_dialog(ui, v);

    if (v->curve) eq_curve_draw(v->curve, &chain);
}

void eq_pro_destroy(EqProView *v) {
    if (!v) return;
    if (v->curve) {
        eq_curve_destroy(v->curve);
        v->curve = NULL;
    }
    if (v->pdlg.shade) {
        lv_obj_delete(v->pdlg.shade);
        v->pdlg.shade = NULL;
    }
    if (v->dlg.shade) {
        lv_obj_delete(v->dlg.shade);
        v->dlg.shade = NULL;
    }
    if (v->root) {
        lv_obj_delete(v->root);
        v->root = NULL;
    }
    free(v);
}
