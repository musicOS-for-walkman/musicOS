/* eq_frontend.c - see eq_frontend.h (ADR-0100 Phase 3d). */
#define _GNU_SOURCE
#include "frontends/lvgl/eq/eq_frontend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shared/i18n.h"
#include "shared/pathcfg.h"

#include "musicos_frontend/mf.h"

struct EqBackend {
    char dir[512];
    int stage;          /* 0=idle, 1=eq.set_curve, 2=eq.apply / eq.restore */
    MfOpId op;
    int done;
    int ok;
    char msg[192];
};

static MfClient *g_eq_client;

void ui_eq_bind(MfClient *client) { g_eq_client = client; }

EqBackend *ui_eq_create(const char *workdir) {
    EqBackend *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    if (workdir && workdir[0])
        snprintf(b->dir, sizeof(b->dir), "%s", workdir);
    else
        snprintf(b->dir, sizeof(b->dir), "%s/eq", music_config_dir());
    return b;
}

void ui_eq_destroy(EqBackend *b) { free(b); }

static void copy_curve(const MfEqView *src, EqState *st) {
    eq_state_init(st);
    if (!src) return;
    st->family = src->family == EQ_FAMILY_48K ? EQ_FAMILY_48K : EQ_FAMILY_44K1;
    st->view = src->view ? EQ_VIEW_PRO : EQ_VIEW_SIMPLE;
    st->preamp_auto = src->preamp_auto ? 1 : 0;
    st->preamp_manual = src->preamp_db;
    st->dirty = src->dirty ? 1 : 0;
    for (int i = 0; i < src->band_count && i < EQ_BANDS; i++) {
        const MfEqBand *b = &src->bands[i];
        st->band[i].type = (EqType)b->type;
        st->band[i].fc = b->fc;
        st->band[i].q = b->q;
        st->band[i].gain = b->gain_db;
        st->band[i].on = b->on ? 1 : 0;
    }
}

static int eq_submit_curve(EqBackend *b, const EqState *st) {
    if (!b || !st || !g_eq_client) return -1;
    MfEqView curve;
    memset(&curve, 0, sizeof(curve));
    curve.band_count = EQ_BANDS;
    curve.view = st->view == EQ_VIEW_PRO ? 1 : 0;
    curve.preamp_auto = st->preamp_auto != 0;
    curve.preamp_db = st->preamp_manual;
    for (int i = 0; i < EQ_BANDS; i++) {
        curve.bands[i].index = i;
        curve.bands[i].type = (MfEqBandType)st->band[i].type;
        curve.bands[i].fc = st->band[i].fc;
        curve.bands[i].q = st->band[i].q;
        curve.bands[i].gain_db = st->band[i].gain;
        curve.bands[i].on = st->band[i].on != 0;
    }
    MfOpId op = 0;
    if (mf_cmd_eq_set_curve(g_eq_client, &curve, &op) != MF_OK) {
        snprintf(b->msg, sizeof(b->msg), "%s", TR(STR_EQ_ERR_SUBMIT_CURVE));
        return -1;
    }
    b->stage = 1;
    b->op = op;
    b->done = 0;
    b->ok = 0;
    b->msg[0] = 0;
    return 0;
}

int ui_eq_available(const EqBackend *b) {
    (void)b;
    const MfView *v = (g_eq_client ? mf_view(g_eq_client) : NULL);
    return v ? (v->eq.present && v->eq.available) : 0;
}

EqBackendState ui_eq_state(const EqBackend *b) {
    (void)b;
    const MfView *v = (g_eq_client ? mf_view(g_eq_client) : NULL);
    if (!v || !v->eq.present || !v->eq.available) return EQ_BACKEND_UNAVAILABLE;
    switch (v->eq.state) {
    case EQ_BACKEND_READY: return EQ_BACKEND_READY;
    case EQ_BACKEND_APPLIED: return EQ_BACKEND_APPLIED;
    case EQ_BACKEND_ERROR: return EQ_BACKEND_ERROR;
    default: return EQ_BACKEND_READY;
    }
}

const char *ui_eq_message(const EqBackend *b) {
    static char loc[192];
    if (!g_eq_client) return TR(STR_EQ_NO_DAEMON);
    const MfView *v = mf_view(g_eq_client);
    if (v && v->eq.present && v->eq.message[0])
        return i18n_localize(v->eq.message, loc, sizeof(loc));
    return ui_eq_available(b) ? TR(STR_EQ_HW_READY) : TR(STR_EQ_HW_UNAVAILABLE);
}

int ui_eq_has_stock(const EqBackend *b) {
    (void)b;
    const MfView *v = (g_eq_client ? mf_view(g_eq_client) : NULL);
    return (v && v->eq.present && v->eq.has_stock) ? 1 : 0;
}

double ui_eq_applied_comp_db(const EqBackend *b) {
    (void)b;
    const MfView *v = (g_eq_client ? mf_view(g_eq_client) : NULL);
    return (v && v->eq.present) ? v->eq.applied_comp_db : 0.0;
}

