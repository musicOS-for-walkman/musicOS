/* eq_model.c - see eq_model.h. */
#include "eq_math.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define EQ_PI 3.14159265358979323846

static const double kDefaultFc[EQ_BANDS] = {80.0, 250.0, 1000.0, 4000.0, 12000.0};
static const double kDefaultQ[EQ_BANDS]  = {0.70, 1.00, 1.00, 1.00, 0.70};
static const EqType kDefaultType[EQ_BANDS] = {
    EQ_TYPE_LS, EQ_TYPE_PK, EQ_TYPE_PK, EQ_TYPE_PK, EQ_TYPE_HS
};

static const struct {
    const char *name;
    double bass;
    double mid;
    double treble;
} kPresets[EQ_PRESET_COUNT] = {
    {"@i18n:EQ_PRESET_FLAT", 0.0, 0.0, 0.0},
    {"@i18n:EQ_PRESET_BASS", 5.0, 0.0, 0.0},
    {"@i18n:EQ_PRESET_VOCAL", -1.0, 2.5, 1.0},
    {"@i18n:EQ_PRESET_TREBLE", 0.0, 0.0, 4.0},
};

static double clampd(double v, double lo, double hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void eq_state_init(EqState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->view = EQ_VIEW_SIMPLE;
    st->family = EQ_FAMILY_44K1;
    st->preamp_auto = 1;
    st->preamp_manual = -3.0;
    for (int i = 0; i < EQ_BANDS; i++) {
        st->band[i].type = kDefaultType[i];
        st->band[i].fc = kDefaultFc[i];
        st->band[i].q = kDefaultQ[i];
        st->band[i].gain = 0.0;
        st->band[i].on = 1;
    }
}

void eq_state_demo(EqState *st) {
    if (!st) return;
    eq_state_init(st);
    static const EqBand demo[EQ_BANDS] = {
        {EQ_TYPE_LS, 70.0, 0.70, 4.0, 1},
        {EQ_TYPE_PK, 320.0, 1.20, -2.0, 1},
        {EQ_TYPE_PK, 1100.0, 1.00, 1.5, 1},
        {EQ_TYPE_PK, 5200.0, 2.20, -3.0, 1},
        {EQ_TYPE_HS, 10500.0, 0.70, 2.0, 1},
    };
    memcpy(st->band, demo, sizeof(demo));
    st->dirty = 1;
}

EqCoef eq_biquad(const EqBand *band, double fs) {
    EqCoef c = {1.0, 0.0, 0.0, 0.0, 0.0};
    if (!band || fs <= 0.0) return c;

    double gain = band->gain;
    double q = band->q > 0.0 ? band->q : 1.0;
    double fc = clampd(band->fc, 1.0, fs * 0.499);
    double A = pow(10.0, gain / 40.0);
    double w0 = 2.0 * EQ_PI * fc / fs;
    double cw = cos(w0), sw = sin(w0);
    double alpha = sw / (2.0 * q);
    double b0, b1, b2, a0, a1, a2;

    switch (band->type) {
    case EQ_TYPE_LS: {
        double ap1 = A + 1.0, am1 = A - 1.0;
        double sq = 2.0 * sqrt(A) * alpha;
        b0 = A * (ap1 - am1 * cw + sq);
        b1 = 2.0 * A * (am1 - ap1 * cw);
        b2 = A * (ap1 - am1 * cw - sq);
        a0 = ap1 + am1 * cw + sq;
        a1 = -2.0 * (am1 + ap1 * cw);
        a2 = ap1 + am1 * cw - sq;
        break;
    }
    case EQ_TYPE_HS: {
        double ap1 = A + 1.0, am1 = A - 1.0;
        double sq = 2.0 * sqrt(A) * alpha;
        b0 = A * (ap1 + am1 * cw + sq);
        b1 = -2.0 * A * (am1 + ap1 * cw);
        b2 = A * (ap1 + am1 * cw - sq);
        a0 = ap1 - am1 * cw + sq;
        a1 = 2.0 * (am1 - ap1 * cw);
        a2 = ap1 - am1 * cw - sq;
        break;
    }
    case EQ_TYPE_NOTCH:
        b0 = 1.0;
        b1 = -2.0 * cw;
        b2 = 1.0;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cw;
        a2 = 1.0 - alpha;
        break;
    case EQ_TYPE_AP:
        b0 = 1.0 - alpha;
        b1 = -2.0 * cw;
        b2 = 1.0 + alpha;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cw;
        a2 = 1.0 - alpha;
        break;
    case EQ_TYPE_PK:
    default:
        b0 = 1.0 + alpha * A;
        b1 = -2.0 * cw;
        b2 = 1.0 - alpha * A;
        a0 = 1.0 + alpha / A;
        a1 = -2.0 * cw;
        a2 = 1.0 - alpha / A;
        break;
    }

    if (a0 == 0.0 || !isfinite(a0)) return c;
    c.b0 = b0 / a0;
    c.b1 = b1 / a0;
    c.b2 = b2 / a0;
    c.a1 = a1 / a0;
    c.a2 = a2 / a0;
    return c;
}

double eq_response_db(const EqCoef *c, double f, double fs) {
    if (!c || f <= 0.0 || fs <= 0.0) return 0.0;
    double w = 2.0 * EQ_PI * f / fs;
    double cw = cos(w), sw = sin(w);
    double c2 = cos(2.0 * w), s2 = sin(2.0 * w);
    double nr = c->b0 + c->b1 * cw + c->b2 * c2;
    double ni = -(c->b1 * sw + c->b2 * s2);
    double dr = 1.0 + c->a1 * cw + c->a2 * c2;
    double di = -(c->a1 * sw + c->a2 * s2);
    double n = nr * nr + ni * ni;
    double d = dr * dr + di * di;
    if (n < 1e-24) n = 1e-24;
    if (d < 1e-24) d = 1e-24;
    return 10.0 * log10(n / d);
}

int eq_is_stable(const EqCoef *c) {
    if (!c) return 0;
    if (!isfinite(c->a1) || !isfinite(c->a2)) return 0;
    double disc = c->a1 * c->a1 - 4.0 * c->a2;
    if (disc >= 0.0) {
        double r1 = (-c->a1 + sqrt(disc)) / 2.0;
        double r2 = (-c->a1 - sqrt(disc)) / 2.0;
        return fabs(r1) < 1.0 - 1e-9 && fabs(r2) < 1.0 - 1e-9;
    }
    return fabs(c->a2) < 1.0 - 1e-9;
}

long long eq_q37(double v) {
    if (!isfinite(v)) return 0;
    return (long long)llround(v * EQ_Q37_SCALE);
}

int eq_is_encodable(const EqCoef *c) {
    if (!c) return 0;
    const double v[5] = {c->b0, c->b1, c->b2, c->a1, c->a2};
    for (int i = 0; i < 5; i++) {
        double q = (double)eq_q37(v[i]);
        if (!isfinite(v[i]) || fabs(q) >= 549755813888.0) /* 2^39 */
            return 0;
    }
    return 1;
}

void eq_hex40(long long v, char out[11]) {
    if (!out) return;
    unsigned long long u = (unsigned long long)v & 0xFFFFFFFFFFULL;
    snprintf(out, 11, "%010llX", u);
}

void eq_compute_chain(const EqState *st, EqChain *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!st) return;

    out->fs = eq_family_fs(st->family);
    for (int i = 0; i < EQ_GRID_N; i++) {
        double t = (double)i / (double)(EQ_GRID_N - 1);
        out->grid[i] = 20.0 * pow(1000.0, t);
    }

    for (int b = 0; b < EQ_BANDS; b++) {
        out->coef[b] = eq_biquad(&st->band[b], out->fs);
        out->enabled[b] = st->band[b].on ? 1 : 0;
        if (out->enabled[b]) out->enabled_count++;
        for (int i = 0; i < EQ_GRID_N; i++)
            out->section_db[b][i] = eq_response_db(&out->coef[b],
                                                    out->grid[i], out->fs);
    }

    double raw_peak = -INFINITY;
    for (int i = 0; i < EQ_GRID_N; i++) {
        double sum = 0.0;
        for (int b = 0; b < EQ_BANDS; b++)
            if (out->enabled[b]) sum += out->section_db[b][i];
        out->combined[i] = sum;
        if (sum > raw_peak) raw_peak = sum;
    }
    if (!isfinite(raw_peak)) raw_peak = 0.0;
    out->raw_peak = raw_peak;

    if (st->preamp_auto) {
        /* Keep 1 dB of safety headroom instead of the old 3 dB.  A flat
         * curve is therefore -1 dB; the player's loudness compensation can
         * make that up in the hardware volume without eating 3 dB of level. */
        const double target = -1.0;
        out->preamp = raw_peak > target
                          ? clampd(target - raw_peak, -24.0, 0.0)
                          : 0.0;
    }
    else
        out->preamp = clampd(st->preamp_manual, -24.0, 0.0);

    double peak = out->preamp;
    for (int i = 0; i < EQ_GRID_N; i++) {
        out->combined[i] += out->preamp;
        if (out->combined[i] > peak) peak = out->combined[i];
    }
    out->peak = peak;
}

