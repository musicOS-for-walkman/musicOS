/* settings/page_sound.c - the Sound page: volume step, gain, calibration,
 * loudness normalization, stereo balance and mono downmix.
 *
 * The loudness target is per output route (ADR-0087): local playback
 * (3.5 / 4.4 / BT source), USB DAC and the A2DP sink each own a target, and
 * each row opens the same three-option picker (with 关闭).  Stereo balance
 * (-10..+10) and mono downmix run in the PCM output paths and persist to
 * audio.conf via settings.set.
 */
#include "frontends/lvgl/settings/internal.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "shared/log.h"

#include <stdio.h>

static void volume_step_confirm(void *ctx, double value) {
    SettingsUI *s = (SettingsUI *)ctx;
    if (!s) return;
    int step = (int)(value + 0.5);
    if (step < VOLUME_STEP_MIN) step = VOLUME_STEP_MIN;
    if (step > VOLUME_STEP_MAX) step = VOLUME_STEP_MAX;
    if (!s->hooks.set_volume_step) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return;
    }
    if (s->hooks.set_volume_step(s->hooks.ctx, step) < 0) {
        show_toast(s, TR(STR_SET_SND_VOL_STEP_ERR));
        return;
    }
    if (s->pg.sound.volume_step.value) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", step);
        ui_label_set_if_changed(s->pg.sound.volume_step.value, buf);
    }
    char msg[48];
    snprintf(msg, sizeof(msg), TR(STR_SET_SND_VOL_STEP_SET_FMT), step);
    show_toast(s, msg);
}

static void volume_step_open_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->volume_step_numpad) return;
    UiNumPadConfig cfg = {0};
    cfg.title = TR(STR_SET_SND_VOL_STEP);
    cfg.unit = "";
    cfg.min = VOLUME_STEP_MIN;
    cfg.max = VOLUME_STEP_MAX;
    cfg.decimals = 0;
    cfg.allow_sign = 0;
    cfg.value = s->hooks.get_volume_step
                    ? s->hooks.get_volume_step(s->hooks.ctx)
                    : VOLUME_STEP_DEFAULT;
    cfg.on_confirm = volume_step_confirm;
    cfg.ctx = s;
    ui_numpad_open(s->volume_step_numpad, &cfg);
}

static void loudness_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.sound.eq || s->pg.sound.loudness_updating) return;
    int on = lv_obj_has_state(s->pg.sound.eq, LV_STATE_CHECKED);
    if (!s->hooks.set_loudness) {
        show_toast(s, TR(STR_UNAVAILABLE));
        s->pg.sound.loudness_updating = 1;
        lv_obj_set_state(s->pg.sound.eq, LV_STATE_CHECKED, !on);
        s->pg.sound.loudness_updating = 0;
        return;
    }
    if (s->hooks.set_loudness(s->hooks.ctx, on) < 0) {
        show_toast(s, TR(STR_SET_SND_LOUD_ERR));
        s->pg.sound.loudness_updating = 1;
        lv_obj_set_state(s->pg.sound.eq, LV_STATE_CHECKED, !on);
        s->pg.sound.loudness_updating = 0;
        return;
    }
    show_toast(s, TR(on ? STR_SET_SND_LOUD_ON : STR_SET_SND_LOUD_OFF));
}

/* ADR-0091 D2: the mix-mode switch (default off = exclusive behaviour). */
static void mix_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target(e);
    if (!s || !sw) return;
    int on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (ui_audio_settings_mix_write(on) != 0) {
        show_toast(s, TR(STR_SET_SND_MIX_ERR));
        return;
    }
    show_toast(s, TR(on ? STR_SET_SND_MIX_ON : STR_SET_SND_MIX_OFF));
}

static void high_gain_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.sound.high_gain || s->pg.sound.gain_updating) return;
    int on = lv_obj_has_state(s->pg.sound.high_gain, LV_STATE_CHECKED);
    if (!s->hooks.set_high_gain) {
        show_toast(s, TR(STR_UNAVAILABLE));
        s->pg.sound.gain_updating = 1;
        lv_obj_set_state(s->pg.sound.high_gain, LV_STATE_CHECKED, !on);
        s->pg.sound.gain_updating = 0;
        return;
    }
    if (s->hooks.set_high_gain(s->hooks.ctx, on) < 0) {
        show_toast(s, TR(STR_SET_SND_GAIN_ERR));
        s->pg.sound.gain_updating = 1;
        lv_obj_set_state(s->pg.sound.high_gain, LV_STATE_CHECKED, !on);
        s->pg.sound.gain_updating = 0;
        return;
    }
    show_toast(s, TR(on ? STR_SET_SND_GAIN_ON : STR_SET_SND_GAIN_OFF));
}

