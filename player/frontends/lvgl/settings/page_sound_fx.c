/* settings/page_sound_fx.c - Sound > Sound Effects.
 *
 * Vinyl Processor and DSEE HX, run by musicosd (daemon/audio/fx.h).  Each has
 * a switch and a list of variants; the line under the switch says whether the
 * current track is really being processed, and why not when it is not.
 */
#include "frontends/lvgl/settings/internal.h"

#include <stdio.h>

#define PICK_H   68
#define HOLD_MS  1500   /* let the service confirm before re-reading it */

/* Same order as AudioFxKey in the service. */
static const char *const k_key[SETTINGS_FX_KEYS] = {
    "sound.fx_bypass", "sound.fx_vinyl", "sound.fx_vinyl_type",
    "sound.fx_dsee", "sound.fx_dsee_mode",
};

static const UiStrId k_vinyl[] = {
    STR_SET_FX_STANDARD, STR_SET_FX_ARM, STR_SET_FX_TURNTABLE, STR_SET_FX_SURFACE,
};
static const UiStrId k_dsee[] = {
    STR_SET_FX_STANDARD, STR_SET_FX_FEMALE, STR_SET_FX_MALE,
    STR_SET_FX_PERCUSSION, STR_SET_FX_STRINGS,
};
/* Indexed by the service's FxStatus. */
static const UiStrId k_status[] = {
    STR_SET_OFF, STR_SET_FX_ST_IDLE, STR_SET_FX_ST_ACTIVE, STR_SET_FX_ST_FORMAT,
    STR_SET_FX_ST_OUTPUT, STR_SET_FX_ST_FAILED,
};
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static int fx_get(SettingsUI *s, const char *key) {
    return s->hooks.get_fx ? s->hooks.get_fx(s->hooks.ctx, key) : 0;
}

/* Bring every control in line with `val`. */
static void fx_show(SettingsUI *s) {
    SettingsFxRefs *f = &s->pg.fx;
    f->updating = 1;
    for (int k = 0; k < SETTINGS_FX_KEYS; k++)
        if (f->sw[k]) lv_obj_set_state(f->sw[k], LV_STATE_CHECKED, f->val[k] != 0);
    f->updating = 0;
    for (int i = 0; i < COUNT(k_vinyl); i++)
        ui_set_hidden(f->vinyl_ok[i], f->val[SETTINGS_FX_VINYL_TYPE] != i + 1);
    for (int i = 0; i < COUNT(k_dsee); i++)
        ui_set_hidden(f->dsee_ok[i], f->val[SETTINGS_FX_DSEE_MODE] != i);
}

static void fx_read(SettingsUI *s) {
    for (int k = 0; k < SETTINGS_FX_KEYS; k++) s->pg.fx.val[k] = fx_get(s, k_key[k]);
}

static void fx_status(SettingsUI *s) {
    int st = fx_get(s, "sound.fx_status");
    int vinyl = st & 7, dsee = (st >> 3) & 7;
    if (vinyl >= COUNT(k_status)) vinyl = 0;
    if (dsee >= COUNT(k_status)) dsee = 0;
    ui_label_set_if_changed(s->pg.fx.vinyl_status, TR(k_status[vinyl]));
    ui_label_set_if_changed(s->pg.fx.dsee_status, TR(k_status[dsee]));
}

static void fx_write(SettingsUI *s, int k, int value) {
    SettingsFxRefs *f = &s->pg.fx;
    if (!s->hooks.set_fx || s->hooks.set_fx(s->hooks.ctx, k_key[k], value) < 0)
        show_toast(s, TR(STR_SET_FX_ERR));
    else
        f->val[k] = value;
    f->changed_ms = lv_tick_get();
    f->hold = 1;
    fx_show(s);
}

static void fx_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target(e);
    if (!s || !sw || s->pg.fx.updating) return;
    fx_write(s, (int)(intptr_t)lv_obj_get_user_data(sw),
             lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0);
}