double eq_family_fs(EqFamily f) {
    return f == EQ_FAMILY_48K ? 192000.0 : 176400.0;
}

const char *eq_family_label(EqFamily f) {
    return f == EQ_FAMILY_48K ? "@i18n:EQ_FAM_48K" : "@i18n:EQ_FAM_44K1";
}

const char *eq_clock_label(EqFamily f) {
    return f == EQ_FAMILY_48K ? "192 kHz" : "176.4 kHz";
}

const char *eq_type_name(EqType t) {
    switch (t) {
    case EQ_TYPE_LS: return "@i18n:EQ_TYPE_LS";
    case EQ_TYPE_PK: return "@i18n:EQ_TYPE_PK";
    case EQ_TYPE_HS: return "@i18n:EQ_TYPE_HS";
    case EQ_TYPE_NOTCH: return "@i18n:EQ_TYPE_NOTCH";
    case EQ_TYPE_AP: return "@i18n:EQ_TYPE_AP";
    default: return "@i18n:EQ_TYPE_PK";
    }
}

void eq_fmt_hz(double f, char *buf, size_t n) {
    if (!buf || n == 0) return;
    if (!isfinite(f) || f <= 0.0) {
        snprintf(buf, n, "—");
        return;
    }
    if (f >= 10000.0) {
        double k = f / 1000.0;
        if (fabs(k - round(k)) < 0.05) snprintf(buf, n, "%.0f kHz", k);
        else snprintf(buf, n, "%.1f kHz", k);
    } else if (f >= 1000.0) {
        char num[24];
        snprintf(num, sizeof(num), "%.2f", f / 1000.0);
        size_t len = strlen(num);
        while (len > 1 && num[len - 1] == '0' && strchr(num, '.'))
            num[--len] = 0;
        if (len > 1 && num[len - 1] == '.') num[--len] = 0;
        snprintf(buf, n, "%s kHz", num);
    } else if (f >= 100.0) {
        snprintf(buf, n, "%.0f Hz", f);
    } else if (fabs(f - round(f)) < 0.05) {
        snprintf(buf, n, "%.0f Hz", f);
    } else {
        snprintf(buf, n, "%.1f Hz", f);
    }
}

