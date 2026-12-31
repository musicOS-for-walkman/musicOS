// SPDX-License-Identifier: MIT
/* reverb_core.c - pure C99 Freeverb-style stereo reverb (RFC-0004). */
#include "reverb_core.h"

#include <math.h>
#include <string.h>

/* Classic Jezar Freeverb delay tunings at 44.1 kHz (prime-like lengths). */
static const int g_comb_44k[REVERB_NUM_COMBS] = {
    1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617
};
static const int g_ap_44k[REVERB_NUM_ALLPASSES] = {
    556, 441, 341, 225
};
static const int g_stereo_spread_44k = 23;

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline float undenorm(float v) {
    /* Flush tiny subnormals to 0 to keep Cortex-A7 VFP fast during silent tails. */
    return (fabsf(v) < 1e-20f) ? 0.0f : v;
}

void reverb_params_apply_preset(ReverbParams *p, ReverbPreset preset) {
    if (!p) return;
    p->preset = preset;
    switch (preset) {
    case REVERB_PRESET_ROOM:
        p->room_size = 0.50f;
        p->damping = 0.50f;
        p->wet_pct = 25;
        p->pre_delay_ms = 12;
        p->freeze = 0;
        break;
    case REVERB_PRESET_HALL:
        p->room_size = 0.82f;
        p->damping = 0.35f;
        p->wet_pct = 38;
        p->pre_delay_ms = 28;
        p->freeze = 0;
        break;
    case REVERB_PRESET_STUDIO:
        p->room_size = 0.35f;
        p->damping = 0.65f;
        p->wet_pct = 18;
        p->pre_delay_ms = 6;
        p->freeze = 0;
        break;
    case REVERB_PRESET_CUSTOM:
    default:
        break;
    }
}

void reverb_params_default(ReverbParams *p) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    reverb_params_apply_preset(p, REVERB_PRESET_ROOM);
}

const char *reverb_preset_name(ReverbPreset preset) {
    switch (preset) {
    case REVERB_PRESET_ROOM:   return "room";
    case REVERB_PRESET_HALL:   return "hall";
    case REVERB_PRESET_STUDIO: return "studio";
    case REVERB_PRESET_CUSTOM: return "custom";
    default:                   return "custom";
    }
}

int reverb_preset_parse(const char *name, ReverbPreset *out) {
    if (!name || !out) return -1;
    if (strcmp(name, "room") == 0) { *out = REVERB_PRESET_ROOM; return 0; }
    if (strcmp(name, "hall") == 0) { *out = REVERB_PRESET_HALL; return 0; }
    if (strcmp(name, "studio") == 0) { *out = REVERB_PRESET_STUDIO; return 0; }
    if (strcmp(name, "custom") == 0) { *out = REVERB_PRESET_CUSTOM; return 0; }
    return -1;
}

static void reverb_update_coeffs(ReverbState *st) {
    const ReverbParams *p = &st->params;
    float room = clampf(p->room_size, 0.0f, 1.0f);
    float damp = clampf(p->damping, 0.0f, 1.0f);
    float wet = (float)clampi(p->wet_pct, 0, 100) * 0.01f;

    /* -1.5 dB headroom (~0.841) keeps full-scale masters from clipping on peaks. */
    const float headroom = 0.8414f;
    if (p->freeze) {
        st->feedback = 1.0f;
        st->damp1 = 0.0f;
        st->damp2 = 1.0f;
        st->input_gain = 0.0f;
    } else {
        st->feedback = 0.70f + room * 0.28f;
        st->damp1 = damp * 0.45f;
        st->damp2 = 1.0f - st->damp1;
        st->input_gain = 0.015f;
    }

    st->wet_gain = wet * 2.4f * headroom;
    st->dry_gain = (1.0f - wet * 0.35f) * headroom;

    int pd = (int)(((uint64_t)st->sample_rate * (uint64_t)clampi(p->pre_delay_ms, 0, REVERB_MAX_PREDELAY_MS)) / 1000u);
    if (pd >= (int)REVERB_MAX_PREDELAY) pd = (int)REVERB_MAX_PREDELAY - 1;
    st->pre_delay_frames = pd;
}

