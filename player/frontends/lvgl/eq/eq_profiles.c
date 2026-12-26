/* eq_profiles.c - per-headphone profile sheet.
 *
 * current.conf remains the last applied working state.  This sheet manages the
 * named snapshots under profiles/ and remembers the selected one in
 * active.conf.  Selecting a profile loads it into the editor and immediately
 * submits it, because swapping headphones is the whole point of the feature.
 *
 * The text keyboard is generic (ui/ui_input.c); this file owns the names,
 * duplicate checks and the destructive confirm sheet.
 */
#include "frontends/lvgl/eq/eq_internal.h"
#include "shared/i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PF_ROW_H 64
#define PF_ROW_GAP 8
#define PF_MARGIN 16

struct EqProfiles {
    EqUI *ui;
    lv_obj_t *shade;
    lv_obj_t *card;
    lv_obj_t *title;
    lv_obj_t *list;
    lv_obj_t *save_btn;

    lv_obj_t *confirm_shade;
    lv_obj_t *confirm_card;
    lv_obj_t *confirm_title;
    lv_obj_t *confirm_msg;
    lv_obj_t *confirm_ok;

    EqProfileInfo items[EQ_PROFILE_MAX];
    int count;
    int demo;

    int confirm_action;   /* 0 none, 1 load, 2 delete */
    int confirm_index;
    int text_action;      /* 1 save as, 2 rename */
    int text_index;
};

static void pf_rebuild(EqProfiles *pf);
static void pf_reload(EqProfiles *pf);
static int eq_profiles_name_confirm(void *ctx, const char *text, char *err,
                                    size_t errn);
static void eq_profiles_apply_confirm(EqProfiles *pf);

static void pf_toast(EqUI *ui, const char *text) {
    if (ui && ui->hooks.on_toast) ui->hooks.on_toast(ui->hooks.ctx, text);
}

static void pf_load_demo(EqProfiles *pf, int empty) {
    pf->demo = 1;
    pf->count = 0;
    if (empty) {
        pf->ui->active_id[0] = 0;
        pf->ui->active_name[0] = 0;
        return;
    }
    static const struct {
        const char *id;
        const char *name;
        int enabled;
    } fixture[] = {
        {"p0001", "HD 600", 5},
        {"p0002", "WF-1000XM5", 4},
        {"p0003", "IE 900 (4.4)", 3},
    };
    for (size_t i = 0; i < sizeof(fixture) / sizeof(fixture[0]); i++) {
        EqProfileInfo *pi = &pf->items[pf->count++];
        snprintf(pi->id, sizeof(pi->id), "%s", fixture[i].id);
        snprintf(pi->name, sizeof(pi->name), "%s", fixture[i].name);
        pi->enabled = fixture[i].enabled;
    }
    snprintf(pf->ui->active_id, sizeof(pf->ui->active_id), "p0001");
    snprintf(pf->ui->active_name, sizeof(pf->ui->active_name), "HD 600");
}

void eq_profiles_demo(EqUI *ui, int empty) {
    if (ui && ui->profiles) pf_load_demo(ui->profiles, empty);
}

static void pf_reload(EqProfiles *pf) {
    EqUI *ui = pf->ui;
    if (pf->demo) return;
    char err[160] = "";
    int count = 0;
    if (eq_profile_store_list(ui->profile_dir, pf->items, EQ_PROFILE_MAX,
                              &count, err, sizeof(err)) != 0) {
        char loc[160];
        pf->count = 0;
        pf_toast(ui, err[0] ? i18n_localize(err, loc, sizeof(loc))
                            : TR(STR_EQ_PROF_READ_ERR));
        return;
    }
    pf->count = count;
}

static void pf_row_clicked(lv_event_t *e);

static lv_obj_t *pf_icon_btn(lv_obj_t *row, int x, const char *symbol,
                             lv_event_cb_t cb, void *user, int index) {
    lv_obj_t *b = ui_obj_new(row, x, 10, 44, 44);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(b);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    ui_style_pressed(b, C_HOVER);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    lv_obj_set_user_data(b, (void *)(intptr_t)index);
    lv_obj_t *l = ui_label_new(b, symbol, ui_icon(16), C_CHEVRON, 0, 0);
    lv_obj_center(l);
    return b;
}