void eq_fmt_db(double db, char *buf, size_t n) {
    if (!buf || n == 0) return;
    if (!isfinite(db)) db = 0.0;
    if (db > 0.0005) snprintf(buf, n, "+%.1f", db);
    else snprintf(buf, n, "%.1f", db);
}

double eq_knob_value(const EqState *st, int knob) {
    if (!st) return 0.0;
    if (knob == 0) return st->band[0].gain;
    if (knob == 1) return st->band[2].gain;
    if (knob == 2) return st->band[4].gain;
    return 0.0;
}

void eq_set_knob(EqState *st, int knob, double value) {
    if (!st) return;
    value = clampd(round(value * 10.0) / 10.0, -12.0, 12.0);
    if (knob == 0) {
        st->band[0].gain = value;
        st->band[1].gain = clampd(value * 0.5, -12.0, 12.0);
    } else if (knob == 1) {
        st->band[2].gain = value;
    } else if (knob == 2) {
        st->band[4].gain = value;
        st->band[3].gain = clampd(value * 0.5, -12.0, 12.0);
    } else {
        return;
    }
    st->dirty = 1;
}

const char *eq_preset_name(int preset) {
    if (preset < 0 || preset >= EQ_PRESET_COUNT) return "@i18n:EQ_PRESET_CUSTOM";
    return kPresets[preset].name;
}

int eq_active_preset(const EqState *st) {
    if (!st) return -1;
    double bass = eq_knob_value(st, 0);
    double mid = eq_knob_value(st, 1);
    double treble = eq_knob_value(st, 2);
    for (int i = 0; i < EQ_PRESET_COUNT; i++) {
        if (fabs(bass - kPresets[i].bass) < 0.05 &&
            fabs(mid - kPresets[i].mid) < 0.05 &&
            fabs(treble - kPresets[i].treble) < 0.05)
            return i;
    }
    return -1;
}

void eq_apply_preset(EqState *st, int preset) {
    if (!st || preset < 0 || preset >= EQ_PRESET_COUNT) return;
    double bass = kPresets[preset].bass;
    double treble = kPresets[preset].treble;
    st->band[0].gain = bass;
    st->band[1].gain = clampd(bass * 0.5, -12.0, 12.0);
    st->band[2].gain = kPresets[preset].mid;
    st->band[3].gain = clampd(treble * 0.5, -12.0, 12.0);
    st->band[4].gain = treble;
    st->dirty = 1;
}

void eq_reset_flat(EqState *st) {
    if (!st) return;
    for (int i = 0; i < EQ_BANDS; i++) st->band[i].gain = 0.0;
    st->dirty = 1;
}

const char *eq_validate(const EqState *st, const EqChain *chain,
                        char *buf, size_t n) {
    if (!st || !chain || !buf || n == 0) return "@i18n:EQ_INVALID";
    for (int i = 0; i < EQ_BANDS; i++) {
        if (!st->band[i].on) continue;
        const EqCoef *c = &chain->coef[i];
        if (!isfinite(c->b0) || !isfinite(c->b1) || !isfinite(c->b2) ||
            !isfinite(c->a1) || !isfinite(c->a2)) {
            snprintf(buf, n, "@i18n:EQ_BAND_INVALID|%d", i + 1);
            return buf;
        }
        if (!eq_is_encodable(c)) {
            snprintf(buf, n, "@i18n:EQ_BAND_Q37|%d", i + 1);
            return buf;
        }
        if (!eq_is_stable(c)) {
            snprintf(buf, n, "@i18n:EQ_BAND_UNSTABLE|%d", i + 1);
            return buf;
        }
    }
    if (chain->peak > 0.5) {
        snprintf(buf, n, "@i18n:EQ_PEAK_HIGH|%.1f", chain->peak);
        return buf;
    }
    return NULL;
}
