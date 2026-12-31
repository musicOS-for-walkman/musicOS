/* settings/page_dsp.c - generic data-driven DSP provider settings page (RFC-0004).
 *
 * Pure frontend module: reads MfDspView and issues mf_cmd_dsp_* through
 * s->hooks.mf without any daemon headers or provider-specific UI logic.
 */
#include "frontends/lvgl/settings/internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const MfDspView *dsp_view(const SettingsUI *s) {
    return (s && s->hooks.mf) ? mf_dsp_view(s->hooks.mf) : NULL;
}

static const MfDspProviderView *selected_provider(const MfDspView *v) {
    if (!v || v->provider_count <= 0) return NULL;
    if (v->selected_provider[0]) {
        for (int i = 0; i < v->provider_count; i++)
            if (!strcmp(v->providers[i].id, v->selected_provider))
                return &v->providers[i];
    }
    return &v->providers[0];
}

static const char *bypass_reason_text(const char *reason) {
    if (!reason || !reason[0]) return TR(STR_DSP_STATE_BYPASSED);
    if (!strcmp(reason, "unsupported_format")) return TR(STR_DSP_BYPASS_FORMAT);
    if (!strcmp(reason, "route_unsupported")) return TR(STR_DSP_BYPASS_ROUTE);
    if (!strcmp(reason, "calibration_active")) return TR(STR_DSP_BYPASS_CAL);
    if (!strcmp(reason, "mix_mode")) return TR(STR_DSP_BYPASS_MIX);
    if (!strcmp(reason, "provider_unavailable")) return TR(STR_DSP_BYPASS_UNAVAIL);
    return TR(STR_DSP_STATE_BYPASSED);
}

static void format_rate_khz(char *buf, size_t cap, int32_t hz) {
    if (hz <= 0) snprintf(buf, cap, "--");
    else if (hz % 1000 == 0) snprintf(buf, cap, "%d", (int)(hz / 1000));
    else snprintf(buf, cap, "%.1f", (double)hz / 1000.0);
}

static void format_master_sub(const MfDspView *v, char *buf, size_t cap) {
    if (!v || !v->present) { snprintf(buf, cap, "%s", TR(STR_DSP_LOADING)); return; }
    if (!v->available || v->provider_count == 0) {
        snprintf(buf, cap, "%s", TR(STR_DSP_NO_PROVIDERS));
        return;
    }
    if (!v->enabled || !strcmp(v->state, "off")) { snprintf(buf, cap, "%s", TR(STR_DSP_STATE_OFF)); return; }
    if (!strcmp(v->state, "starting")) { snprintf(buf, cap, "%s", TR(STR_DSP_STATE_STARTING)); return; }
    if (!strcmp(v->state, "idle")) { snprintf(buf, cap, "%s", TR(STR_DSP_STATE_IDLE)); return; }
    if (!strcmp(v->state, "error")) { snprintf(buf, cap, "%s", TR(STR_DSP_STATE_ERROR)); return; }
    if (!strcmp(v->state, "bypassed")) {
        snprintf(buf, cap, "%s · %s", TR(STR_DSP_STATE_BYPASSED), bypass_reason_text(v->bypass_reason));
        return;
    }
    if (v->in_rate > 0 && v->out_rate > 0) {
        char ri[16], ro[16];
        format_rate_khz(ri, sizeof(ri), v->in_rate);
        format_rate_khz(ro, sizeof(ro), v->out_rate);
        if (v->in_rate != v->out_rate)
            snprintf(buf, cap, "%s · %s -> %s kHz · %.1f ms", TR(STR_DSP_STATE_ACTIVE), ri, ro, v->latency_ms);
        else
            snprintf(buf, cap, "%s · %s kHz · %.1f ms", TR(STR_DSP_STATE_ACTIVE), ro, v->latency_ms);
        return;
    }
    snprintf(buf, cap, "%s", TR(STR_DSP_STATE_ACTIVE));
}