static void balance_format(char *buf, size_t cap, int bal) {
    if (bal == 0) snprintf(buf, cap, "%s", TR(STR_SET_SND_BAL_CENTER));
    else if (bal < 0) snprintf(buf, cap, TR(STR_SET_SND_BAL_LEFT_FMT), -bal);
    else snprintf(buf, cap, TR(STR_SET_SND_BAL_RIGHT_FMT), bal);
}

static void mono_switch_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->pg.sound.mono || s->pg.sound.mono_updating) return;
    int on = lv_obj_has_state(s->pg.sound.mono, LV_STATE_CHECKED);
    if (!s->hooks.set_mono || s->hooks.set_mono(s->hooks.ctx, on) < 0) {
        show_toast(s, TR(STR_SET_SND_MONO_ERR));
        s->pg.sound.mono_updating = 1;
        lv_obj_set_state(s->pg.sound.mono, LV_STATE_CHECKED, !on);
        s->pg.sound.mono_updating = 0;
        return;
    }
    show_toast(s, TR(on ? STR_SET_SND_MONO_ON : STR_SET_SND_MONO_OFF));
}

static void balance_apply(SettingsUI *s, int bal) {
    if (!s) return;
    if (bal < -10) bal = -10;
    if (bal > 10) bal = 10;
    if (!s->hooks.set_balance || s->hooks.set_balance(s->hooks.ctx, bal) < 0) {
        show_toast(s, TR(STR_SET_SND_BAL_ERR));
        return;
    }
    if (s->pg.sound.bal_slider &&
        lv_slider_get_value(s->pg.sound.bal_slider) != bal)
        lv_slider_set_value(s->pg.sound.bal_slider, bal, LV_ANIM_OFF);
    if (s->pg.sound.bal_value) {
        char buf[24];
        balance_format(buf, sizeof(buf), bal);
        ui_label_set_if_changed(s->pg.sound.bal_value, buf);
    }
}

static void balance_slider_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sl = lv_event_get_target(e);
    if (!s || !sl) return;
    balance_apply(s, (int)lv_slider_get_value(sl));
}

static void balance_step_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *btn = lv_event_get_current_target_obj(e);
    if (!s || !btn) return;
    int delta = (int)(intptr_t)lv_obj_get_user_data(btn);
    int cur = s->hooks.get_balance ? s->hooks.get_balance(s->hooks.ctx) : 0;
    int next = (delta == 0) ? 0 : (cur + delta);
    balance_apply(s, next);
}

void build_sound_balance(SettingsUI *s) {
    int cur = s->hooks.get_balance ? s->hooks.get_balance(s->hooks.ctx) : 0;
    if (cur < -10) cur = -10;
    if (cur > 10) cur = 10;

    int y = 24;
    lv_obj_t *card = ui_obj_new(s->host, 24, y, 432, 240);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 8, 0);

    char val[24];
    balance_format(val, sizeof(val), cur);
    s->pg.sound.bal_value = ui_label_new(card, val, s->fonts->text_xl, C_ACCENT,
                                         0, 22);
    lv_obj_set_width(s->pg.sound.bal_value, 432);
    lv_obj_set_style_text_align(s->pg.sound.bal_value, LV_TEXT_ALIGN_CENTER, 0);

    ui_label_new(card, "L", s->fonts->text_base, C_MUTED, 24, 96);
    lv_obj_t *r_lbl = ui_label_new(card, "R", s->fonts->text_base, C_MUTED,
                                   384, 96);
    lv_obj_set_width(r_lbl, 24);
    lv_obj_set_style_text_align(r_lbl, LV_TEXT_ALIGN_RIGHT, 0);

    lv_obj_t *sl = lv_slider_create(card);
    lv_obj_set_pos(sl, 60, 102);
    lv_obj_set_size(sl, 312, 12);
    lv_slider_set_range(sl, -10, 10);
    lv_slider_set_mode(sl, LV_SLIDER_MODE_SYMMETRICAL);
    lv_slider_set_value(sl, cur, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(sl, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, C_STRONG, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, 8, LV_PART_KNOB);
    ui_mark_interactive(sl);
    lv_obj_add_event_cb(sl, balance_slider_cb, LV_EVENT_VALUE_CHANGED, s);
    s->pg.sound.bal_slider = sl;

    lv_obj_t *b_left = ui_button(card, 24, 158, 116, 54, TR(STR_SET_SND_BAL_BTN_LEFT),
                                 s->fonts->text_base, UI_BTN_OUTLINE,
                                 balance_step_cb, s);
    lv_obj_set_user_data(b_left, (void *)(intptr_t)-1);
    lv_obj_t *b_mid = ui_button(card, 158, 158, 116, 54, TR(STR_SET_SND_BAL_CENTER),
                                s->fonts->text_base, UI_BTN_ACCENT,
                                balance_step_cb, s);
    lv_obj_set_user_data(b_mid, (void *)(intptr_t)0);
    lv_obj_t *b_right = ui_button(card, 292, 158, 116, 54, TR(STR_SET_SND_BAL_BTN_RIGHT),
                                  s->fonts->text_base, UI_BTN_OUTLINE,
                                  balance_step_cb, s);
    lv_obj_set_user_data(b_right, (void *)(intptr_t)1);
}