void reverb_reset(ReverbState *st) {
    if (!st) return;
    for (int i = 0; i < REVERB_NUM_COMBS; i++) {
        memset(st->comb_l[i].buf, 0, (size_t)st->comb_l[i].len * sizeof(float));
        memset(st->comb_r[i].buf, 0, (size_t)st->comb_r[i].len * sizeof(float));
        st->comb_l[i].idx = 0;
        st->comb_r[i].idx = 0;
        st->comb_l[i].filter_store = 0.0f;
        st->comb_r[i].filter_store = 0.0f;
    }
    for (int i = 0; i < REVERB_NUM_ALLPASSES; i++) {
        memset(st->ap_l[i].buf, 0, (size_t)st->ap_l[i].len * sizeof(float));
        memset(st->ap_r[i].buf, 0, (size_t)st->ap_r[i].len * sizeof(float));
        st->ap_l[i].idx = 0;
        st->ap_r[i].idx = 0;
    }
    memset(st->pre_l, 0, sizeof(st->pre_l));
    memset(st->pre_r, 0, sizeof(st->pre_r));
    st->pre_idx = 0;
}

void reverb_init(ReverbState *st, uint32_t sample_rate, const ReverbParams *p) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    if (sample_rate < 8000u) sample_rate = 44100u;
    if (sample_rate > REVERB_MAX_RATE) sample_rate = REVERB_MAX_RATE;
    st->sample_rate = sample_rate;

    double scale = (double)sample_rate / 44100.0;
    int spread = (int)llround((double)g_stereo_spread_44k * scale);
    if (spread < 1) spread = 1;

    for (int i = 0; i < REVERB_NUM_COMBS; i++) {
        int len_l = (int)llround((double)g_comb_44k[i] * scale);
        int len_r = len_l + spread;
        st->comb_l[i].len = clampi(len_l, 16, REVERB_MAX_COMB_LEN - 1);
        st->comb_r[i].len = clampi(len_r, 16, REVERB_MAX_COMB_LEN - 1);
    }
    for (int i = 0; i < REVERB_NUM_ALLPASSES; i++) {
        int len_l = (int)llround((double)g_ap_44k[i] * scale);
        int len_r = len_l + spread;
        st->ap_l[i].len = clampi(len_l, 8, REVERB_MAX_AP_LEN - 1);
        st->ap_r[i].len = clampi(len_r, 8, REVERB_MAX_AP_LEN - 1);
    }

    if (p) st->params = *p;
    else reverb_params_default(&st->params);
    reverb_set_params(st, &st->params);
    reverb_reset(st);
}

void reverb_set_params(ReverbState *st, const ReverbParams *p) {
    if (!st || !p) return;
    st->params.preset = p->preset;
    st->params.room_size = clampf(p->room_size, 0.0f, 1.0f);
    st->params.damping = clampf(p->damping, 0.0f, 1.0f);
    st->params.wet_pct = clampi(p->wet_pct, 0, 100);
    st->params.pre_delay_ms = clampi(p->pre_delay_ms, 0, REVERB_MAX_PREDELAY_MS);
    st->params.freeze = p->freeze ? 1 : 0;
    reverb_update_coeffs(st);
}

static inline float process_comb(ReverbComb *c, float input,
                                 float feedback, float damp1, float damp2) {
    float out = c->buf[c->idx];
    c->filter_store = undenorm(out * damp2 + c->filter_store * damp1);
    c->buf[c->idx] = undenorm(input + c->filter_store * feedback);
    if (++c->idx >= c->len) c->idx = 0;
    return out;
}

static inline float process_allpass(ReverbAllpass *ap, float input) {
    float bufout = ap->buf[ap->idx];
    float out = -input + bufout;
    ap->buf[ap->idx] = undenorm(input + bufout * 0.5f);
    if (++ap->idx >= ap->len) ap->idx = 0;
    return out;
}