static void format_effect_sub(const MfDspEffectView *ef, char *buf, size_t cap) {
    if (!ef) { buf[0] = 0; return; }
    if (!strcmp(ef->effective_state, "active")) snprintf(buf, cap, "%s", TR(STR_DSP_EFF_ACTIVE));
    else if (!strcmp(ef->effective_state, "bypassed")) snprintf(buf, cap, "%s", bypass_reason_text(ef->bypass_reason));
    else snprintf(buf, cap, "%s", TR(STR_DSP_EFF_OFF));
}

static void format_param_num(const MfDspParamDesc *pm, double val, char *buf, size_t cap) {
    const char *u = pm->unit[0] ? pm->unit : "";
    const char *sp = (u[0] && u[0] != '%') ? " " : "";
    if (pm->type == MF_DSP_PARAM_INT) snprintf(buf, cap, "%ld%s%s", (long)llround(val), sp, u);
    else if (pm->step_val >= 1.0) snprintf(buf, cap, "%.0f%s%s", val, sp, u);
    else if (pm->step_val >= 0.1 || pm->step_val <= 0.0) snprintf(buf, cap, "%.1f%s%s", val, sp, u);
    else snprintf(buf, cap, "%.2f%s%s", val, sp, u);
}

static const char *enum_label_for(const MfDspParamDesc *pm, const char *val) {
    if (!pm || pm->enum_count <= 0) return val ? val : "";
    for (int i = 0; i < pm->enum_count; i++) {
        if (val && !strcmp(pm->enum_values[i], val))
            return pm->enum_labels[i][0] ? pm->enum_labels[i] : pm->enum_values[i];
    }
    return pm->enum_labels[0][0] ? pm->enum_labels[0] : pm->enum_values[0];
}

static void param_slider_metrics(const MfDspParamDesc *pm, double *step_out, int *max_ticks_out) {
    double span = pm->max_val - pm->min_val;
    if (span <= 0.0) span = 1.0;
    double step = pm->step_val > 0.0 ? pm->step_val : (pm->type == MF_DSP_PARAM_INT ? 1.0 : span / 100.0);
    long long n = llround(span / step);
    if (n < 1) n = 1;
    if (n > 1000) { n = 1000; step = span / 1000.0; }
    *step_out = step;
    *max_ticks_out = (int)n;
}

static int param_val_to_tick(double val, double min_val, double step, int max_ticks) {
    if (step <= 0.0) return 0;
    long long t = llround((val - min_val) / step);
    return t < 0 ? 0 : (t > max_ticks ? max_ticks : (int)t);
}

static uint32_t fnv_str(uint32_t h, const char *s) {
    if (s) for (; *s; s++) { h ^= (uint8_t)*s; h *= 16777619u; }
    return (h ^ 0xffu) * 16777619u;
}

static uint32_t compute_struct_sig(const MfDspView *v) {
    if (!v || !v->present) return 0;
    uint32_t h = 2166136261u;
    h = (h ^ (uint32_t)v->available) * 16777619u;
    h = (h ^ (uint32_t)v->provider_count) * 16777619u;
    h = (h ^ (uint32_t)(!strcmp(v->state, "error") && v->error[0])) * 16777619u;
    h = fnv_str(h, v->selected_provider);
    for (int i = 0; i < v->provider_count; i++) h = fnv_str(h, v->providers[i].id);
    const MfDspProviderView *p = selected_provider(v);
    if (p) {
        h = (h ^ (uint32_t)(p->is_addon ? 1 : 0)) * 16777619u;
        h = (h ^ (uint32_t)p->effect_count) * 16777619u;
        for (int i = 0; i < p->effect_count; i++) {
            const MfDspEffectView *ef = &p->effects[i];
            h = fnv_str(h, ef->id);
            h = (h ^ (uint32_t)(ef->enabled ? 1 : 0)) * 16777619u;
            h = (h ^ (uint32_t)ef->param_count) * 16777619u;
            for (int j = 0; j < ef->param_count; j++) {
                h = fnv_str(h, ef->params[j].key);
                h = (h ^ (uint32_t)ef->params[j].type) * 16777619u;
            }
        }
    }
    return h ? h : 1u;
}