/* ---------------------------------------------------------------- */
/* loudness target per route                                         */
/* ---------------------------------------------------------------- */

static const UiStrId k_loud_route_title[SETTINGS_LOUDNESS_ROUTES] = {
    STR_SET_SND_ROUTE_LOCAL,
    STR_SET_PAGE_USB_DAC,
    STR_SET_PAGE_BT_SINK,
};

static const UiStrId k_loud_route_sub[SETTINGS_LOUDNESS_ROUTES] = {
    STR_SET_SND_ROUTE_LOCAL_SUB,
    STR_NONE,
    STR_NONE,
};

static const int k_loud_target_values[] = { -16, -14, -12, 0 };

#define LOUD_TARGET_COUNT \
    ((int)(sizeof(k_loud_target_values) / sizeof(k_loud_target_values[0])))

static void loud_target_text(char *buf, size_t cap, int lufs) {
    if (lufs >= 0)
        snprintf(buf, cap, "%s", TR(STR_SET_OFF));
    else
        snprintf(buf, cap, "−%d LUFS", -lufs);
}

static int loud_route_valid(int route) {
    return route >= 0 && route < SETTINGS_LOUDNESS_ROUTES;
}

static void loud_target_nav_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s || s->depth >= STACK_MAX) return;
    if (!s->hooks.get_loudness_target) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return;
    }
    int route = (int)(intptr_t)lv_obj_get_user_data(row);
    if (!loud_route_valid(route)) route = 0;
    s->loudness_route = route;
    settings_push_current(s, PAGE_LOUDNESS_TARGET);
    LOG_I("settings", "loudness target route=%d depth=%d\n", route, s->depth);
    settings_build_page(s);
}

static void loud_target_pick_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s) return;
    if (!s->hooks.set_loudness_target) {
        show_toast(s, TR(STR_UNAVAILABLE));
        return;
    }
    int route = loud_route_valid(s->loudness_route) ? s->loudness_route : 0;
    int lufs = (int)(intptr_t)lv_obj_get_user_data(row);
    if (s->hooks.set_loudness_target(s->hooks.ctx, route, lufs) < 0) {
        show_toast(s, TR(STR_SET_SND_LOUD_TGT_ERR));
        return;
    }
    char value[24];
    char msg[64];
    loud_target_text(value, sizeof(value), lufs);
    snprintf(msg, sizeof(msg), TR(STR_SET_SND_LOUD_TGT_SET_FMT),
             TR(k_loud_route_title[route]), value);
    show_toast(s, msg);
    back_cb(e);
}

void build_loudness_target(SettingsUI *s) {
    int route = loud_route_valid(s->loudness_route) ? s->loudness_route : 0;
    int current = s->hooks.get_loudness_target
                      ? s->hooks.get_loudness_target(s->hooks.ctx, route)
                      : 0;

    int y = 12;
    y = add_section(s, y, TR(k_loud_route_title[route]));
    for (int i = 0; i < LOUD_TARGET_COUNT; i++) {
        char label[24];
        loud_target_text(label, sizeof(label), k_loud_target_values[i]);
        SettingsRow r = add_row(s, y, 100, NULL, label, NULL,
                                NULL, 0, loud_target_pick_cb, s);
        lv_obj_set_user_data(r.row,
                             (void *)(intptr_t)k_loud_target_values[i]);
        ui_label_dot(r.title, 360, 34, LV_TEXT_ALIGN_LEFT);
        if (k_loud_target_values[i] == current)
            ui_label_new(r.row, LV_SYMBOL_OK, s->fonts->icon_lg, C_ACCENT, 424,
                         34);
        y += 100;
    }

    y += 20;
    const char *note = TR(route == 0 ? STR_SET_SND_LOUD_NOTE_LOCAL
                                     : STR_SET_SND_LOUD_NOTE_EXT);
    lv_obj_t *label = ui_label_new(s->host, note, s->fonts->text_sm, C_DIM, 24, y);
    lv_obj_set_width(label, UI_SCREEN_W - 48);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
}

