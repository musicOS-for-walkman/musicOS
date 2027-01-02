/* eq_sound.c - the Sound page: the equalizer's shape with bass, mid and treble,
 * four ready-made shapes and the sound effects.
 *
 * The three sliders are the macro knobs of eq_math.c: they move the gains of
 * the same five bands the Equalizer page shows one by one.
 */
#include "frontends/lvgl/eq/eq_internal.h"
#include "frontends/lvgl/ui/ui_effects.h"
#include "shared/i18n.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct EqSound {
    lv_obj_t *page;
    UiRow eq_row;
    EqCurve *curve;
    UiTune knob[3];
    UiSegmented presets;
    lv_obj_t *effects;               /* everything below the presets */
    lv_obj_t *sw[MF_DSP_MAX_EFFECTS];
    lv_obj_t *sub[MF_DSP_MAX_EFFECTS];
    int count;
    char provider[33];
    int effects_y;
};

lv_obj_t *eq_sound_page(EqSound *v) { return v ? v->page : NULL; }

static void open_eq_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    ui->from_sound = 1;
    eq_ui_set_view(ui, EQ_VIEW_PRO);
}

static void knob_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (ui->updating) return;
    for (int i = 0; i < 3; i++) {
        lv_obj_t *s = ui->sound->knob[i].slider;
        if (s != lv_event_get_target(e)) continue;
        /* Half decibels on the slider; the number pad has the rest. */
        eq_set_knob(&ui->st, i, lv_slider_get_value(s) / 2.0);
        eq_ui_mark_dirty(ui);
        return;
    }
}

static void preset_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    eq_apply_preset(&ui->st, (int)(intptr_t)lv_obj_get_user_data(
                                 lv_event_get_current_target_obj(e)));
    eq_ui_mark_dirty(ui);
}

static void effect_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target(e);
    if (ui->updating) return;
    const int on = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0;
    if (ui_effects_set((int)(intptr_t)lv_obj_get_user_data(sw), on) == 0) return;
    lv_obj_set_state(sw, LV_STATE_CHECKED, on ? 0 : 1);
    if (ui->hooks.on_toast) ui->hooks.on_toast(ui->hooks.ctx, TR(STR_DSP_ERR));
}

static void link_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    const char *page = lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    if (ui->hooks.on_settings) ui->hooks.on_settings(ui->hooks.ctx, page);
}

static int link_row(EqUI *ui, int y, const char *title, const char *page) {
    UiRow r = ui_row(ui->sound->effects, y, ui->fonts,
                     &(UiRowParams){ .title = title, .chevron = 1,
                                     .cb = link_cb, .user = ui });
    lv_obj_set_user_data(r.row, (void *)page);
    return y + r.h;
}

static void build_effects(EqUI *ui, const MfDspProviderView *p) {
    EqSound *v = ui->sound;
    lv_obj_clean(v->effects);
    v->count = p ? p->effect_count : 0;
    snprintf(v->provider, sizeof(v->provider), "%s", p ? p->id : "");
    int y = 0;
    if (v->count > 0)
        y = ui_section_label(v->effects, y, ui->fonts, TR(STR_EQ_EFFECTS));
    for (int i = 0; i < v->count; i++) {
        const MfDspEffectView *ef = &p->effects[i];
        UiRow r = ui_row(v->effects, y, ui->fonts,
                         &(UiRowParams){ .title = ef->title[0] ? ef->title : ef->id,
                                         .sub = " " });
        v->sub[i] = r.sub;
        v->sw[i] = ui_row_switch(&r, 0, effect_cb, ui);
        lv_obj_set_user_data(v->sw[i], (void *)(intptr_t)i);
        y += r.h;
    }
    y += UI_GROUP_GAP;
    if (v->count > 0) y = link_row(ui, y, TR(STR_EQ_EFFECT_SETTINGS), "dsp");
    y = link_row(ui, y, TR(STR_EQ_MORE_SOUND), "sound");
    lv_obj_set_height(v->effects, y + UI_GAP);
}