void settings_dsp_summary(const SettingsUI *s, char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    const MfDspView *v = dsp_view(s);
    if (!v || !v->present) { snprintf(buf, cap, "%s", TR(STR_DSP_STATE_OFF)); return; }
    if (!v->available || v->provider_count == 0) { snprintf(buf, cap, "%s", TR(STR_UNAVAILABLE)); return; }
    if (!v->enabled) { snprintf(buf, cap, "%s", TR(STR_DSP_STATE_OFF)); return; }
    const MfDspProviderView *p = selected_provider(v);
    snprintf(buf, cap, "%s", (p && p->name[0]) ? p->name : TR(STR_DSP_STATE_ACTIVE));
}

static void revert_sw(SettingsUI *s, lv_obj_t *sw, bool want) {
    s->pg.dsp.updating = 1;
    lv_obj_set_state(sw, LV_STATE_CHECKED, want ? 1 : 0);
    s->pg.dsp.updating = 0;
    show_toast(s, TR(STR_DSP_ERR));
}

static int lookup_ctrl(const SettingsUI *s, lv_obj_t *obj, const SettingsDspCtrl **c_out,
                       const MfDspProviderView **p_out, const MfDspEffectView **ef_out,
                       const MfDspParamDesc **pm_out) {
    int ci = (int)(intptr_t)lv_obj_get_user_data(obj);
    if (ci < 0 || ci >= s->pg.dsp.ctrl_count) return -1;
    const SettingsDspCtrl *c = &s->pg.dsp.ctrls[ci];
    const MfDspProviderView *p = selected_provider(dsp_view(s));
    if (!p || c->effect_idx >= p->effect_count) return -1;
    const MfDspEffectView *ef = &p->effects[c->effect_idx];
    if (c->param_idx >= ef->param_count) return -1;
    *c_out = c; *p_out = p; *ef_out = ef; *pm_out = &ef->params[c->param_idx];
    return 0;
}

static SettingsDspCtrl *register_ctrl(SettingsUI *s, int ei, int pi, MfDspParamType type,
                                      lv_obj_t *widget, lv_obj_t *val_label) {
    if (s->pg.dsp.ctrl_count >= SETTINGS_DSP_MAX_CTRLS) return NULL;
    int ci = s->pg.dsp.ctrl_count++;
    SettingsDspCtrl *c = &s->pg.dsp.ctrls[ci];
    c->effect_idx = ei;
    c->param_idx = pi;
    c->type = type;
    c->widget = widget;
    c->val_label = val_label;
    lv_obj_set_user_data(widget, (void *)(intptr_t)ci);
    return c;
}

static lv_obj_t *make_card(lv_obj_t *parent, int x, int y, int w, int h, int rad, lv_color_t border) {
    lv_obj_t *card = ui_obj_new(parent, x, y, w, h);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, rad, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, border, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    return card;
}

/* ---- Callbacks -------------------------------------------------------- */

static void dsp_master_sw_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    if (!s || !s->hooks.mf || !s->pg.dsp.master_sw || s->pg.dsp.updating) return;
    bool on = lv_obj_has_state(s->pg.dsp.master_sw, LV_STATE_CHECKED);
    MfOpId op = 0;
    if (mf_cmd_dsp_set_enabled(s->hooks.mf, on, &op) != MF_OK) {
        revert_sw(s, s->pg.dsp.master_sw, !on);
        return;
    }
    show_toast(s, TR(on ? STR_DSP_ON_TOAST : STR_DSP_OFF_TOAST));
}

static void dsp_provider_pick_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    if (!s || !s->hooks.mf || !row) return;
    int idx = (int)(intptr_t)lv_obj_get_user_data(row);
    const MfDspView *v = dsp_view(s);
    if (!v || idx < 0 || idx >= v->provider_count) return;
    if (!strcmp(v->selected_provider, v->providers[idx].id)) return;
    MfOpId op = 0;
    if (mf_cmd_dsp_select(s->hooks.mf, v->providers[idx].id, &op) != MF_OK)
        show_toast(s, TR(STR_DSP_ERR));
}