static void pf_edit_clicked(lv_event_t *e) {
    lv_event_stop_bubbling(e);
    EqProfiles *pf = (EqProfiles *)lv_event_get_user_data(e);
    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    if (!pf || idx < 0 || idx >= pf->count) return;
    if (pf->demo) {
        pf_toast(pf->ui, TR(STR_EQ_PROF_DEMO_NOWRITE));
        return;
    }
    pf->text_action = 2;
    pf->text_index = idx;
    char title[96], initial[EQ_PROFILE_NAME_MAX + 1];
    snprintf(title, sizeof(title), TR(STR_EQ_PROF_RENAME_FMT), pf->items[idx].name);
    snprintf(initial, sizeof(initial), "%s", pf->items[idx].name);
    UiTextPadConfig cfg = {
        .title = title,
        .placeholder = TR(STR_EQ_PROF_NAME_PH),
        .initial = initial,
        .max_len = EQ_PROFILE_NAME_MAX,
        .on_confirm = NULL, /* filled below */
        .ctx = pf,
    };
    cfg.on_confirm = eq_profiles_name_confirm;
    ui_textpad_open(pf->ui->textpad, &cfg);
}

static void pf_delete_clicked(lv_event_t *e) {
    lv_event_stop_bubbling(e);
    EqProfiles *pf = (EqProfiles *)lv_event_get_user_data(e);
    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    if (!pf || idx < 0 || idx >= pf->count) return;
    pf->confirm_action = 2;
    pf->confirm_index = idx;
    char msg[192];
    snprintf(msg, sizeof(msg), TR(STR_EQ_PROF_DEL_CONFIRM_FMT),
             pf->items[idx].name);
    lv_label_set_text(pf->confirm_msg, msg);
    lv_label_set_text(pf->confirm_title, TR(STR_EQ_PROF_DEL_TITLE));
    eq_button_set(pf->confirm_ok, TR(STR_DELETE), 0, 1);
    lv_obj_set_style_bg_color(pf->confirm_ok, C_WARN, 0);
    lv_obj_set_style_border_color(pf->confirm_ok, C_WARN, 0);
    ui_set_hidden(pf->confirm_shade, 0);
    lv_obj_move_foreground(pf->confirm_shade);
}

static void pf_row_clicked(lv_event_t *e) {
    EqProfiles *pf = (EqProfiles *)lv_event_get_user_data(e);
    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    if (!pf || idx < 0 || idx >= pf->count) return;
    EqUI *ui = pf->ui;
    if (pf->demo) {
        snprintf(ui->active_id, sizeof(ui->active_id), "%s", pf->items[idx].id);
        snprintf(ui->active_name, sizeof(ui->active_name), "%s",
                 pf->items[idx].name);
        eq_profile_header_update(ui);
        pf_toast(ui, TR(STR_EQ_PROF_DEMO_SELECTED));
        return;
    }
    if (ui->applying) {
        pf_toast(ui, TR(STR_EQ_PROF_APPLYING_WAIT));
        return;
    }
    if (ui->st.dirty) {
        pf->confirm_action = 1;
        pf->confirm_index = idx;
        char msg[192];
        snprintf(msg, sizeof(msg),
                 TR(STR_EQ_PROF_LOAD_CONFIRM_FMT), pf->items[idx].name);
        lv_label_set_text(pf->confirm_msg, msg);
        lv_label_set_text(pf->confirm_title, TR(STR_EQ_PROF_LOAD_TITLE));
        eq_button_set(pf->confirm_ok, TR(STR_EQ_PROF_LOAD_BTN), 0, 1);
        lv_obj_set_style_bg_color(pf->confirm_ok, C_ACCENT, 0);
        lv_obj_set_style_border_color(pf->confirm_ok, C_ACCENT, 0);
        ui_set_hidden(pf->confirm_shade, 0);
        lv_obj_move_foreground(pf->confirm_shade);
        return;
    }
    pf->confirm_action = 1;
    pf->confirm_index = idx;
    /* No unsaved edits: load immediately. */
    eq_profiles_apply_confirm(pf);
}

