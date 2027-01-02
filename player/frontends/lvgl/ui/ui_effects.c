/* ui_effects.c - see ui_effects.h. */
#include "frontends/lvgl/ui/ui_effects.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "shared/i18n.h"

static MfClient *g_mf;

void ui_effects_bind(MfClient *mf) { g_mf = mf; }

static const MfDspView *view(void) { return g_mf ? mf_dsp_view(g_mf) : NULL; }

void ui_effects_want(void) {
    const MfDspView *v = view();
    if (g_mf && (!v || !v->present)) (void)mf_dsp_refresh(g_mf);
}

const MfDspProviderView *ui_effects_provider_of(const MfDspView *v) {
    if (!v || v->provider_count <= 0) return NULL;
    for (int i = 0; v->selected_provider[0] && i < v->provider_count; i++)
        if (!strcmp(v->providers[i].id, v->selected_provider))
            return &v->providers[i];
    return &v->providers[0];
}

const MfDspProviderView *ui_effects_provider(void) {
    const MfDspView *v = view();
    return v && v->present && v->available ? ui_effects_provider_of(v) : NULL;
}

int ui_effects_on(const MfDspEffectView *ef) {
    const MfDspView *v = view();
    return v && v->enabled && ef && ef->enabled;
}

int ui_effects_set(int index, int on) {
    const MfDspView *v = view();
    const MfDspProviderView *p = ui_effects_provider();
    if (!p || index < 0 || index >= p->effect_count) return -1;
    MfOpId op = 0;
    for (int i = 0; on && !v->enabled && i < p->effect_count; i++)
        if (i != index && p->effects[i].enabled &&
            mf_cmd_dsp_set_effect(g_mf, p->id, p->effects[i].id, true, false,
                                  NULL, 0, &op) != MF_OK) return -1;
    if (mf_cmd_dsp_set_effect(g_mf, p->id, p->effects[index].id, true, on != 0,
                              NULL, 0, &op) != MF_OK) return -1;
    if (on && !v->enabled && mf_cmd_dsp_set_enabled(g_mf, true, &op) != MF_OK)
        return -1;
    return 0;
}

void ui_effects_names(char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    buf[0] = 0;
    const MfDspProviderView *p = ui_effects_provider();
    for (int i = 0; p && i < p->effect_count; i++) {
        const MfDspEffectView *ef = &p->effects[i];
        const char *name = ef->title[0] ? ef->title : ef->id;
        /* A remark in brackets stays on the effect's own row. */
        const char *note = strstr(name, " (");
        const int len = note && note != name ? (int)(note - name) : (int)strlen(name);
        const size_t n = strlen(buf);
        if (!ui_effects_on(ef) || n + (size_t)len + 2 >= cap) continue;
        snprintf(buf + n, cap - n, "%s%.*s", n ? ", " : "", len, name);
    }
}

const char *ui_effects_idle_text(void) {
    const MfDspProviderView *p = ui_effects_provider();
    const char *why = NULL;
    for (int i = 0; p && i < p->effect_count; i++) {
        if (!ui_effects_on(&p->effects[i])) continue;
        if (strcmp(p->effects[i].effective_state, "bypassed") != 0) return NULL;
        why = ui_effects_bypass_text(p->effects[i].bypass_reason);
    }
    return why;
}

int ui_effects_out_rate(void) {
    const MfDspView *v = view();
    return v && !strcmp(v->state, "active") ? v->out_rate : 0;
}

int ui_eq_shapes(const MfEqView *eq) {
    if (!eq->present || eq->state != 2) return 0;
    if (!eq->preamp_auto && fabs(eq->preamp_db) >= 0.05) return 1;
    for (int i = 0; i < eq->band_count && i < MF_EQ_BANDS; i++)
        if (eq->bands[i].on && fabs(eq->bands[i].gain_db) >= 0.05) return 1;
    return 0;
}

const char *ui_effects_bypass_text(const char *reason) {
    if (!reason || !reason[0]) return TR(STR_DSP_STATE_BYPASSED);
    if (!strcmp(reason, "unsupported_format")) return TR(STR_DSP_BYPASS_FORMAT);
    if (!strcmp(reason, "route_unsupported")) return TR(STR_DSP_BYPASS_ROUTE);
    if (!strcmp(reason, "calibration_active")) return TR(STR_DSP_BYPASS_CAL);
    if (!strcmp(reason, "mix_mode")) return TR(STR_DSP_BYPASS_MIX);
    if (!strcmp(reason, "provider_unavailable")) return TR(STR_DSP_BYPASS_UNAVAIL);
    return TR(STR_DSP_STATE_BYPASSED);
}
