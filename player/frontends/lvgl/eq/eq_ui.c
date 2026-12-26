/* eq_ui.c - see eq_internal.h and eq.h.
 *
 * The overlay is 480x752 under the global status bar, like settings/browser.
 * The header carries the prototype's 通用/专业 segmented switch; the body
 * holds one prebuilt view (both exist, the inactive one is hidden) so switching
 * is instant and edits survive.
 */
#include "frontends/lvgl/eq/eq_internal.h"
#include "frontends/lvgl/eq/eq_frontend.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "shared/pathcfg.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* shared widgets                                                      */
/* ------------------------------------------------------------------ */

lv_obj_t *eq_card(lv_obj_t *parent, int x, int y, int w, int h, int radius,
                  lv_color_t bg, lv_color_t border) {
    lv_obj_t *o = ui_obj_new(parent, x, y, w, h);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, border, 0);
    lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    return o;
}

lv_obj_t *eq_pill(lv_obj_t *parent, int x, int y, int w, int h,
                  const char *text, const lv_font_t *font,
                  lv_event_cb_t cb, void *user) {
    lv_obj_t *pill = ui_obj_new(parent, x, y, w, h);
    lv_obj_add_flag(pill, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(pill);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    ui_style_pressed(pill, C_HOVER);
    if (cb) lv_obj_add_event_cb(pill, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *label = ui_label_new(pill, text, font, C_MUTED, 0, 0);
    lv_obj_center(label);
    return pill;
}

void eq_pill_style(lv_obj_t *pill, int mode) {
    if (!pill) return;
    lv_obj_t *label = lv_obj_get_child(pill, 0);
    if (mode == 1) {
        lv_obj_set_style_bg_color(pill, C_ACCENT, 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(pill, C_ACCENT, 0);
        if (label) lv_obj_set_style_text_color(label, C_BG, 0);
    } else if (mode == 2) {
        lv_obj_set_style_bg_color(pill, C_ACCENT, 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_10, 0);
        lv_obj_set_style_border_color(pill, C_ACCENT_EDGE, 0);
        if (label) lv_obj_set_style_text_color(label, C_ACCENT, 0);
    } else {
        lv_obj_set_style_bg_color(pill, C_PANEL, 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(pill, C_LINE, 0);
        if (label) lv_obj_set_style_text_color(label, C_MUTED, 0);
    }
}

lv_obj_t *eq_switch(lv_obj_t *parent, int x, int y, int checked,
                    lv_event_cb_t cb, void *user) {
    lv_obj_t *sw = lv_switch_create(parent);
    lv_obj_set_pos(sw, x, y);
    lv_obj_set_size(sw, 48, 26);
    lv_obj_set_style_bg_color(sw, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, C_ACCENT, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER,
                            LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, C_TEXT, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_KNOB);
    ui_mark_interactive(sw);
    lv_obj_set_state(sw, LV_STATE_CHECKED, checked);
    if (cb) lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, user);
    return sw;
}

lv_obj_t *eq_slider(lv_obj_t *parent, int x, int y, int w, int min, int max,
                    int value) {
    lv_obj_t *slider = lv_slider_create(parent);
    lv_obj_set_pos(slider, x, y);
    lv_obj_set_size(slider, w, 8);
    lv_obj_set_ext_click_area(slider, ui_sz(12));
    lv_slider_set_range(slider, min, max);
    lv_slider_set_value(slider, value, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(slider, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(slider, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(slider, 4, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, C_ACCENT, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_width(slider, ui_sz(18), LV_PART_KNOB);
    lv_obj_set_style_height(slider, ui_sz(18), LV_PART_KNOB);
    ui_mark_interactive(slider);
    return slider;
}

void eq_slider_set_disabled(lv_obj_t *slider, int disabled) {
    if (!slider) return;
    lv_obj_set_state(slider, LV_STATE_DISABLED, disabled ? 1 : 0);
    lv_obj_set_style_bg_color(slider, disabled ? C_LINE : C_TRACK,
                              LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, disabled ? C_LINE : C_ACCENT,
                              LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, disabled ? C_LINE : C_ACCENT,
                              LV_PART_KNOB);
    lv_obj_set_style_opa(slider, disabled ? LV_OPA_50 : LV_OPA_COVER,
                         LV_PART_KNOB);
}

void eq_button_set(lv_obj_t *btn, const char *text, int disabled, int accent) {
    if (!btn) return;
    lv_obj_t *label = lv_obj_get_child(btn, 0);
    if (label && text) lv_label_set_text(label, text);
    lv_obj_set_state(btn, LV_STATE_DISABLED, disabled ? 1 : 0);
    if (accent) {
        lv_obj_set_style_bg_color(btn, disabled ? C_TRACK : C_ACCENT, 0);
        lv_obj_set_style_border_color(btn, disabled ? C_LINE : C_ACCENT, 0);
        if (label)
            lv_obj_set_style_text_color(label, disabled ? C_DIM : C_BG, 0);
    } else if (label) {
        lv_obj_set_style_text_color(label, disabled ? C_DIM : C_TEXT, 0);
    }
}

/* ------------------------------------------------------------------ */
/* header / lifecycle                                                  */
/* ------------------------------------------------------------------ */

static void eq_close_now(EqUI *ui) {
    if (!ui) return;
    ui->visible = 0;
    eq_edit_close(ui);
    if (ui->profiles) eq_profiles_close(ui);
    if (ui->pro && ui->open_band >= 0) eq_pro_close_dialog(ui);
    if (ui->pro && eq_pro_preamp_dialog_open(ui)) eq_pro_close_preamp_dialog(ui);
    ui_set_hidden(ui->overlay, 1);
    LOG_I("eq", "close\n");
    if (ui->hooks.on_close) ui->hooks.on_close(ui->hooks.ctx);
}

static void eq_back_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui) return;
    /* Layered input surfaces close before the dialog/page underneath. */
    if (eq_edit_is_open(ui)) {
        eq_edit_close(ui);
        return;
    }
    if (ui->textpad && ui_textpad_is_open(ui->textpad)) {
        ui_textpad_close(ui->textpad);
        return;
    }
    if (eq_profiles_confirm_open(ui)) {
        eq_profiles_close_confirm(ui);
        return;
    }
    if (eq_profiles_is_open(ui)) {
        eq_profiles_close(ui);
        return;
    }
    if (eq_pro_dialog_open(ui)) {
        eq_pro_close_dialog(ui);
        return;
    }
    if (eq_pro_preamp_dialog_open(ui)) {
        eq_pro_close_preamp_dialog(ui);
        return;
    }
    eq_close_now(ui);
}

static void eq_toast(EqUI *ui, const char *text) {
    if (ui && ui->hooks.on_toast) ui->hooks.on_toast(ui->hooks.ctx, text);
}

static void eq_view_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (!ui) return;
    int view = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    eq_ui_set_view(ui, view ? EQ_VIEW_PRO : EQ_VIEW_SIMPLE);
}

/* Same rule as the boot service: no band gain and no manual preamp. */
static int eq_state_is_flat_ui(const EqState *st) {
    if (!st) return 1;
    if (!st->preamp_auto && fabs(st->preamp_manual) > 0.01) return 0;
    for (int i = 0; i < EQ_BANDS; i++)
        if (st->band[i].on && fabs(st->band[i].gain) > 0.01) return 0;
    return 1;
}

static void eq_apply_poll_cb(lv_timer_t *t) {
    EqUI *ui = (EqUI *)lv_timer_get_user_data(t);
    if (!ui || !ui->backend) return;
    int ok = 0;
    char msg[192] = "";
    if (!ui_eq_poll(ui->backend, &ok, msg, sizeof(msg))) return;

    ui->applying = 0;
    int unchanged = ui->revision == ui->apply_revision;
    double actual_comp = 0.0;
    char save_warn[192] = "";
    if (ok) {
        if (ui->hooks.on_compensation)
            actual_comp = ui->hooks.on_compensation(ui->hooks.ctx,
                                                    ui->pending_comp_db);
        ui->applied_comp_db = actual_comp;
        if (unchanged) ui->st.dirty = 0;
        ui->error[0] = 0;
        if (unchanged && ui->active_id[0]) {
            char perr[160] = "";
            if (eq_profile_store_update(&ui->st, ui->profile_dir,
                                        ui->active_id, perr,
                                        sizeof(perr)) != 0) {
                char ploc[160];
                snprintf(save_warn, sizeof(save_warn),
                         TR(STR_EQ_APPLIED_UNSAVED_FMT),
                         perr[0] ? i18n_localize(perr, ploc, sizeof(ploc))
                                 : TR(STR_EQ_WRITE_FAILED));
            }
        }
    } else {
        snprintf(ui->error, sizeof(ui->error), "%s",
                 msg[0] ? msg : TR(STR_EQ_APPLY_FAILED));
    }
    lv_timer_delete(t);
    ui->apply_poll = NULL;
    eq_ui_refresh(ui);

    int quiet = ui->apply_quiet;
    ui->apply_quiet = 0;
    if (!ok) {
        eq_toast(ui, ui->error);
    } else if (quiet) {
        /* Automatic clock-family re-apply: no toast, it is not a user action. */
    } else if (unchanged) {
        char toast[192];
        if (actual_comp > 0.05) {
            if (actual_comp + 0.05 < ui->pending_comp_db)
                snprintf(toast, sizeof(toast),
                         TR(STR_EQ_APPLIED_COMP_CAP_FMT), actual_comp);
            else
                snprintf(toast, sizeof(toast),
                         TR(STR_EQ_APPLIED_COMP_FMT), actual_comp);
        } else {
            snprintf(toast, sizeof(toast), "%s", msg[0] ? msg : TR(STR_EQ_APPLIED));
        }
        eq_toast(ui, save_warn[0] ? save_warn : toast);
    } else {
        eq_toast(ui, TR(STR_EQ_APPLIED_STALE_WARN));
    }
}

/* Adopt the output clock family (AUD-02).  The tone clock is fixed, so the
 * coefficients must be recomputed when the stream moves between the 44.1 kHz
 * and 48 kHz families; a flat curve sounds identical either way and only needs
 * the stored state updated. */
void eq_ui_note_family(EqUI *ui, int family) {
    if (!ui) return;
    EqFamily fam = family == EQ_FAMILY_48K ? EQ_FAMILY_48K : EQ_FAMILY_44K1;
    if (ui->st.family == fam) return;
    ui->st.family = fam;
    eq_ui_refresh(ui);
}

void eq_ui_set_family(EqUI *ui, int family) {
    if (!ui) return;
    EqFamily fam = family == EQ_FAMILY_48K ? EQ_FAMILY_48K : EQ_FAMILY_44K1;
    if (ui->st.family == fam) return;
    ui->st.family = fam;
    if (ui->st.dirty || ui->applying) {
        /* Pending edits own the next apply; refresh the readout only.  While an
         * apply is in flight the stale-result check compares revisions, so the
         * new state needs a revision bump or the worker clears the dirty mark
         * it just set (P1-01). */
        ui->st.dirty = 1;
        if (ui->applying) ui->revision++;
        eq_ui_refresh(ui);
        return;
    }
    if (eq_state_is_flat_ui(&ui->st)) {
        eq_ui_refresh(ui);
        return;
    }
    LOG_I("eq", "page adopts %s family\n",
          fam == EQ_FAMILY_48K ? "48k" : "44.1k");
    ui->apply_quiet = 1;
    eq_ui_apply(ui);
}

void eq_ui_apply(EqUI *ui) {
    if (!ui || ui->applying) return;
    EqChain chain;
    eq_compute_chain(&ui->st, &chain);
    char why[160];
    const char *err = eq_validate(&ui->st, &chain, why, sizeof(why));
    if (err) {
        i18n_localize(err, ui->error, sizeof(ui->error));
        eq_toast(ui, ui->error);
        eq_ui_refresh(ui);
        return;
    }
    if (!ui->backend || !ui_eq_available(ui->backend)) {
        snprintf(ui->error, sizeof(ui->error), "%s",
                 ui->backend ? ui_eq_message(ui->backend)
                             : TR(STR_EQ_BACKEND_UNAVAILABLE));
        eq_toast(ui, ui->error);
        eq_ui_refresh(ui);
        return;
    }
    if (!ui->backend_started) {
        if (ui_eq_start(ui->backend) != 0) {
            snprintf(ui->error, sizeof(ui->error), "%s", TR(STR_EQ_ERR_START_THREAD));
            eq_toast(ui, ui->error);
            eq_ui_refresh(ui);
            return;
        }
        ui->backend_started = 1;
    }
    ui->error[0] = 0;
    ui->applying = 1;
    ui->apply_quiet = 0;
    ui->apply_revision = ui->revision;
    /* Manual preamp is an explicit level choice; only auto preamp gets
     * loudness compensation. */
    ui->pending_comp_db = ui->st.preamp_auto ? -chain.preamp : 0.0;
    if (ui->pending_comp_db < 0.0) ui->pending_comp_db = 0.0;
    if (ui_eq_submit(ui->backend, &ui->st) != 0) {
        ui->applying = 0;
        snprintf(ui->error, sizeof(ui->error), "%s", TR(STR_EQ_ERR_SUBMIT_APPLY));
        eq_toast(ui, ui->error);
        eq_ui_refresh(ui);
        return;
    }
    eq_ui_refresh(ui);
    if (!ui->apply_poll)
        ui->apply_poll = lv_timer_create(eq_apply_poll_cb, 50, ui);
    if (!ui->apply_poll) {
        /* No LVGL timer means no result path; discard the queued job instead
         * of writing the codec silently. */
        ui_eq_stop(ui->backend);
        ui->backend_started = 0;
        ui->applying = 0;
        snprintf(ui->error, sizeof(ui->error), "%s", TR(STR_EQ_ERR_POLL_TIMER));
        eq_toast(ui, ui->error);
        eq_ui_refresh(ui);
    }
}

static void seg_init(EqUI *ui, lv_obj_t *parent) {
    ui->seg = ui_obj_new(parent, 306, 22, 160, 40);
    lv_obj_set_style_bg_color(ui->seg, C_PANEL, 0);
    lv_obj_set_style_bg_opa(ui->seg, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui->seg, 1, 0);
    lv_obj_set_style_border_color(ui->seg, C_LINE, 0);
    lv_obj_set_style_radius(ui->seg, LV_RADIUS_CIRCLE, 0);
    for (int i = 0; i < 2; i++) {
        ui->seg_btn[i] = eq_pill(ui->seg, i == 0 ? 2 : 80, 3, 76, 34,
                                 i == 0 ? TR(STR_EQ_VIEW_SIMPLE) : TR(STR_EQ_VIEW_PRO),
                                 ui->fonts->text_sm, eq_view_cb, ui);
        lv_obj_set_user_data(ui->seg_btn[i], (void *)(intptr_t)i);
    }
}

static void eq_profile_btn_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (ui) eq_profiles_open(ui);
}

void eq_profile_header_update(EqUI *ui) {
    if (!ui || !ui->profile_label) return;
    char text[80];
    if (ui->active_name[0]) {
        snprintf(text, sizeof(text), "%s%s", ui->active_name,
                 ui->st.dirty ? " *" : "");
    } else {
        snprintf(text, sizeof(text), "%s", TR(STR_EQ_UNSAVED));
    }
    ui_label_set_if_changed(ui->profile_label, text);
    lv_color_t color = !ui->active_name[0]
                           ? C_MUTED
                           : (ui->st.dirty ? C_ACCENT : C_TEXT);
    lv_obj_set_style_text_color(ui->profile_label, color, 0);
}

EqUI *eq_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                   const EqHooks *hooks) {
    if (!parent || !fonts) return NULL;
    EqUI *ui = calloc(1, sizeof(*ui));
    if (!ui) return NULL;
    ui->fonts = fonts;
    if (hooks) ui->hooks = *hooks;
    eq_state_init(&ui->st);
    ui->open_band = -1;
    ui->selected = 0;
    ui->edit_field = -1;
    ui->edit_band = -1;

    ui->backend = ui_eq_create(NULL);
    if (ui->backend) {
        char perr[160] = "";
        (void)ui_eq_load_profile(ui->backend, &ui->st, perr, sizeof(perr));
        if (ui->hooks.apply_gate)
            ui_eq_set_gate(ui->backend, ui->hooks.apply_gate,
                                ui->hooks.ctx);
        if (ui_eq_start(ui->backend) == 0) ui->backend_started = 1;
    }
    const char *eqdir = ui_eq_dir(ui->backend);
    if (eqdir && eqdir[0])
        snprintf(ui->profile_dir, sizeof(ui->profile_dir), "%s", eqdir);
    else
        snprintf(ui->profile_dir, sizeof(ui->profile_dir), "%s/eq",
                 music_config_dir());
    ui->view = ui->st.view == EQ_VIEW_PRO ? EQ_VIEW_PRO : EQ_VIEW_SIMPLE;

    ui->overlay = ui_obj_new(parent, 0, 0, EQ_UI_W, EQ_UI_H);
    lv_obj_set_style_bg_color(ui->overlay, C_BG, 0);
    lv_obj_set_style_bg_opa(ui->overlay, LV_OPA_COVER, 0);
    lv_obj_add_flag(ui->overlay, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(ui->overlay);

    ui->header = ui_obj_new(ui->overlay, 0, 0, EQ_UI_W, UI_HEADER_H);
    lv_obj_set_style_bg_color(ui->header, C_BG, 0);
    lv_obj_set_style_bg_opa(ui->header, LV_OPA_COVER, 0);

    lv_obj_t *back = ui_obj_new(ui->header, 6, 18, UI_HIT, UI_HIT);
    lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(back);
    lv_obj_set_style_radius(back, LV_RADIUS_CIRCLE, 0);
    ui_style_pressed(back, C_HOVER);
    lv_obj_add_event_cb(back, eq_back_cb, LV_EVENT_CLICKED, ui);
    lv_obj_t *back_label = ui_label_new(back, LV_SYMBOL_LEFT,
                                        ui->fonts->icon_xl, C_MUTED, 0, 0);
    lv_obj_center(back_label);

    ui->title = ui_label_new(ui->header, TR(STR_EQ_TITLE), ui->fonts->text_lg,
                             C_STRONG, 60, 22);
    ui_label_dot(ui->title, 80, 34, LV_TEXT_ALIGN_LEFT);

    ui->profile_btn = ui_obj_new(ui->header, 146, 22, 148, 40);
    lv_obj_add_flag(ui->profile_btn, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(ui->profile_btn);
    lv_obj_set_style_bg_color(ui->profile_btn, C_PANEL, 0);
    lv_obj_set_style_bg_opa(ui->profile_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ui->profile_btn, 1, 0);
    lv_obj_set_style_border_color(ui->profile_btn, C_LINE, 0);
    lv_obj_set_style_border_opa(ui->profile_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ui->profile_btn, LV_RADIUS_CIRCLE, 0);
    ui_style_pressed(ui->profile_btn, C_HOVER);
    lv_obj_add_event_cb(ui->profile_btn, eq_profile_btn_cb, LV_EVENT_CLICKED,
                        ui);
    ui->profile_label = ui_label_new(ui->profile_btn, TR(STR_EQ_UNSAVED),
                                     ui->fonts->text_sm, C_MUTED, 13, 9);
    lv_obj_set_size(ui->profile_label, 108, 24);
    ui_label_dot(ui->profile_label, 108, 24, LV_TEXT_ALIGN_LEFT);
    ui_label_new(ui->profile_btn, LV_SYMBOL_DOWN, ui_icon(14), C_CHEVRON,
                 124, 11);
    seg_init(ui, ui->header);

    lv_obj_t *line = ui_obj_new(ui->header, 0, UI_HEADER_H - 1, EQ_UI_W, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);

    ui->body = ui_obj_new(ui->overlay, 0, UI_HEADER_H, EQ_UI_W, UI_BODY_H);
    lv_obj_set_style_bg_opa(ui->body, LV_OPA_TRANSP, 0);

    ui->simple = eq_simple_create(ui, ui->body);
    ui->pro = eq_pro_create(ui, ui->body);
    ui->numpad = ui_numpad_create(ui->body, fonts);
    ui->textpad = ui_textpad_create(ui->body, fonts);
    ui->profiles = eq_profiles_create(ui, ui->body);
    eq_simple_show(ui->simple, ui->view == EQ_VIEW_SIMPLE);
    eq_pro_show(ui->pro, ui->view == EQ_VIEW_PRO);
    (void)eq_profile_store_active_load(ui->profile_dir, ui->active_id,
                                       sizeof(ui->active_id), ui->active_name,
                                       sizeof(ui->active_name));
    ui_set_hidden(ui->overlay, 1);
    eq_ui_refresh(ui);
    LOG_I("eq", "create\n");
    return ui;
}

void eq_ui_open(EqUI *ui) {
    if (!ui) return;
    if (!ui->st.dirty && !ui->applying && !ui->demo && ui->backend) {
        EqState loaded;
        if (ui_eq_load_profile(ui->backend, &loaded, NULL, 0) == 0) {
            EqView cur_view = ui->view;
            ui->st = loaded;
            ui->st.view = cur_view;
        }
    }
    ui->visible = 1;
    ui_set_hidden(ui->overlay, 0);
    lv_obj_move_foreground(ui->overlay);
    int layered = eq_edit_is_open(ui) || eq_profiles_is_open(ui) ||
                  (ui->textpad && ui_textpad_is_open(ui->textpad)) ||
                  eq_profiles_confirm_open(ui);
    if (!layered && ui->view == EQ_VIEW_PRO && ui->pro && ui->open_band >= 0)
        eq_pro_open_dialog(ui, ui->open_band);
    else
        eq_ui_refresh(ui);
    ui_transition_slide_in(ui->overlay);
    LOG_I("eq", "open view=%d demo=%d\n", (int)ui->st.view, ui->demo);
}

void eq_ui_close(EqUI *ui) {
    if (!ui || !ui->visible) return;
    eq_close_now(ui);
}

int eq_ui_is_open(const EqUI *ui) {
    return ui && ui->visible;
}

void eq_ui_set_view(EqUI *ui, EqView view) {
    if (!ui) return;
    eq_edit_close(ui);
    if (ui->profiles) eq_profiles_close(ui);
    ui->view = view == EQ_VIEW_PRO ? EQ_VIEW_PRO : EQ_VIEW_SIMPLE;
    ui->st.view = ui->view;
    eq_simple_show(ui->simple, ui->view == EQ_VIEW_SIMPLE);
    eq_pro_show(ui->pro, ui->view == EQ_VIEW_PRO);
    eq_ui_refresh(ui);
    LOG_I("eq", "view=%d\n", (int)ui->view);
}

const char *eq_apply_label(const EqUI *ui) {
    if (!ui || ui->demo) return TR(STR_EQ_APPLIED_PREVIEW);
    if (!ui->backend) return TR(STR_EQ_HW_UNAVAILABLE);
    switch (ui_eq_state(ui->backend)) {
        case EQ_BACKEND_APPLIED: return ui_eq_message(ui->backend);
        case EQ_BACKEND_UNAVAILABLE: return TR(STR_EQ_HW_UNAVAILABLE);
        case EQ_BACKEND_ERROR: return TR(STR_EQ_APPLY_FAILED);
        case EQ_BACKEND_READY:
        default: return TR(STR_EQ_HW_READY);
    }
}

void eq_ui_refresh(EqUI *ui) {
    if (!ui) return;
    eq_profile_header_update(ui);
    ui->updating = 1;
    for (int i = 0; i < 2; i++) {
        if (!ui->seg_btn[i]) continue;
        eq_pill_style(ui->seg_btn[i], i == (int)ui->view ? 1 : 0);
    }
    eq_simple_update(ui);
    eq_pro_update(ui);
    ui->updating = 0;
}

void eq_ui_mark_dirty(EqUI *ui) {
    if (!ui) return;
    ui->st.dirty = 1;
    ui->revision++;
    ui->error[0] = 0;
    eq_ui_refresh(ui);
}

void eq_ui_curve_press(EqUI *ui, int index) {
    if (!ui || index < 0 || index >= EQ_BANDS) return;
    eq_pro_open_dialog(ui, index);
}

void eq_ui_curve_drag(EqUI *ui, int index, double fc, double gain) {
    if (!ui || index < 0 || index >= EQ_BANDS) return;
    if (fc < 20.0) fc = 20.0;
    if (fc > 20000.0) fc = 20000.0;
    if (gain < -12.0) gain = -12.0;
    if (gain > 12.0) gain = 12.0;
    ui->st.band[index].fc = fc;
    ui->st.band[index].gain = gain;
    eq_ui_mark_dirty(ui);
}

void eq_ui_curve_release(EqUI *ui) {
    if (!ui) return;
    eq_ui_refresh(ui);
}

/* ------------------------------------------------------------------ */
/* deterministic dump states                                           */
/* ------------------------------------------------------------------ */

void eq_ui_debug(EqUI *ui, const char *state) {
    if (!ui) return;
    const char *s = state ? state : "eq";
    eq_edit_close(ui);
    if (ui->profiles) {
        eq_profiles_close_confirm(ui);
        eq_profiles_close(ui);
    }
    eq_state_demo(&ui->st);
    ui->st.dirty = 1;
    ui->demo = 1;
    ui->view = EQ_VIEW_SIMPLE;
    ui->open_band = -1;
    ui->selected = 0;
    ui->edit_field = -1;
    ui->edit_band = -1;
    int show_preamp = 0;
    int show_numpad = 0;
    int show_profiles = 0;
    int profile_empty = 0;
    int profile_name = 0;
    int profile_delete = 0;

    if (!strcmp(s, "eq-pro") || !strcmp(s, "eq-pro-detail") ||
        !strcmp(s, "eq-pro-preamp") || !strcmp(s, "eq-pro-numpad") ||
        !strcmp(s, "eq-pro-preamp-numpad")) {
        ui->view = EQ_VIEW_PRO;
        if (!strcmp(s, "eq-pro-detail")) {
            ui->open_band = 2;
            ui->selected = 2;
        } else if (!strcmp(s, "eq-pro-preamp")) {
            show_preamp = 1;
        } else if (!strcmp(s, "eq-pro-numpad")) {
            ui->open_band = 2;
            ui->selected = 2;
            show_numpad = 1;
        } else if (!strcmp(s, "eq-pro-preamp-numpad")) {
            show_preamp = 1;
            show_numpad = 2;
        }
    } else if (!strncmp(s, "eq-profile", 10)) {
        ui->view = EQ_VIEW_PRO;
        show_profiles = 1;
        profile_empty = !strcmp(s, "eq-profiles-empty");
        profile_name = !strcmp(s, "eq-profile-name");
        profile_delete = !strcmp(s, "eq-profile-delete");
    }

    ui->st.view = ui->view;
    if (ui->simple) eq_simple_show(ui->simple, ui->view == EQ_VIEW_SIMPLE);
    if (ui->pro) {
        eq_pro_show(ui->pro, ui->view == EQ_VIEW_PRO);
        if (ui->view == EQ_VIEW_PRO) {
            if (show_preamp)
                eq_pro_open_preamp_dialog(ui);
            else if (ui->open_band >= 0)
                eq_pro_open_dialog(ui, ui->open_band);
        }
    }
    if (show_numpad == 1)
        eq_edit_open_num(ui, EQ_NUM_FC, 2);
    else if (show_numpad == 2)
        eq_edit_open_num(ui, EQ_NUM_PREAMP, -1);
    if (show_profiles) {
        eq_profiles_demo(ui, profile_empty);
        eq_profiles_open(ui);
        if (profile_name)
            eq_profiles_open_save_as(ui);
        else if (profile_delete)
            eq_profiles_open_delete_demo(ui);
        if (!profile_name) ui->st.dirty = 0;
    }
    eq_ui_refresh(ui);
}

void eq_ui_destroy(EqUI *ui) {
    if (!ui) return;
    if (ui->hooks.on_compensation && ui->applied_comp_db > 0.0)
        (void)ui->hooks.on_compensation(ui->hooks.ctx, 0.0);
    if (ui->apply_poll) {
        lv_timer_delete(ui->apply_poll);
        ui->apply_poll = NULL;
    }
    if (ui->backend) {
        ui_eq_stop(ui->backend);
        ui_eq_destroy(ui->backend);
        ui->backend = NULL;
        ui->backend_started = 0;
    }
    eq_profiles_destroy(ui);
    ui_numpad_destroy(ui->numpad);
    ui->numpad = NULL;
    ui_textpad_destroy(ui->textpad);
    ui->textpad = NULL;
    eq_simple_destroy(ui->simple);
    ui->simple = NULL;
    eq_pro_destroy(ui->pro);
    ui->pro = NULL;
    if (ui->overlay) {
        lv_obj_delete(ui->overlay);
        ui->overlay = NULL;
    }
    free(ui);
}