void eq_sound_effects(EqUI *ui) {
    if (!ui || !ui->sound) return;
    EqSound *v = ui->sound;
    const MfDspProviderView *p = ui_effects_provider();
    if (v->count != (p ? p->effect_count : 0) ||
        strcmp(v->provider, p ? p->id : "") != 0) build_effects(ui, p);
    ui->updating = 1;
    for (int i = 0; p && i < v->count; i++) {
        const MfDspEffectView *ef = &p->effects[i];
        const int on = ui_effects_on(ef);
        const int idle = on && !strcmp(ef->effective_state, "bypassed");
        lv_obj_set_state(v->sw[i], LV_STATE_CHECKED, on);
        ui_label_set_if_changed(v->sub[i],
                                idle ? ui_effects_bypass_text(ef->bypass_reason)
                                : ef->description[0] ? ef->description
                                : TR(on ? STR_DSP_EFF_ACTIVE : STR_DSP_EFF_OFF));
    }
    ui->updating = 0;
}

EqSound *eq_sound_create(EqUI *ui) {
    EqSound *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    ui->sound = v;
    v->page = eq_ui_page(ui);
    int y = 0;
    v->eq_row = ui_row(v->page, y, ui->fonts,
                       &(UiRowParams){ .title = TR(STR_EQ_TITLE), .value = "",
                                       .chevron = 1, .cb = open_eq_cb, .user = ui });
    y += v->eq_row.h;
    v->curve = eq_curve_create(ui, v->page, UI_MARGIN, y, 0);
    y += EQ_CURVE_H;

    static const UiStrId name[3] = { STR_EQ_KNOB_BASS, STR_EQ_KNOB_MID,
                                     STR_EQ_KNOB_TREBLE };
    for (int i = 0; i < 3; i++, y += UI_TUNE_H)
        v->knob[i] = ui_tune(v->page, y, ui->fonts, TR(name[i]), UI_TUNE_NAME,
                             -24, 24, knob_cb, NULL, ui);
    y += UI_GAP;
    const char *preset[EQ_PRESET_COUNT] = {
        TR(STR_EQ_PRESET_FLAT), TR(STR_EQ_PRESET_BASS), TR(STR_EQ_PRESET_VOCAL),
        TR(STR_EQ_PRESET_TREBLE)
    };
    ui_segmented(&v->presets, v->page, UI_MARGIN, y, UI_SCREEN_W - 2 * UI_MARGIN,
                 UI_ROW_S, preset, EQ_PRESET_COUNT, ui->fonts->text_sm, preset_cb, ui);
    y += UI_ROW_S + UI_GAP;
    v->effects = ui_obj_new(v->page, 0, y, UI_SCREEN_W, 0);
    lv_obj_remove_flag(v->effects, LV_OBJ_FLAG_CLICKABLE);
    build_effects(ui, NULL);
    return v;
}

void eq_sound_update(EqUI *ui) {
    EqSound *v = ui->sound;
    if (!v) return;
    EqChain chain;
    eq_compute_chain(&ui->st, &chain);
    ui_label_set_if_changed(v->eq_row.value, ui->active_name[0] ? ui->active_name
                                                                : "");
    for (int i = 0; i < 3; i++) {
        const double db = eq_knob_value(&ui->st, i);
        char text[24];
        eq_db_text(db, text, sizeof(text));
        ui_tune_set(&v->knob[i], (int)lround(db * 2.0), text, 0);
    }
    ui_segmented_select(&v->presets, eq_active_preset(&ui->st));
    eq_curve_draw(v->curve, &ui->st, &chain, -1);
}

void eq_sound_destroy(EqSound *v) {
    if (!v) return;
    eq_curve_destroy(v->curve);
    if (v->page) lv_obj_delete(v->page);
    free(v);
}