static void dsp_effect_sw_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target(e);
    if (!s || !s->hooks.mf || !sw || s->pg.dsp.updating) return;
    int ei = (int)(intptr_t)lv_obj_get_user_data(sw);
    const MfDspProviderView *p = selected_provider(dsp_view(s));
    if (!p || ei < 0 || ei >= p->effect_count) return;
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    MfOpId op = 0;
    if (mf_cmd_dsp_set_effect(s->hooks.mf, p->id, p->effects[ei].id,
                              true, on, NULL, 0, &op) != MF_OK)
        revert_sw(s, sw, !on);
}

static void dsp_param_bool_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target(e);
    const SettingsDspCtrl *c;
    const MfDspProviderView *p;
    const MfDspEffectView *ef;
    const MfDspParamDesc *pm;
    if (!s || !s->hooks.mf || !sw || s->pg.dsp.updating) return;
    if (lookup_ctrl(s, sw, &c, &p, &ef, &pm) < 0) return;
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    MfDspParamSet ps = { .key = pm->key, .type = MF_DSP_PARAM_BOOL, .bval = on };
    MfOpId op = 0;
    if (mf_cmd_dsp_set_effect(s->hooks.mf, p->id, ef->id, false, false, &ps, 1, &op) != MF_OK)
        revert_sw(s, sw, !on);
}

static void dsp_param_slider_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sl = lv_event_get_target(e);
    lv_event_code_t code = lv_event_get_code(e);
    const SettingsDspCtrl *c;
    const MfDspProviderView *p;
    const MfDspEffectView *ef;
    const MfDspParamDesc *pm;
    if (!s || !sl || s->pg.dsp.updating) return;
    if (lookup_ctrl(s, sl, &c, &p, &ef, &pm) < 0) return;

    if (code == LV_EVENT_PRESSED) {
        s->pg.dsp.dragging = 1;
        if (s->hooks.pause_gpu) s->hooks.pause_gpu(s->hooks.ctx, 400.0);
        return;
    }

    double val = c->min_val + (double)lv_slider_get_value(sl) * c->step_val;
    if (val < pm->min_val) val = pm->min_val;
    if (val > pm->max_val) val = pm->max_val;
    if (c->val_label) {
        char vbuf[32];
        format_param_num(pm, val, vbuf, sizeof(vbuf));
        ui_label_set_if_changed(c->val_label, vbuf);
    }

    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s->pg.dsp.dragging = 0;
        if (s->hooks.mf) {
            MfDspParamSet ps;
            memset(&ps, 0, sizeof(ps));
            ps.key = pm->key;
            ps.type = pm->type;
            if (pm->type == MF_DSP_PARAM_INT) ps.ival = (int32_t)llround(val);
            else ps.fval = val;
            MfOpId op = 0;
            if (mf_cmd_dsp_set_effect(s->hooks.mf, p->id, ef->id, false, false, &ps, 1, &op) != MF_OK)
                show_toast(s, TR(STR_DSP_ERR));
        }
        if (s->pg.dsp.pending_refresh) {
            s->pg.dsp.pending_refresh = 0;
            refresh_dsp(s);
        }
    }
}

static void dsp_param_enum_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    const SettingsDspCtrl *c;
    const MfDspProviderView *p;
    const MfDspEffectView *ef;
    const MfDspParamDesc *pm;
    if (!s || !s->hooks.mf || !row) return;
    if (lookup_ctrl(s, row, &c, &p, &ef, &pm) < 0 || pm->enum_count <= 0) return;

    int cur = 0;
    for (int i = 0; i < pm->enum_count; i++)
        if (!strcmp(pm->enum_values[i], pm->val_str)) { cur = i; break; }
    int next = (cur + 1) % pm->enum_count;
    MfDspParamSet ps = { .key = pm->key, .type = MF_DSP_PARAM_ENUM, .sval = pm->enum_values[next] };
    MfOpId op = 0;
    if (mf_cmd_dsp_set_effect(s->hooks.mf, p->id, ef->id, false, false, &ps, 1, &op) != MF_OK) {
        show_toast(s, TR(STR_DSP_ERR));
        return;
    }
    if (c->val_label) ui_label_set_if_changed(c->val_label, enum_label_for(pm, ps.sval));
}

