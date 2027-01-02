/* eq_ui.c - see eq_internal.h and eq.h.
 *
 * The overlay is 480 x UI_CONTENT_H under the global status bar, like settings
 * and the browser.  One header serves both pages; both stay built and one is
 * hidden, so changing page is instant.  Headphones, the number pad and the
 * keyboard are pages of their own on top.
 */
#include "frontends/lvgl/eq/eq_internal.h"
#include "frontends/lvgl/eq/eq_frontend.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_effects.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "shared/pathcfg.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROFILE_W 190
#define PROFILE_H 48
#define APPLY_W   176

/* ------------------------------------------------------------------ */
/* header / lifecycle                                                  */
/* ------------------------------------------------------------------ */

static void eq_close_now(EqUI *ui) {
    ui->visible = 0;
    eq_edit_close(ui);
    (void)eq_pro_close_choice(ui);
    eq_profiles_close(ui);
    ui_set_hidden(ui->overlay, 1);
    LOG_I("eq", "close\n");
    if (ui->hooks.on_close) ui->hooks.on_close(ui->hooks.ctx);
}

static void eq_back_cb(lv_event_t *e) {
    EqUI *ui = (EqUI *)lv_event_get_user_data(e);
    if (eq_pro_close_choice(ui)) return;
    if (ui->view == EQ_VIEW_PRO && ui->from_sound)
        eq_ui_set_view(ui, EQ_VIEW_SIMPLE);
    else
        eq_close_now(ui);
}