static void pf_rebuild(EqProfiles *pf) {
    lv_obj_clean(pf->list);
    if (pf->count == 0) {
        lv_obj_t *empty = ui_label_new(pf->list, TR(STR_EQ_PROF_EMPTY),
                                       pf->ui->fonts->text_base, C_MUTED,
                                       PF_MARGIN, 108);
        lv_obj_set_width(empty, UI_SCREEN_W - 100);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    int row_w = UI_SCREEN_W - 56;
    for (int i = 0; i < pf->count; i++) {
        EqProfileInfo *pi = &pf->items[i];
        lv_obj_t *row = eq_card(pf->list, 0, i * (PF_ROW_H + PF_ROW_GAP),
                                row_w, PF_ROW_H, 12, C_PANEL,
                                !strcmp(pi->id, pf->ui->active_id)
                                    ? C_ACCENT_EDGE
                                    : C_LINE);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        ui_mark_interactive(row);
        ui_style_pressed(row, C_HOVER);
        lv_obj_set_user_data(row, (void *)(intptr_t)i);
        lv_obj_add_event_cb(row, pf_row_clicked, LV_EVENT_CLICKED, pf);

        lv_obj_t *name = ui_label_new(row, pi->name, pf->ui->fonts->text_base,
                                      C_TEXT, 14, 7);
        lv_obj_set_size(name, row_w - 146, 25);
        ui_label_dot(name, row_w - 146, 25, LV_TEXT_ALIGN_LEFT);

        char sub[64];
        snprintf(sub, sizeof(sub), TR(STR_EQ_PROF_BANDS_FMT), pi->enabled,
                 !strcmp(pi->id, pf->ui->active_id) ? TR(STR_EQ_PROF_ACTIVE_SUFFIX) : "");
        ui_label_new(row, sub, pf->ui->fonts->text_xs, C_DIM, 14, 35);

        pf_icon_btn(row, row_w - 114, LV_SYMBOL_EDIT, pf_edit_clicked, pf, i);
        pf_icon_btn(row, row_w - 64, LV_SYMBOL_TRASH, pf_delete_clicked, pf, i);
    }
}

static void pf_confirm_close_cb(lv_event_t *e) {
    EqProfiles *pf = (EqProfiles *)lv_event_get_user_data(e);
    if (pf) ui_set_hidden(pf->confirm_shade, 1);
}

static void pf_confirm_shade_cb(lv_event_t *e) {
    EqProfiles *pf = (EqProfiles *)lv_event_get_user_data(e);
    if (!pf || lv_event_get_target(e) != pf->confirm_shade) return;
    ui_set_hidden(pf->confirm_shade, 1);
}

static void eq_profiles_apply_confirm(EqProfiles *pf) {
    if (!pf) return;
    EqUI *ui = pf->ui;
    int idx = pf->confirm_index;
    if (idx < 0 || idx >= pf->count) return;
    int action = pf->confirm_action;
    pf->confirm_action = 0;
    ui_set_hidden(pf->confirm_shade, 1);

    if (action == 2) {
        char name[EQ_PROFILE_NAME_MAX + 1];
        char id[16];
        snprintf(name, sizeof(name), "%s", pf->items[idx].name);
        snprintf(id, sizeof(id), "%s", pf->items[idx].id);
        char err[160] = "";
        if (pf->demo) {
            pf->count = 0;
            ui->active_id[0] = 0;
            ui->active_name[0] = 0;
            pf_rebuild(pf);
            eq_profile_header_update(ui);
            pf_toast(ui, TR(STR_EQ_PROF_DEMO_DELETED));
            return;
        }
        if (eq_profile_store_delete(ui->profile_dir, id, err, sizeof(err)) !=
            0) {
            char loc[160];
            pf_toast(ui, err[0] ? i18n_localize(err, loc, sizeof(loc))
                                : TR(STR_EQ_PROF_DEL_FAILED));
            return;
        }
        if (!strcmp(ui->active_id, id)) {
            ui->active_id[0] = 0;
            ui->active_name[0] = 0;
        }
        pf_reload(pf);
        pf_rebuild(pf);
        eq_profile_header_update(ui);
        eq_ui_refresh(ui);
        char toast[96];
        snprintf(toast, sizeof(toast), TR(STR_EQ_PROF_DELETED_FMT), name);
        pf_toast(ui, toast);
        return;
    }

    if (action == 1) {
        if (pf->demo) {
            snprintf(ui->active_id, sizeof(ui->active_id), "%s",
                     pf->items[idx].id);
            snprintf(ui->active_name, sizeof(ui->active_name), "%s",
                     pf->items[idx].name);
            eq_profile_header_update(ui);
            eq_profiles_close(ui);
            pf_toast(ui, TR(STR_EQ_PROF_DEMO_LOADED));
            return;
        }
        char id[16], name[EQ_PROFILE_NAME_MAX + 1];
        snprintf(id, sizeof(id), "%s", pf->items[idx].id);
        snprintf(name, sizeof(name), "%s", pf->items[idx].name);
        EqState loaded;
        char err[160] = "";
        if (eq_profile_store_load(&loaded, ui->profile_dir, id, err,
                                  sizeof(err)) != 0) {
            char loc[160];
            pf_toast(ui, err[0] ? i18n_localize(err, loc, sizeof(loc))
                                : TR(STR_EQ_PROF_NOT_FOUND));
            pf_reload(pf);
            pf_rebuild(pf);
            return;
        }
        /* A headphone profile is about PEQ parameters; the current view and
         * tone-clock family belong to the output route, not the headphone. */
        loaded.view = ui->st.view;
        loaded.family = ui->st.family;
        loaded.dirty = 1;
        ui->st = loaded;
        snprintf(ui->active_id, sizeof(ui->active_id), "%s", id);
        snprintf(ui->active_name, sizeof(ui->active_name), "%s", name);
        eq_profiles_close(ui);
        eq_profile_header_update(ui);
        eq_ui_refresh(ui);
        char toast[96];
        snprintf(toast, sizeof(toast), TR(STR_EQ_PROF_LOADED_FMT), name);
        pf_toast(ui, toast);
        eq_ui_apply(ui);
    }
}

static void pf_confirm_ok_cb(lv_event_t *e) {
    EqProfiles *pf = (EqProfiles *)lv_event_get_user_data(e);
    if (pf) eq_profiles_apply_confirm(pf);
}

static int eq_profiles_name_confirm(void *ctx, const char *text, char *err,
                                    size_t errn) {
    EqProfiles *pf = (EqProfiles *)ctx;
    if (!pf) return -1;
    EqUI *ui = pf->ui;
    if (pf->demo) {
        if (pf->text_action == 1) {
            snprintf(ui->active_id, sizeof(ui->active_id), "p9999");
            snprintf(ui->active_name, sizeof(ui->active_name), "%s", text);
        } else if (pf->text_index >= 0 && pf->text_index < pf->count) {
            snprintf(pf->items[pf->text_index].name,
                     sizeof(pf->items[pf->text_index].name), "%s", text);
        }
        pf_rebuild(pf);
        eq_profile_header_update(ui);
        return 0;
    }
    if (pf->text_action == 1) {
        char id[16], raw[160] = "";
        if (eq_profile_store_save_as(&ui->st, ui->profile_dir, text, id,
                                     sizeof(id), raw, sizeof(raw)) != 0) {
            if (err && errn) i18n_localize(raw, err, errn);
            return -1;
        }
        snprintf(ui->active_id, sizeof(ui->active_id), "%s", id);
        snprintf(ui->active_name, sizeof(ui->active_name), "%s", text);
        pf_reload(pf);
        pf_rebuild(pf);
        eq_profile_header_update(ui);
        char toast[96];
        snprintf(toast, sizeof(toast), TR(STR_EQ_PROF_SAVED_FMT), text);
        pf_toast(ui, toast);
        return 0;
    }
    if (pf->text_action == 2) {
        int idx = pf->text_index;
        if (idx < 0 || idx >= pf->count) return -1;
        char id[16], raw[160] = "";
        snprintf(id, sizeof(id), "%s", pf->items[idx].id);
        if (eq_profile_store_rename(ui->profile_dir, id, text, raw,
                                    sizeof(raw)) != 0) {
            if (err && errn) i18n_localize(raw, err, errn);
            return -1;
        }
        if (!strcmp(ui->active_id, id))
            snprintf(ui->active_name, sizeof(ui->active_name), "%s", text);
        pf_reload(pf);
        pf_rebuild(pf);
        eq_profile_header_update(ui);
        char toast[96];
        snprintf(toast, sizeof(toast), TR(STR_EQ_PROF_RENAMED_FMT), text);
        pf_toast(ui, toast);
        return 0;
    }
    return -1;
}

static void pf_close_cb(lv_event_t *e) {
    EqProfiles *pf = (EqProfiles *)lv_event_get_user_data(e);
    if (pf) eq_profiles_close(pf->ui);
}

static void pf_shade_cb(lv_event_t *e) {
    EqProfiles *pf = (EqProfiles *)lv_event_get_user_data(e);
    if (!pf || lv_event_get_target(e) != pf->shade) return;
    eq_profiles_close(pf->ui);
}

static void pf_open_save(EqProfiles *pf) {
    if (!pf) return;
    pf->text_action = 1;
    pf->text_index = -1;
    UiTextPadConfig cfg = {
        .title = TR(STR_EQ_PROF_SAVE_TITLE),
        .placeholder = TR(STR_EQ_PROF_SAVE_PH),
        .initial = "",
        .max_len = EQ_PROFILE_NAME_MAX,
        .on_confirm = eq_profiles_name_confirm,
        .ctx = pf,
    };
    ui_textpad_open(pf->ui->textpad, &cfg);
}

static void pf_save_cb(lv_event_t *e) {
    EqProfiles *pf = (EqProfiles *)lv_event_get_user_data(e);
    if (pf) pf_open_save(pf);
}

EqProfiles *eq_profiles_create(EqUI *ui, lv_obj_t *parent) {
    if (!ui || !parent) return NULL;
    EqProfiles *pf = calloc(1, sizeof(*pf));
    if (!pf) return NULL;
    pf->ui = ui;
    pf->confirm_index = -1;

    pf->shade = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_BODY_H);
    lv_obj_set_style_bg_color(pf->shade, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(pf->shade, LV_OPA_70, 0);
    lv_obj_add_flag(pf->shade, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(pf->shade);
    lv_obj_add_event_cb(pf->shade, pf_shade_cb, LV_EVENT_CLICKED, pf);
    ui_set_hidden(pf->shade, 1);

    int card_h = UI_BODY_H - 108;
    pf->card = eq_card(pf->shade, 12, 96, UI_SCREEN_W - 24, card_h, 18,
                       C_PANEL, C_LINE);
    lv_obj_add_flag(pf->card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(pf->card);

    pf->title = ui_label_new(pf->card, TR(STR_EQ_PROF_SHEET_TITLE), ui->fonts->text_lg, C_STRONG,
                             20, 16);
    lv_obj_set_size(pf->title, 300, 32);

    lv_obj_t *close = ui_obj_new(pf->card, UI_SCREEN_W - 82, 8, 44, 44);
    lv_obj_add_flag(close, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(close);
    lv_obj_set_style_radius(close, LV_RADIUS_CIRCLE, 0);
    ui_style_pressed(close, C_HOVER);
    lv_obj_add_event_cb(close, pf_close_cb, LV_EVENT_CLICKED, pf);
    lv_obj_t *x = ui_label_new(close, LV_SYMBOL_CLOSE, ui_icon(20), C_MUTED,
                               0, 0);
    lv_obj_center(x);

    pf->list = ui_obj_new(pf->card, PF_MARGIN, 58, UI_SCREEN_W - 56,
                          card_h - 128);
    lv_obj_add_flag(pf->list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(pf->list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(pf->list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_opa(pf->list, LV_OPA_TRANSP, 0);

    pf->save_btn = ui_button(pf->card, PF_MARGIN, card_h - 62,
                             UI_SCREEN_W - 56, 48, TR(STR_EQ_PROF_SAVE_AS),
                             ui->fonts->text_base, UI_BTN_ACCENT, pf_save_cb,
                             pf);
    lv_obj_set_style_radius(pf->save_btn, 12, 0);

    /* destructive / discard confirmation */
    pf->confirm_shade = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_BODY_H);
    lv_obj_set_style_bg_color(pf->confirm_shade, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(pf->confirm_shade, LV_OPA_70, 0);
    lv_obj_add_flag(pf->confirm_shade, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(pf->confirm_shade);
    lv_obj_add_event_cb(pf->confirm_shade, pf_confirm_shade_cb,
                        LV_EVENT_CLICKED, pf);
    ui_set_hidden(pf->confirm_shade, 1);

    int cw = 408;
    pf->confirm_card = eq_card(pf->confirm_shade, (UI_SCREEN_W - cw) / 2,
                               (UI_BODY_H - 240) / 2, cw, 240, 18, C_PANEL,
                               C_LINE);
    lv_obj_add_flag(pf->confirm_card, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(pf->confirm_card);
    pf->confirm_title = ui_label_new(pf->confirm_card, "", ui->fonts->text_lg,
                                     C_STRONG, 20, 18);
    lv_obj_set_size(pf->confirm_title, 360, 32);
    pf->confirm_msg = ui_label_new(pf->confirm_card, "", ui->fonts->text_sm,
                                   C_MUTED, 20, 62);
    lv_obj_set_size(pf->confirm_msg, cw - 40, 92);
    lv_obj_set_style_text_align(pf->confirm_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(pf->confirm_msg, LV_LABEL_LONG_WRAP);

    ui_button(pf->confirm_card, 20, 172, 176, 48, TR(STR_CANCEL),
              ui->fonts->text_base, UI_BTN_OUTLINE, pf_confirm_close_cb, pf);
    pf->confirm_ok = ui_button(pf->confirm_card, 212, 172, 176, 48, TR(STR_DELETE),
                               ui->fonts->text_base, UI_BTN_ACCENT,
                               pf_confirm_ok_cb, pf);
    return pf;
}

void eq_profiles_destroy(EqUI *ui) {
    if (!ui || !ui->profiles) return;
    EqProfiles *pf = ui->profiles;
    if (pf->confirm_shade) lv_obj_delete(pf->confirm_shade);
    if (pf->shade) lv_obj_delete(pf->shade);
    free(pf);
    ui->profiles = NULL;
}

void eq_profiles_refresh(EqUI *ui) {
    if (!ui || !ui->profiles) return;
    pf_reload(ui->profiles);
    pf_rebuild(ui->profiles);
}

void eq_profiles_open(EqUI *ui) {
    if (!ui || !ui->profiles) return;
    eq_edit_close(ui);
    if (ui->textpad) ui_textpad_close(ui->textpad);
    eq_pro_close_dialog(ui);
    eq_pro_close_preamp_dialog(ui);
    ui_set_hidden(ui->profiles->confirm_shade, 1);
    eq_profiles_refresh(ui);
    ui_set_hidden(ui->profiles->shade, 0);
    lv_obj_move_foreground(ui->profiles->shade);
}

void eq_profiles_close(EqUI *ui) {
    if (!ui || !ui->profiles) return;
    ui_set_hidden(ui->profiles->confirm_shade, 1);
    ui_set_hidden(ui->profiles->shade, 1);
    ui_textpad_close(ui->textpad);
}

int eq_profiles_is_open(const EqUI *ui) {
    return ui && ui->profiles && ui->profiles->shade &&
           !lv_obj_is_hidden(ui->profiles->shade);
}

int eq_profiles_confirm_open(const EqUI *ui) {
    return ui && ui->profiles && ui->profiles->confirm_shade &&
           !lv_obj_is_hidden(ui->profiles->confirm_shade);
}

void eq_profiles_close_confirm(EqUI *ui) {
    if (ui && ui->profiles && ui->profiles->confirm_shade)
        ui_set_hidden(ui->profiles->confirm_shade, 1);
}

void eq_profiles_open_save_as(EqUI *ui) {
    if (!ui || !ui->profiles) return;
    eq_profiles_open(ui);
    pf_open_save(ui->profiles);
}

void eq_profiles_open_delete_demo(EqUI *ui) {
    if (!ui || !ui->profiles) return;
    EqProfiles *pf = ui->profiles;
    eq_profiles_open(ui);
    if (pf->count <= 0) return;
    pf->confirm_action = 2;
    pf->confirm_index = 0;
    char msg[192];
    snprintf(msg, sizeof(msg), TR(STR_EQ_PROF_DEL_CONFIRM_FMT),
             pf->items[0].name);
    lv_label_set_text(pf->confirm_msg, msg);
    lv_label_set_text(pf->confirm_title, TR(STR_EQ_PROF_DEL_TITLE));
    eq_button_set(pf->confirm_ok, TR(STR_DELETE), 0, 1);
    lv_obj_set_style_bg_color(pf->confirm_ok, C_WARN, 0);
    lv_obj_set_style_border_color(pf->confirm_ok, C_WARN, 0);
    ui_set_hidden(pf->confirm_shade, 0);
    lv_obj_move_foreground(pf->confirm_shade);
}