static void dsp_route_sw_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target(e);
    if (!s || !s->hooks.mf || !sw || s->pg.dsp.updating) return;
    int ri = (int)(intptr_t)lv_obj_get_user_data(sw);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    MfOpId op = 0;
    if (mf_cmd_dsp_set_routes(s->hooks.mf, ri == 0 ? (int)on : -1,
                              ri == 1 ? (int)on : -1,
                              ri == 2 ? (int)on : -1, &op) != MF_OK)
        revert_sw(s, sw, !on);
}

static void dsp_uninstall_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    const MfDspProviderView *p = selected_provider(dsp_view(s));
    if (s && p && p->is_addon)
        dsp_uninstall_open(s, p->id, p->name[0] ? p->name : p->id);
}

static void dsp_reset_cb(lv_event_t *e) {
    SettingsUI *s = (SettingsUI *)lv_event_get_user_data(e);
    const MfDspProviderView *p = selected_provider(dsp_view(s));
    if (!s || !s->hooks.mf || !p) return;
    MfOpId op = 0;
    if (mf_cmd_dsp_reset(s->hooks.mf, p->id, NULL, &op) != MF_OK) {
        show_toast(s, TR(STR_DSP_ERR));
        return;
    }
    show_toast(s, TR(STR_DSP_RESET_DONE));
}

/* ---- Build & Refresh -------------------------------------------------- */

static int add_slider_ctrl(SettingsUI *s, int y, int ei, int pi, const MfDspParamDesc *pm) {
    lv_obj_t *row = ui_obj_new(s->host, 0, y, UI_SCREEN_W, 96);
    lv_obj_t *tl = ui_label_new(row, pm->title[0] ? pm->title : pm->key, s->fonts->text_base, C_TEXT, 36, 12);
    ui_label_dot(tl, 280, 28, LV_TEXT_ALIGN_LEFT);

    char vbuf[32];
    format_param_num(pm, pm->val_num, vbuf, sizeof(vbuf));
    lv_obj_t *vl = ui_label_new(row, vbuf, s->fonts->text_base, C_ACCENT, 320, 12);
    ui_label_dot(vl, 136, 28, LV_TEXT_ALIGN_RIGHT);

    double step = 1.0;
    int max_ticks = 100;
    param_slider_metrics(pm, &step, &max_ticks);

    lv_obj_t *sl = lv_slider_create(row);
    lv_obj_set_pos(sl, 36, 56);
    lv_obj_set_size(sl, UI_SCREEN_W - 72, 12);
    lv_slider_set_range(sl, 0, max_ticks);
    lv_slider_set_value(sl, param_val_to_tick(pm->val_num, pm->min_val, step, max_ticks), LV_ANIM_OFF);
    lv_obj_set_style_bg_color(sl, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, C_STRONG, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, 8, LV_PART_KNOB);
    ui_mark_interactive(sl);

    lv_obj_t *line = ui_obj_new(row, 36, 95, UI_SCREEN_W - 60, 1);
    lv_obj_set_style_bg_color(line, C_LINE_SOFT, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);

    SettingsDspCtrl *c = register_ctrl(s, ei, pi, pm->type, sl, vl);
    if (c) {
        c->min_val = pm->min_val;
        c->step_val = step;
        c->max_ticks = max_ticks;
        lv_obj_add_event_cb(sl, dsp_param_slider_cb, LV_EVENT_PRESSED, s);
        lv_obj_add_event_cb(sl, dsp_param_slider_cb, LV_EVENT_VALUE_CHANGED, s);
        lv_obj_add_event_cb(sl, dsp_param_slider_cb, LV_EVENT_RELEASED, s);
        lv_obj_add_event_cb(sl, dsp_param_slider_cb, LV_EVENT_PRESS_LOST, s);
    }
    return y + 96;
}