static void eq_toast(EqUI *ui, const char *text) {
    if (ui && ui->hooks.on_toast) ui->hooks.on_toast(ui->hooks.ctx, text);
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
    if (eq_profiles_is_open(ui)) eq_profiles_refresh(ui);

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

static void eq_profile_btn_cb(lv_event_t *e) {
    eq_profiles_open((EqUI *)lv_event_get_user_data(e));
}

static void eq_apply_cb(lv_event_t *e) {
    eq_ui_apply((EqUI *)lv_event_get_user_data(e));
}

static void make_header(EqUI *ui) {
    lv_obj_t *bar = ui_obj_new(ui->overlay, 0, 0, UI_SCREEN_W, UI_HEADER_H);
    UiShellParams hp = {
        .title = "", .fonts = ui->fonts, .back_cb = eq_back_cb, .user = ui,
    };
    ui_header(&ui->header, bar, &hp);
    ui->profile_btn = ui_button(bar, UI_SCREEN_W - UI_MARGIN - PROFILE_W,
                                (UI_HEADER_H - PROFILE_H) / 2, PROFILE_W, PROFILE_H,
                                TR(STR_EQ_HEADPHONES), ui->fonts->text_sm,
                                UI_BTN_TONAL, eq_profile_btn_cb, ui);
    lv_obj_t *l = lv_obj_get_child(ui->profile_btn, 0);
    lv_obj_set_ext_click_area(ui->profile_btn, ui_sz((UI_HEADER_H - PROFILE_H) / 2));
    ui_label_dot(l, PROFILE_W - 2 * UI_GAP, 27, LV_TEXT_ALIGN_CENTER);
    lv_obj_center(l);
}

/* What waits for Apply, and the button.  Not there when nothing waits. */
static void make_foot(EqUI *ui) {
    ui->foot = ui_obj_new(ui->body, 0, UI_BODY_H - EQ_FOOT_H, UI_SCREEN_W, EQ_FOOT_H);
    lv_obj_set_style_bg_color(ui->foot, C_BG, 0);
    lv_obj_set_style_bg_opa(ui->foot, LV_OPA_COVER, 0);
    (void)ui_line(ui->foot, 0, 0, UI_SCREEN_W);
    const int x = UI_SCREEN_W - UI_MARGIN - APPLY_W;
    ui->foot_text = ui_label_new(ui->foot, "", ui->fonts->text_sm, C_MUTED, UI_MARGIN,
                                 UI_GAP + (UI_TOUCH - 54) / 2);
    lv_label_set_long_mode(ui->foot_text, LV_LABEL_LONG_DOT);
    lv_obj_set_size(ui->foot_text, x - UI_MARGIN - UI_GAP, 54);
    ui->apply_btn = ui_button(ui->foot, x, UI_GAP, APPLY_W, UI_TOUCH, TR(STR_APPLY),
                              ui->fonts->text_md, UI_BTN_ACCENT, eq_apply_cb, ui);
}

static void update_foot(EqUI *ui) {
    const int none = !ui->demo && (!ui->backend || ui_eq_state(ui->backend) ==
                                                       EQ_BACKEND_UNAVAILABLE);
    const int on = ui->applying || ui->st.dirty || ui->error[0] || none;
    const char *text = ui->applying ? TR(STR_EQ_APPLYING)
                       : ui->error[0] ? ui->error
                       : none ? TR(STR_EQ_HW_UNAVAILABLE) : TR(STR_EQ_UNAPPLIED);
    ui_label_set_if_changed(ui->foot_text, text);
    lv_obj_set_style_text_color(ui->foot_text, ui->error[0] && !ui->applying
                                                   ? C_WARN : C_MUTED, 0);
    lv_obj_align(ui->foot_text, LV_ALIGN_LEFT_MID, UI_MARGIN,
                 ui_text_width(ui->foot_text, text) >
                         ui_sz(UI_SCREEN_W - 2 * UI_MARGIN - APPLY_W - UI_GAP) ? 0 : 13);
    ui_button_set(ui->apply_btn, NULL, UI_BTN_ACCENT,
                  ui->applying || !ui->st.dirty || none);
    if (lv_obj_is_hidden(ui->foot) == !on) return;
    ui_set_hidden(ui->foot, !on);
    const int h = UI_BODY_H - (on ? EQ_FOOT_H : 0);
    lv_obj_set_height(eq_sound_page(ui->sound), h);
    lv_obj_set_height(eq_pro_page(ui->pro), h);
}

lv_obj_t *eq_ui_page(EqUI *ui) {
    lv_obj_t *o = ui_obj_new(ui->body, 0, 0, UI_SCREEN_W, UI_BODY_H);
    lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
    return o;
}

static void show_view(EqUI *ui) {
    const int pro = ui->view == EQ_VIEW_PRO;
    ui_header_set(ui->header.title, ui->header.sub,
                  TR(pro ? STR_EQ_TITLE : STR_EQ_SOUND_TITLE), NULL);
    ui_set_hidden(ui->profile_btn, !pro);
    ui_set_hidden(eq_sound_page(ui->sound), pro);
    ui_set_hidden(eq_pro_page(ui->pro), !pro);
}

EqUI *eq_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                   const EqHooks *hooks) {
    if (!parent || !fonts) return NULL;
    EqUI *ui = calloc(1, sizeof(*ui));
    if (!ui) return NULL;
    ui->fonts = fonts;
    if (hooks) ui->hooks = *hooks;
    eq_state_init(&ui->st);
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
    ui->overlay = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ui->overlay, C_BG, 0);
    lv_obj_set_style_bg_opa(ui->overlay, LV_OPA_COVER, 0);
    lv_obj_add_flag(ui->overlay, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(ui->overlay);

    make_header(ui);
    ui->body = ui_obj_new(ui->overlay, 0, UI_HEADER_H, UI_SCREEN_W, UI_BODY_H);
    ui->sound = eq_sound_create(ui);
    ui->pro = eq_pro_create(ui);
    make_foot(ui);
    ui->profiles = eq_profiles_create(ui, ui->overlay);
    ui->numpad = ui_numpad_create(ui->overlay, fonts);
    ui->textpad = ui_textpad_create(ui->overlay, fonts);
    (void)eq_profile_store_active_load(ui->profile_dir, ui->active_id,
                                       sizeof(ui->active_id), ui->active_name,
                                       sizeof(ui->active_name));
    ui_set_hidden(ui->overlay, 1);
    show_view(ui);
    eq_ui_refresh(ui);
    LOG_I("eq", "create\n");
    return ui;
}