static inline void reverb_step(ReverbState *st, float in_l, float in_r,
                               float *out_l, float *out_r) {
    float pd_l = in_l;
    float pd_r = in_r;
    if (st->pre_delay_frames > 0) {
        int r_idx = st->pre_idx - st->pre_delay_frames;
        if (r_idx < 0) r_idx += (int)REVERB_MAX_PREDELAY;
        pd_l = st->pre_l[r_idx];
        pd_r = st->pre_r[r_idx];
        st->pre_l[st->pre_idx] = in_l;
        st->pre_r[st->pre_idx] = in_r;
        if (++st->pre_idx >= (int)REVERB_MAX_PREDELAY) st->pre_idx = 0;
    }

    float mono = (pd_l + pd_r) * st->input_gain;
    float acc_l = 0.0f;
    float acc_r = 0.0f;
    const float fb = st->feedback;
    const float d1 = st->damp1;
    const float d2 = st->damp2;

    for (int i = 0; i < REVERB_NUM_COMBS; i++) {
        acc_l += process_comb(&st->comb_l[i], mono, fb, d1, d2);
        acc_r += process_comb(&st->comb_r[i], mono, fb, d1, d2);
    }
    for (int i = 0; i < REVERB_NUM_ALLPASSES; i++) {
        acc_l = process_allpass(&st->ap_l[i], acc_l);
        acc_r = process_allpass(&st->ap_r[i], acc_r);
    }

    /* Blend stereo wet with moderate cross-width (0.85 direct + 0.15 cross). */
    float wet_l = (acc_l * 0.85f + acc_r * 0.15f) * st->wet_gain;
    float wet_r = (acc_r * 0.85f + acc_l * 0.15f) * st->wet_gain;
    *out_l = in_l * st->dry_gain + wet_l;
    *out_r = in_r * st->dry_gain + wet_r;
}

int reverb_process_f32(ReverbState *st, const float *in, float *out, size_t frames) {
    if (!st || !in || !out || frames == 0) return 0;
    int clipped = 0;
    for (size_t i = 0; i < frames; i++) {
        float l = 0.0f, r = 0.0f;
        reverb_step(st, in[i * 2u], in[i * 2u + 1u], &l, &r);
        if (l > 1.0f) { l = 1.0f; clipped = 1; }
        else if (l < -1.0f) { l = -1.0f; clipped = 1; }
        if (r > 1.0f) { r = 1.0f; clipped = 1; }
        else if (r < -1.0f) { r = -1.0f; clipped = 1; }
        out[i * 2u] = l;
        out[i * 2u + 1u] = r;
    }
    return clipped;
}

int reverb_process_s32(ReverbState *st, const int32_t *in, int32_t *out, size_t frames) {
    if (!st || !in || !out || frames == 0) return 0;
    const float to_f = 1.0f / 2147483648.0f;
    const double to_i = 2147483648.0;
    int clipped = 0;
    for (size_t i = 0; i < frames; i++) {
        float in_l = (float)in[i * 2u] * to_f;
        float in_r = (float)in[i * 2u + 1u] * to_f;
        float l = 0.0f, r = 0.0f;
        reverb_step(st, in_l, in_r, &l, &r);

        if (l >= 1.0f) { if (l > 1.0f) clipped = 1; out[i * 2u] = INT32_MAX; }
        else if (l <= -1.0f) { if (l < -1.0f) clipped = 1; out[i * 2u] = INT32_MIN; }
        else out[i * 2u] = (int32_t)llround((double)l * to_i);

        if (r >= 1.0f) { if (r > 1.0f) clipped = 1; out[i * 2u + 1u] = INT32_MAX; }
        else if (r <= -1.0f) { if (r < -1.0f) clipped = 1; out[i * 2u + 1u] = INT32_MIN; }
        else out[i * 2u + 1u] = (int32_t)llround((double)r * to_i);
    }
    return clipped;
}