const char *ui_eq_dir(const EqBackend *b) { return b ? b->dir : ""; }
const uint8_t *ui_eq_last_table(const EqBackend *b) { (void)b; return NULL; }

int ui_eq_apply(EqBackend *b, const EqState *st, char *err, size_t errn) {
    int rc = eq_submit_curve(b, st);
    if (rc != 0 && err && errn)
        snprintf(err, errn, "%s", b ? b->msg : "eq apply failed");
    return rc;
}

int ui_eq_restore(EqBackend *b, char *err, size_t errn) {
    if (!b || !g_eq_client) {
        if (err && errn) snprintf(err, errn, "%s", TR(STR_EQ_NO_DAEMON));
        return -1;
    }
    MfOpId op = 0;
    if (mf_cmd_eq_restore(g_eq_client, &op) != MF_OK) {
        snprintf(b->msg, sizeof(b->msg), "%s", TR(STR_EQ_ERR_SUBMIT_RESTORE));
        if (err && errn) snprintf(err, errn, "%s", b->msg);
        return -1;
    }
    b->stage = 2;
    b->op = op;
    b->done = 0;
    b->ok = 0;
    b->msg[0] = 0;
    return 0;
}

void ui_eq_set_gate(EqBackend *b, EqBackendGate gate, void *ctx) {
    (void)b; (void)gate; (void)ctx;
}

int ui_eq_start(EqBackend *b) { (void)b; return 0; }
void ui_eq_stop(EqBackend *b) {
    if (!b) return;
    b->stage = 0;
    b->op = 0;
    b->done = 0;
}

int ui_eq_submit(EqBackend *b, const EqState *st) {
    return eq_submit_curve(b, st);
}

int ui_eq_poll(EqBackend *b, int *ok, char *msg, size_t msgn) {
    if (!b) return 0;
    if (b->stage == 1) {
        MfOpState st = mf_op_state(g_eq_client, b->op);
        if (st == MF_OP_PENDING) return 0;
        if (st == MF_OP_APPLIED) {
            MfOpId next = 0;
            if (mf_cmd_eq_apply(g_eq_client, &next) == MF_OK) {
                b->stage = 2;
                b->op = next;
                return 0;
            }
            b->stage = 0;
            b->done = 1;
            b->ok = 0;
            snprintf(b->msg, sizeof(b->msg), "%s", TR(STR_EQ_ERR_SUBMIT_WRITE));
        } else {
            const char *em = mf_op_message(g_eq_client, b->op);
            char loc[192];
            b->stage = 0;
            b->done = 1;
            b->ok = 0;
            snprintf(b->msg, sizeof(b->msg), "%s",
                     (em && em[0]) ? i18n_localize(em, loc, sizeof(loc))
                                   : (st == MF_OP_STALE ? TR(STR_EQ_ERR_STALE)
                                                        : TR(STR_EQ_ERR_CURVE_FAILED)));
        }
    } else if (b->stage == 2) {
        MfOpState st = mf_op_state(g_eq_client, b->op);
        if (st == MF_OP_PENDING) return 0;
        b->stage = 0;
        b->done = 1;
        b->ok = st == MF_OP_APPLIED;
        if (b->ok) {
            const MfView *v = (g_eq_client ? mf_view(g_eq_client) : NULL);
            char loc[192];
            snprintf(b->msg, sizeof(b->msg), "%s",
                     (v && v->eq.present && v->eq.message[0])
                         ? i18n_localize(v->eq.message, loc, sizeof(loc))
                         : TR(STR_EQ_HW_APPLIED));
        } else {
            const char *em = mf_op_message(g_eq_client, b->op);
            char loc[192];
            snprintf(b->msg, sizeof(b->msg), "%s",
                     (em && em[0]) ? i18n_localize(em, loc, sizeof(loc))
                                   : (st == MF_OP_STALE ? TR(STR_EQ_ERR_STALE)
                                                        : TR(STR_EQ_APPLY_FAILED)));
        }
    }
    if (!b->done) return 0;
    b->done = 0;
    if (ok) *ok = b->ok;
    if (msg && msgn) snprintf(msg, msgn, "%s", b->msg);
    return 1;
}

int ui_eq_save_profile(EqBackend *b, const EqState *st, char *err,
                            size_t errn) {
    return ui_eq_apply(b, st, err, errn);
}

int ui_eq_load_profile(EqBackend *b, EqState *st, char *err, size_t errn) {
    (void)b;
    const MfView *v = (g_eq_client ? mf_view(g_eq_client) : NULL);
    if (!v || !v->eq.present) {
        if (err && errn) snprintf(err, errn, "cannot read eq state");
        return -1;
    }
    if (!v->eq.available) {
        if (err && errn) snprintf(err, errn, "hardware EQ unavailable");
        return 1;
    }
    copy_curve(&v->eq, st);
    return 0;
}