void build_sound(SettingsUI *s) {
    int y = 12;
    SettingsRow r = add_row(s, y, 84, LV_SYMBOL_VOLUME_MAX,
                            TR(STR_SET_SND_VOL_STEP), NULL, "5", 1,
                            volume_step_open_cb, s);
    s->pg.sound.volume_step = r;
    int step = s->hooks.get_volume_step
                   ? s->hooks.get_volume_step(s->hooks.ctx)
                   : VOLUME_STEP_DEFAULT;
    char step_buf[16];
    snprintf(step_buf, sizeof(step_buf), "%d", step);
    if (r.value) ui_label_set_if_changed(r.value, step_buf);
    y += 84;

    y = add_section(s, y + 16, TR(STR_SET_SND_SEC_HEADPHONE));
    SettingsRow gain_row = add_row(
        s, y, 84, LV_SYMBOL_AUDIO, TR(STR_SET_SND_HIGH_GAIN),
        NULL,
        NULL, 0, NULL, NULL);
    int high = s->hooks.get_high_gain && s->hooks.get_high_gain(s->hooks.ctx);
    s->pg.sound.high_gain = settings_make_switch(
        s, &gain_row, high, high_gain_switch_cb);
    y += 84;

    y = add_section(s, y + 16, TR(STR_DSP_SECTION));
    {
        if (s->hooks.mf && !mf_dsp_view(s->hooks.mf))
            (void)mf_dsp_refresh(s->hooks.mf);
        char dsp_val[48];
        settings_dsp_summary(s, dsp_val, sizeof(dsp_val));
        SettingsRow dr = add_row(s, y, 84, LV_SYMBOL_AUDIO,
                                 TR(STR_DSP_TITLE), NULL, dsp_val, 1,
                                 nav_row_cb, s);
        lv_obj_set_user_data(dr.row, (void *)(intptr_t)PAGE_DSP);
        s->pg.sound.dsp_row = dr;
        y += 84;
    }

    y = add_section(s, y + 16, TR(STR_SET_SND_LOUDNESS));
    SettingsRow loud = add_row(s, y, 84, LV_SYMBOL_AUDIO, TR(STR_SET_SND_LOUDNESS),
                               NULL, NULL, 0, NULL,
                               NULL);
    int loud_on = s->hooks.get_loudness && s->hooks.get_loudness(s->hooks.ctx);
    s->pg.sound.eq = settings_make_switch(s, &loud, loud_on,
                                              loudness_switch_cb);
    y += 84;

    for (int i = 0; i < SETTINGS_LOUDNESS_ROUTES; i++) {
        int lufs = s->hooks.get_loudness_target
                       ? s->hooks.get_loudness_target(s->hooks.ctx, i)
                       : 0;
        char value[24];
        loud_target_text(value, sizeof(value), lufs);
        const char *sub = k_loud_route_sub[i] != STR_NONE ? TR(k_loud_route_sub[i]) : NULL;
        int rh = sub ? 96 : 84;
        SettingsRow r = add_row(s, y, rh, LV_SYMBOL_AUDIO,
                                TR(k_loud_route_title[i]),
                                sub, value, 1,
                                loud_target_nav_cb, s);
        s->pg.sound.loud[i] = r;
        lv_obj_set_user_data(r.row, (void *)(intptr_t)i);
        y += rh;
    }

    y = add_section(s, y + 16, TR(STR_SET_SEC_MIX));
    SettingsRow mix_row = add_row(s, y, 84, LV_SYMBOL_IMAGE, TR(STR_SET_SND_MIX_LOCAL),
                                  NULL, NULL, 0, NULL,
                                  NULL);
    settings_make_switch(s, &mix_row, ui_audio_settings_mix(),
                         mix_switch_cb);
    y += 84;
    {
        char rate[16];
        snprintf(rate, sizeof(rate), "%d kHz", ui_audio_settings_mix_rate() / 1000);
        SettingsRow rr = add_row(s, y, 96, NULL, TR(STR_SET_OPT_MIX_RATE),
                                 TR(STR_SET_OPT_MIX_REENTER), rate, 1, option_nav_cb, s);
        lv_obj_set_user_data(rr.row, (void *)(intptr_t)OPT_MIX_RATE);
        y += 96;
    }
    {
        char bits[16];
        snprintf(bits, sizeof(bits), "%d bit", ui_audio_settings_mix_bits());
        SettingsRow br = add_row(s, y, 96, NULL, TR(STR_SET_OPT_MIX_BITS),
                                 TR(STR_SET_OPT_MIX_REENTER), bits, 1, option_nav_cb, s);
        lv_obj_set_user_data(br.row, (void *)(intptr_t)OPT_MIX_BITS);
        y += 96;
    }

    y = add_section(s, y + 16, TR(STR_SET_SND_SEC_CHANNEL));
    {
        char bal_buf[24];
        int bal = s->hooks.get_balance ? s->hooks.get_balance(s->hooks.ctx) : 0;
        balance_format(bal_buf, sizeof(bal_buf), bal);
        SettingsRow br = add_row(s, y, 84, LV_SYMBOL_VOLUME_MID,
                                 TR(STR_SET_PAGE_SOUND_BALANCE), NULL,
                                 bal_buf, 1, nav_row_cb, s);
        lv_obj_set_user_data(br.row, (void *)(intptr_t)PAGE_SOUND_BALANCE);
        s->pg.sound.balance_row = br;
        y += 84;
    }
    {
        SettingsRow mr = add_row(s, y, 84, LV_SYMBOL_MUTE, TR(STR_SET_SND_MONO),
                                 NULL, NULL, 0, NULL, NULL);
        int mono_on = s->hooks.get_mono && s->hooks.get_mono(s->hooks.ctx);
        s->pg.sound.mono = settings_make_switch(s, &mr, mono_on, mono_switch_cb);
        y += 84;
    }
}