void build_dsp(SettingsUI *s) {
    if (!s) return;
    const MfDspView *v = dsp_view(s);
    if (s->hooks.mf && (!v || !v->present)) (void)mf_dsp_refresh(s->hooks.mf);

    s->pg.dsp.struct_sig = compute_struct_sig(v);
    int y = 12;

    if (!v || !v->present) {
        lv_obj_t *lbl = ui_label_new(s->host, TR(STR_DSP_LOADING), s->fonts->text_base, C_DIM, 24, 36);
        lv_obj_set_width(lbl, UI_SCREEN_W - 48);
        return;
    }
    if (!v->available || v->provider_count == 0) {
        lv_obj_t *card = make_card(s->host, 24, 24, UI_SCREEN_W - 48, 160, 12, C_LINE);
        ui_label_new(card, TR(STR_DSP_NO_PROVIDERS), s->fonts->text_lg, C_STRONG, 20, 22);
        lv_obj_t *sub = ui_label_new(card, TR(STR_DSP_NO_PROVIDERS_SUB), s->fonts->text_sm, C_DIM, 20, 68);
        lv_obj_set_width(sub, UI_SCREEN_W - 88);
        lv_label_set_long_mode(sub, LV_LABEL_LONG_WRAP);
        return;
    }

    char msub[96];
    format_master_sub(v, msub, sizeof(msub));
    SettingsRow mr = add_row(s, y, 96, LV_SYMBOL_AUDIO, TR(STR_DSP_ENABLE), msub, NULL, 0, NULL, NULL);
    ui_label_dot(mr.title, 290, 34, LV_TEXT_ALIGN_LEFT);
    s->pg.dsp.master_sub = mr.sub;
    s->pg.dsp.master_sw = settings_make_switch(s, &mr, v->enabled ? 1 : 0, dsp_master_sw_cb);
    y += 96;

    if (!strcmp(v->state, "error") && v->error[0]) {
        lv_obj_t *ec = make_card(s->host, 24, y + 12, UI_SCREEN_W - 48, 84, 10, C_WARN);
        lv_obj_t *el = ui_label_new(ec, v->error, s->fonts->text_sm, C_WARN, 16, 14);
        lv_obj_set_width(el, UI_SCREEN_W - 80);
        lv_label_set_long_mode(el, LV_LABEL_LONG_WRAP);
        s->pg.dsp.err_label = el;
        y += 104;
    }

    y = add_section(s, y + 16, TR(STR_DSP_PROVIDER));
    const MfDspProviderView *sel = selected_provider(v);
    if (sel) snprintf(s->pg.dsp.provider_id, sizeof(s->pg.dsp.provider_id), "%s", sel->id);

    for (int i = 0; i < v->provider_count; i++) {
        const MfDspProviderView *p = &v->providers[i];
        char psub[96];
        if (p->vendor[0] && p->version[0]) snprintf(psub, sizeof(psub), "%s · %s", p->vendor, p->version);
        else snprintf(psub, sizeof(psub), "%s", p->vendor[0] ? p->vendor : p->version);
        SettingsRow pr = add_row(s, y, 92, NULL, p->name[0] ? p->name : p->id,
                                 psub[0] ? psub : NULL, NULL, 0,
                                 v->provider_count > 1 ? dsp_provider_pick_cb : NULL, s);
        lv_obj_set_user_data(pr.row, (void *)(intptr_t)i);
        ui_label_dot(pr.title, 360, 34, LV_TEXT_ALIGN_LEFT);
        if (sel && !strcmp(sel->id, p->id))
            ui_label_new(pr.row, LV_SYMBOL_OK, s->fonts->icon_lg, C_ACCENT, 424, 30);
        y += 92;
    }
    if (!sel) return;

    y = add_section(s, y + 16, TR(STR_DSP_EFFECTS));
    for (int ei = 0; ei < sel->effect_count; ei++) {
        const MfDspEffectView *ef = &sel->effects[ei];
        char esub[96];
        format_effect_sub(ef, esub, sizeof(esub));
        SettingsRow er = add_row(s, y, 92, NULL, ef->title[0] ? ef->title : ef->id,
                                 esub, NULL, 0, NULL, NULL);
        ui_label_dot(er.title, 340, 34, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *esw = settings_make_switch(s, &er, ef->enabled ? 1 : 0, dsp_effect_sw_cb);
        lv_obj_set_user_data(esw, (void *)(intptr_t)ei);
        s->pg.dsp.eff_sw[ei] = esw;
        s->pg.dsp.eff_sub[ei] = er.sub;
        y += 92;

        if (!ef->enabled && sel->effect_count > 1) continue;
        for (int pi = 0; pi < ef->param_count; pi++) {
            const MfDspParamDesc *pm = &ef->params[pi];
            const char *ptitle = pm->title[0] ? pm->title : pm->key;
            if (pm->type == MF_DSP_PARAM_BOOL) {
                SettingsRow br = add_row(s, y, 80, NULL, ptitle, NULL, NULL, 0, NULL, NULL);
                lv_obj_set_x(br.title, 36);
                ui_label_dot(br.title, 320, 34, LV_TEXT_ALIGN_LEFT);
                lv_obj_t *bsw = settings_make_switch(s, &br, pm->val_num != 0.0 ? 1 : 0, dsp_param_bool_cb);
                (void)register_ctrl(s, ei, pi, pm->type, bsw, NULL);
                y += 80;
            } else if (pm->type == MF_DSP_PARAM_ENUM) {
                SettingsRow cr = add_row(s, y, 80, NULL, ptitle, NULL,
                                         enum_label_for(pm, pm->val_str), 1, dsp_param_enum_cb, s);
                lv_obj_set_x(cr.title, 36);
                (void)register_ctrl(s, ei, pi, pm->type, cr.row, cr.value);
                y += 80;
            } else {
                y = add_slider_ctrl(s, y, ei, pi, pm);
            }
        }
    }

    static const UiStrId r_t[3] = { STR_DSP_ROUTE_MIX, STR_DSP_ROUTE_USBDAC, STR_DSP_ROUTE_BTSINK };
    static const UiStrId r_s[3] = { STR_DSP_ROUTE_MIX_SUB, STR_DSP_ROUTE_USBDAC_SUB, STR_DSP_ROUTE_BTSINK_SUB };
    const int r_v[3] = { v->routes.mix, v->routes.usbdac, v->routes.btsink };
    y = add_section(s, y + 16, TR(STR_DSP_ROUTES_SEC));
    for (int ri = 0; ri < 3; ri++) {
        SettingsRow rr = add_row(s, y, 92, NULL, TR(r_t[ri]), TR(r_s[ri]), NULL, 0, NULL, NULL);
        ui_label_dot(rr.title, 340, 34, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *rsw = settings_make_switch(s, &rr, r_v[ri] ? 1 : 0, dsp_route_sw_cb);
        lv_obj_set_user_data(rsw, (void *)(intptr_t)ri);
        s->pg.dsp.route_sw[ri] = rsw;
        y += 92;
    }

    ui_button(s->host, 24, y + 20, UI_SCREEN_W - 48, 56, TR(STR_DSP_RESET),
              s->fonts->text_base, UI_BTN_OUTLINE, dsp_reset_cb, s);
    y += 88;
    if (sel->is_addon) {
        ui_button(s->host, 24, y, UI_SCREEN_W - 48, 56, TR(STR_DSP_UNINSTALL_BTN),
                  s->fonts->text_base, UI_BTN_DANGER, dsp_uninstall_cb, s);
        y += 68;
    }
    ui_obj_new(s->host, 0, y + 4, UI_SCREEN_W, 20);
}

void refresh_dsp(SettingsUI *s) {
    if (!s || s->page != PAGE_DSP) return;
    if (s->pg.dsp.dragging) { s->pg.dsp.pending_refresh = 1; return; }
    const MfDspView *v = dsp_view(s);
    if (compute_struct_sig(v) != s->pg.dsp.struct_sig) {
        s->pending_scroll = -1;
        settings_build_page(s);
        return;
    }
    if (!v || !v->present || !v->available) return;

    s->pg.dsp.updating = 1;
    if (s->pg.dsp.master_sw) lv_obj_set_state(s->pg.dsp.master_sw, LV_STATE_CHECKED, v->enabled ? 1 : 0);
    if (s->pg.dsp.master_sub) {
        char msub[96];
        format_master_sub(v, msub, sizeof(msub));
        ui_label_set_if_changed(s->pg.dsp.master_sub, msub);
    }
    if (s->pg.dsp.err_label && v->error[0]) ui_label_set_if_changed(s->pg.dsp.err_label, v->error);
    const int r_v[3] = { v->routes.mix, v->routes.usbdac, v->routes.btsink };
    for (int ri = 0; ri < 3; ri++)
        if (s->pg.dsp.route_sw[ri])
            lv_obj_set_state(s->pg.dsp.route_sw[ri], LV_STATE_CHECKED, r_v[ri] ? 1 : 0);

    const MfDspProviderView *sel = selected_provider(v);
    if (sel) {
        for (int ei = 0; ei < sel->effect_count && ei < MF_DSP_MAX_EFFECTS; ei++) {
            const MfDspEffectView *ef = &sel->effects[ei];
            if (s->pg.dsp.eff_sw[ei])
                lv_obj_set_state(s->pg.dsp.eff_sw[ei], LV_STATE_CHECKED, ef->enabled ? 1 : 0);
            if (s->pg.dsp.eff_sub[ei]) {
                char esub[96];
                format_effect_sub(ef, esub, sizeof(esub));
                ui_label_set_if_changed(s->pg.dsp.eff_sub[ei], esub);
            }
        }
        for (int ci = 0; ci < s->pg.dsp.ctrl_count; ci++) {
            const SettingsDspCtrl *c = &s->pg.dsp.ctrls[ci];
            if (c->effect_idx >= sel->effect_count) continue;
            const MfDspEffectView *ef = &sel->effects[c->effect_idx];
            if (c->param_idx >= ef->param_count) continue;
            const MfDspParamDesc *pm = &ef->params[c->param_idx];
            if (c->type == MF_DSP_PARAM_BOOL && c->widget) {
                lv_obj_set_state(c->widget, LV_STATE_CHECKED, pm->val_num != 0.0 ? 1 : 0);
            } else if (c->type == MF_DSP_PARAM_ENUM && c->val_label) {
                ui_label_set_if_changed(c->val_label, enum_label_for(pm, pm->val_str));
            } else if (c->widget) {
                int tick = param_val_to_tick(pm->val_num, c->min_val, c->step_val, c->max_ticks);
                if (lv_slider_get_value(c->widget) != tick)
                    lv_slider_set_value(c->widget, tick, LV_ANIM_OFF);
                if (c->val_label) {
                    char vbuf[32];
                    format_param_num(pm, pm->val_num, vbuf, sizeof(vbuf));
                    ui_label_set_if_changed(c->val_label, vbuf);
                }
            }
        }
    }
    s->pg.dsp.updating = 0;
}

void settings_ui_refresh_dsp(SettingsUI *s) {
    if (!s || !s->visible) return;
    if (s->page == PAGE_DSP) {
        refresh_dsp(s);
    } else if (s->page == PAGE_SOUND && s->pg.sound.dsp_row.value) {
        char buf[48];
        settings_dsp_summary(s, buf, sizeof(buf));
        ui_label_set_if_changed(s->pg.sound.dsp_row.value, buf);
    }
}