void eq_ui_open(EqUI *ui, int full) {
    if (!ui) return;
    if (!ui->st.dirty && !ui->applying && !ui->demo && ui->backend) {
        EqState loaded;
        if (ui_eq_load_profile(ui->backend, &loaded, NULL, 0) == 0) ui->st = loaded;
    }
    ui->visible = 1;
    ui_set_hidden(ui->overlay, 0);
    lv_obj_move_foreground(ui->overlay);
    if (!ui->demo) {
        ui->from_sound = 0;
        ui->view = full ? EQ_VIEW_PRO : EQ_VIEW_SIMPLE;
        lv_obj_scroll_to_y(eq_sound_page(ui->sound), 0, LV_ANIM_OFF);
        lv_obj_scroll_to_y(eq_pro_page(ui->pro), 0, LV_ANIM_OFF);
    }
    ui_effects_want();
    show_view(ui);
    eq_ui_refresh(ui);
    ui_transition_slide_in(ui->overlay);
    LOG_I("eq", "open view=%d demo=%d\n", (int)ui->view, ui->demo);
}

void eq_ui_close(EqUI *ui) {
    if (!ui || !ui->visible) return;
    eq_close_now(ui);
}

int eq_ui_is_open(const EqUI *ui) {
    return ui && ui->visible;
}

void eq_ui_set_view(EqUI *ui, EqView view) {
    eq_edit_close(ui);
    eq_profiles_close(ui);
    ui->view = view;
    ui->st.view = view;
    show_view(ui);
    eq_ui_refresh(ui);
    ui_transition_slide_in(view == EQ_VIEW_PRO ? eq_pro_page(ui->pro)
                                               : eq_sound_page(ui->sound));
    LOG_I("eq", "view=%d\n", (int)view);
}

void eq_ui_refresh(EqUI *ui) {
    if (!ui || !ui->sound || !ui->pro || !ui->foot) return;
    ui->updating = 1;
    ui_label_set_if_changed(lv_obj_get_child(ui->profile_btn, 0),
                            ui->active_name[0] ? ui->active_name
                                               : TR(STR_EQ_HEADPHONES));
    /* The hidden page is brought up to date when it opens. */
    if (ui->view == EQ_VIEW_PRO) {
        eq_pro_update(ui);
    } else {
        eq_sound_update(ui);
        eq_sound_effects(ui);
    }
    update_foot(ui);
    ui->updating = 0;
}

const char *eq_ui_profile_name(const EqUI *ui) { return ui ? ui->active_name : ""; }

void eq_ui_effects_changed(EqUI *ui) {
    if (ui && ui->visible && ui->view == EQ_VIEW_SIMPLE) eq_sound_effects(ui);
}

void eq_ui_mark_dirty(EqUI *ui) {
    if (!ui) return;
    ui->st.dirty = 1;
    ui->revision++;
    ui->error[0] = 0;
    eq_ui_refresh(ui);
}

void eq_ui_select(EqUI *ui, int tab) {
    if (!ui || tab < 0 || tab > EQ_TAB_PRE || tab == ui->selected) return;
    ui->selected = tab;
    eq_ui_refresh(ui);
}

void eq_ui_curve_drag(EqUI *ui, int band, double fc, double gain) {
    if (!ui || band < 0 || band >= EQ_BANDS) return;
    EqBand *b = &ui->st.band[band];
    gain = round(gain * 10.0) / 10.0;
    b->fc = fc < 20.0 ? 20.0 : fc > 20000.0 ? 20000.0 : fc;
    b->gain = gain < -12.0 ? -12.0 : gain > 12.0 ? 12.0 : gain;
    eq_ui_mark_dirty(ui);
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
    eq_sound_destroy(ui->sound);
    ui->sound = NULL;
    eq_pro_destroy(ui->pro);
    ui->pro = NULL;
    if (ui->overlay) {
        lv_obj_delete(ui->overlay);
        ui->overlay = NULL;
    }
    free(ui);
}