static void fx_pick_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s || !row) return;
    int tag = (int)(intptr_t)lv_obj_get_user_data(row);
    if (s->pg.fx.val[tag >> 8] != (tag & 0xff)) fx_write(s, tag >> 8, tag & 0xff);
}

static int fx_switch_row(SettingsUI *s, int y, int k, UiStrId title, UiStrId sub,
                         lv_obj_t **status) {
    SettingsRow r = add_row(s, y, 96, NULL, TR(title), TR(sub), NULL, 0, NULL, NULL);
    ui_label_dot(r.title, 340, 34, LV_TEXT_ALIGN_LEFT);
    if (r.sub) ui_label_dot(r.sub, 340, 28, LV_TEXT_ALIGN_LEFT);
    if (status) *status = r.sub;
    s->pg.fx.sw[k] = settings_make_switch(s, &r, s->pg.fx.val[k] != 0, fx_switch_cb);
    if (s->pg.fx.sw[k])
        lv_obj_set_user_data(s->pg.fx.sw[k], (void *)(intptr_t)k);
    return y + 96;
}

static int fx_pick_rows(SettingsUI *s, int y, int k, const UiStrId *names, int n,
                        int first, lv_obj_t **ok) {
    for (int i = 0; i < n; i++) {
        SettingsRow r = add_row(s, y, PICK_H, NULL, TR(names[i]), NULL, NULL, 0,
                                fx_pick_cb, s);
        lv_obj_set_user_data(r.row, (void *)(intptr_t)(k << 8 | (first + i)));
        lv_obj_set_x(r.title, 48);
        ui_label_dot(r.title, 340, 34, LV_TEXT_ALIGN_LEFT);
        ok[i] = ui_label_new(r.row, LV_SYMBOL_OK, s->fonts->icon_lg, C_ACCENT, 424,
                             (PICK_H - 32) / 2);
        y += PICK_H;
    }
    return y;
}

void build_sound_fx(SettingsUI *s) {
    SettingsFxRefs *f = &s->pg.fx;
    int y = 12;
    fx_read(s);
    y = fx_switch_row(s, y, SETTINGS_FX_VINYL, STR_SET_FX_VINYL, STR_SET_OFF,
                      &f->vinyl_status);
    y = fx_pick_rows(s, y, SETTINGS_FX_VINYL_TYPE, k_vinyl, COUNT(k_vinyl), 1,
                     f->vinyl_ok);
    y = fx_switch_row(s, y + 16, SETTINGS_FX_DSEE, STR_SET_FX_DSEE, STR_SET_OFF,
                      &f->dsee_status);
    y = fx_pick_rows(s, y, SETTINGS_FX_DSEE_MODE, k_dsee, COUNT(k_dsee), 0,
                     f->dsee_ok);
    y = fx_switch_row(s, y + 16, SETTINGS_FX_BYPASS, STR_SET_FX_BYPASS,
                      STR_SET_FX_BYPASS_SUB, NULL);
    lv_obj_t *note = ui_label_new(s->host, TR(STR_SET_FX_NOTE), s->fonts->text_sm,
                                  C_DIM, 24, y + 16);
    lv_obj_set_width(note, UI_SCREEN_W - 48);
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    fx_show(s);
    fx_status(s);
}

void refresh_sound_fx(SettingsUI *s) {
    SettingsFxRefs *f = &s->pg.fx;
    if (!f->vinyl_status || !f->dsee_status) return;
    fx_status(s);
    if (f->hold && lv_tick_elaps(f->changed_ms) < HOLD_MS) return;
    f->hold = 0;
    int old[SETTINGS_FX_KEYS], moved = 0;
    for (int k = 0; k < SETTINGS_FX_KEYS; k++) old[k] = f->val[k];
    fx_read(s);
    for (int k = 0; k < SETTINGS_FX_KEYS; k++) moved |= old[k] != f->val[k];
    if (moved) fx_show(s);
}