void refresh_sound(SettingsUI *s) {
    if (s->pg.sound.eq && s->hooks.get_loudness &&
        !s->pg.sound.loudness_updating) {
        int want = s->hooks.get_loudness(s->hooks.ctx) != 0;
        if (lv_obj_has_state(s->pg.sound.eq, LV_STATE_CHECKED) != want) {
            s->pg.sound.loudness_updating = 1;
            lv_obj_set_state(s->pg.sound.eq, LV_STATE_CHECKED, want);
            s->pg.sound.loudness_updating = 0;
        }
    }
    if (s->hooks.get_loudness_target) {
        for (int i = 0; i < SETTINGS_LOUDNESS_ROUTES; i++) {
            if (!s->pg.sound.loud[i].value) continue;
            char loud[24];
            loud_target_text(loud, sizeof(loud),
                             s->hooks.get_loudness_target(s->hooks.ctx, i));
            ui_label_set_if_changed(s->pg.sound.loud[i].value, loud);
        }
    }
    if (!s->pg.sound.volume_step.value || !s->hooks.get_volume_step) return;
    char buf[16];
    snprintf(buf, sizeof(buf), "%d",
             s->hooks.get_volume_step(s->hooks.ctx));
    ui_label_set_if_changed(s->pg.sound.volume_step.value, buf);
    if (s->pg.sound.high_gain && s->hooks.get_high_gain &&
        !s->pg.sound.gain_updating) {
        int want = s->hooks.get_high_gain(s->hooks.ctx) != 0;
        if (lv_obj_has_state(s->pg.sound.high_gain, LV_STATE_CHECKED) != want) {
            s->pg.sound.gain_updating = 1;
            lv_obj_set_state(s->pg.sound.high_gain, LV_STATE_CHECKED, want);
            s->pg.sound.gain_updating = 0;
        }
    }
    if (s->pg.sound.dsp_row.value) {
        char dbuf[48];
        settings_dsp_summary(s, dbuf, sizeof(dbuf));
        ui_label_set_if_changed(s->pg.sound.dsp_row.value, dbuf);
    }
    if (s->pg.sound.balance_row.value && s->hooks.get_balance) {
        char bbuf[24];
        balance_format(bbuf, sizeof(bbuf), s->hooks.get_balance(s->hooks.ctx));
        ui_label_set_if_changed(s->pg.sound.balance_row.value, bbuf);
    }
    if (s->pg.sound.mono && s->hooks.get_mono && !s->pg.sound.mono_updating) {
        int want = s->hooks.get_mono(s->hooks.ctx) != 0;
        if (lv_obj_has_state(s->pg.sound.mono, LV_STATE_CHECKED) != want) {
            s->pg.sound.mono_updating = 1;
            lv_obj_set_state(s->pg.sound.mono, LV_STATE_CHECKED, want);
            s->pg.sound.mono_updating = 0;
        }
    }
}
