/* core/eq_service.c - the daemon's hardware EQ owner (ADR-0098 Phase 2b).
 *
 * This is the LVGL-free half of the old app/eq_service.c: it loads the saved
 * curve, keeps it in step with the output clock family and pushes the loudness
 * trim into the volume layer.  The legacy single-process player keeps its copy
 * (with the page hand-over) until Phase 2c deletes it.
 */
#define _GNU_SOURCE
#include "daemon/core/eq_service.h"

#include "daemon/audio/audio.h"
#include "daemon/audio/audio_policy.h"
#include "daemon/audio/loudness.h"
#include "daemon/audio/mix.h"
#include "daemon/eq/eq_backend.h"
#include "shared/wire/eq_math.h"
#include "shared/eq_profile.h"
#include "shared/log.h"
#include "shared/pathcfg.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static EqBackend *g_backend;
static EqState g_state;
static int g_loaded;          /* current.conf existed and parsed */
static int g_programmed;      /* hardware currently holds g_state */
static int g_started;
/* Last output rate the audio path reported.  The audio thread only stores it
 * (and a generation counter); core_eq_service_poll() consumes it on the UI thread.
 * Driving the EQ write from the writer thread deadlocked the writer against
 * itself (2026-11-26 review P0-04). */
static int g_out_rate;
static int g_rate_dirty;
static int g_rate_blocked;   /* logged the "deferred" notice once */

/* One writer at a time, and the rate callback can arrive from the audio thread
 * while the UI thread shuts the service down. */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

/* Task identity for asynchronous applies: a completion is only accepted for
 * the newest submission (final review P0-04). */
static unsigned g_apply_seq, g_done_seq;
static int g_done_ok;
static char g_done_msg[192];
static double g_pending_comp;
static double g_applied_comp_db;
static int g_comp_pending;
static int g_pending_restore;

/* 0 when every band is off/zero and the preamp is unity: the family cannot
 * change the audio, so a rate switch must not touch the tone RAM. */
static int state_is_flat(const EqState *st) {
    if (!st) return 1;
    if (st->preamp_auto) {
        /* Auto preamp follows the band gains; flat bands make it 0 dB. */
    } else if (fabs(st->preamp_manual) > 0.01) {
        return 0;
    }
    for (int i = 0; i < EQ_BANDS; i++) {
        if (st->band[i].on && fabs(st->band[i].gain) > 0.01) return 0;
    }
    return 1;
}

static EqFamily family_of_rate(int rate) {
    /* Single source of truth: audio_policy_is_48k_family() (P2-01). */
    return audio_policy_is_48k_family(rate) ? EQ_FAMILY_48K : EQ_FAMILY_44K1;
}

static int program_locked(unsigned *seq_out, char *err, size_t errn) {
    if (!g_backend) {
        if (err && errn) snprintf(err, errn, "@i18n:EQ_NO_BACKEND");
        return -1;
    }
    if (!eq_backend_available(g_backend)) {
        char bmsg[160] = "";
        eq_backend_get_status(g_backend, NULL, bmsg, sizeof(bmsg));
        LOG_I("eq", "EQ service: tone helper unavailable, leaving stock table\n");
        if (err && errn)
            snprintf(err, errn, "%s",
                     bmsg[0] ? bmsg : "@i18n:EQ_NO_PROC");
        return -1;
    }
    /* Queued, not applied inline: the backend worker runs the audio pause gate,
     * so neither the LVGL thread (freeze) nor the audio writer (self-wait)
     * blocks on it (P0-04/P1-01).  The submission carries a sequence so an
     * older in-flight job cannot be mistaken for this one. */
    unsigned seq = ++g_apply_seq;
    if (eq_backend_submit_tag(g_backend, &g_state, seq) != 0) {
        LOG_I("eq", "EQ service: cannot queue the table write\n");
        if (err && errn) snprintf(err, errn, "@i18n:EQ_SUBMIT_WRITE");
        return -1;
    }
    g_programmed = 1;
    g_done_seq = 0;
    g_pending_restore = 0;
    /* The saved curve carries a negative preamp; the trim is applied only
     * after the hardware write succeeded (ADR-0090). */
    EqChain chain;
    eq_compute_chain(&g_state, &chain);
    double comp = g_state.preamp_auto ? -chain.preamp : 0.0;
    if (comp < 0.0) comp = 0.0;
    g_pending_comp = comp;
    g_comp_pending = 1;
    if (seq_out) *seq_out = seq;
    LOG_I("eq", "EQ service: queued curve seq=%u (family %s, comp +%.1f dB)\n",
          seq, g_state.family == EQ_FAMILY_48K ? "48k" : "44.1k", comp);
    return 0;
}

void core_eq_service_init(void) {
    if (g_started) return;
    g_started = 1;
    eq_state_init(&g_state);

    EqBackend *b = eq_backend_create(NULL);
    if (!b) {
        LOG_I("eq", "EQ service: backend alloc failed\n");
        return;
    }
    char err[160] = "";
    int rc = eq_backend_load_profile(b, &g_state, err, sizeof(err));
    if (rc == 0) {
        g_loaded = 1;
    } else {
        /* No saved curve yet: keep the backend with the flat default state so
         * the first user apply works.  Destroying it here made the daemon
         * report "no EQ backend" until a restart (fix review P0-04). */
        LOG_I("eq", "EQ service: no saved curve (%s)\n",
              err[0] ? err : "not found");
    }
    eq_backend_set_gate(b, core_eq_apply_gate, NULL);
    if (eq_backend_start(b) != 0) {
        LOG_I("eq", "EQ service: cannot start control thread\n");
        eq_backend_destroy(b);
        return;
    }
    g_backend = b;
    if (state_is_flat(&g_state)) {
        /* Saved curve exists but is the identity: the stock table already
         * matches it, skip the tone-RAM write. */
        LOG_I("eq", "EQ service: saved curve is flat, nothing to program\n");
        return;
    }
    (void)program_locked(NULL, NULL, 0);
}

void core_eq_service_set_rate(int rate) {
    /* Runs on the audio thread.  Store and let the UI loop act: calling the
     * gate or LVGL here is a deadlock in the first case and a cross-thread
     * widget access in the second (P0-04/P1-01). */
    if (!g_started || rate <= 0) return;
    pthread_mutex_lock(&g_mu);
    if (g_out_rate != rate) {
        g_out_rate = rate;
        g_rate_dirty = 1;
    }
    pthread_mutex_unlock(&g_mu);
}

/* Consume a pending output-rate change.  Daemon loop thread only. */
int core_eq_service_poll(void) {
    if (!g_started) return 0;
    pthread_mutex_lock(&g_mu);
    if (!g_rate_dirty) {
        pthread_mutex_unlock(&g_mu);
        return 0;
    }
    /* Do not coalesce over an in-flight apply/restore job; retry once it finishes. */
    if (g_apply_seq != 0 && g_done_seq != g_apply_seq) {
        pthread_mutex_unlock(&g_mu);
        return 0;
    }
    int rate = g_out_rate;
    EqFamily fam = family_of_rate(rate);
    if (g_state.family == fam) {
        g_rate_dirty = 0;
        pthread_mutex_unlock(&g_mu);
        return 0;
    }
    /* The tone RAM cannot be rewritten while a mix session or an external
     * stream owns the output (audio_policy_eq_gate() defers those), so
     * queueing the write now would only produce a failed apply and leave the
     * family switched without the table.  Keep the stale family and retry once
     * the session ends - audio_mix_exit() re-reports the local rate then. */
    if (audio_policy_eq_gate(mix_is_open(), audio_external_output_active(),
                             audio_playing()) == AUDIO_EQ_GATE_DEFER) {
        if (!g_rate_blocked) {
            g_rate_blocked = 1;
            LOG_I("eq", "output %d Hz deferred: a mix/external session owns the "
                        "codec, the EQ family follows when it ends\n", rate);
        }
        pthread_mutex_unlock(&g_mu);
        return 0;
    }
    g_rate_blocked = 0;
    g_rate_dirty = 0;
    g_state.family = fam;
    LOG_I("eq", "EQ service: output %d Hz switches to the %s family\n", rate,
          fam == EQ_FAMILY_48K ? "48k" : "44.1k");
    /* A flat curve sounds identical in both families; only a live curve needs
     * the tone RAM rewritten. */
    if (!state_is_flat(&g_state)) {
        (void)program_locked(NULL, NULL, 0);
    } else if (g_loaded && g_backend) {
        char err[160] = "";
        (void)eq_backend_save_profile(g_backend, &g_state, err, sizeof(err));
    }
    pthread_mutex_unlock(&g_mu);
    return 1;
}

int core_eq_family(void) {
    pthread_mutex_lock(&g_mu);
    int fam = g_state.family == EQ_FAMILY_48K ? EQ_FAMILY_48K : EQ_FAMILY_44K1;
    pthread_mutex_unlock(&g_mu);
    return fam;
}

void core_eq_service_shutdown(void) {
    if (!g_started) return;
    g_started = 0;
    pthread_mutex_lock(&g_mu);
    EqBackend *b = g_backend;
    g_backend = NULL;
    g_rate_dirty = 0;
    int programmed = g_programmed;
    g_programmed = 0;
    g_loaded = 0;
    g_apply_seq = 0;
    g_done_seq = 0;
    g_comp_pending = 0;
    g_pending_restore = 0;
    g_applied_comp_db = 0.0;
    pthread_mutex_unlock(&g_mu);
    if (!b) return;
    eq_backend_stop(b);
    eq_backend_destroy(b);
    if (programmed) {
        /* Leaving hardware positive gain behind while the trim goes away would
         * make the next startup louder than this one. */
        (void)audio_set_eq_trim_db(0.0);
    }
}

/* Called on the EQ worker thread, never on the LVGL thread.  This pauses the
 * local stream around the codec write; it is not a fade yet, so the
 * playback-time gap/pop remains an EQ-01 device item. */
int core_eq_apply_gate(void *ctx, int enter, char *err, size_t errn) {
    (void)ctx;
    static int paused;
    if (enter) {
        paused = 0;
        /* The tone RAM is shared by every route, so the gate must also hold
         * the exclusive external stream and a mix session.  Checking only the
         * local engine wrote the codec while the phone was streaming
         * (2026-11-24 review AUD-03).  The decision itself is the pure
         * audio_policy_eq_gate() so this and core_eq_service_poll() cannot drift
         * apart again (ADR-0092 D2). */
        AudioEqGateAction action = audio_policy_eq_gate(
            mix_is_open(), audio_external_output_active(), audio_playing());
        if (action == AUDIO_EQ_GATE_DIRECT) return 0;
        if (action == AUDIO_EQ_GATE_DEFER) {
            /* External paths own their own PCM; pausing the local engine
             * would not quiet them.  Refuse instead of writing under a live
             * stream - the caller surfaces the message to the user. */
            if (mix_is_open())
                snprintf(err, errn, "@i18n:EQ_MIX_BUSY");
            else
                snprintf(err, errn, "@i18n:EQ_EXT_BUSY");
            return -1;
        }
        if (audio_pause() != 0) {
            if (err && errn) snprintf(err, errn, "@i18n:EQ_PAUSE_ERR");
            return -1;
        }
        /* audio_pause() only posts a request; wait for the writer to reach
         * the audible pause before touching tone RAM.  A fixed 20 ms sleep
         * raced with slow decoder/output scheduling. */
        if (audio_pause_wait(150) != 0) {
            /* The pause request is still armed; leaving it would keep the
             * stream silent after a failed apply (2026-11-26 F-04). */
            audio_resume();
            if (err && errn) snprintf(err, errn, "@i18n:EQ_PAUSE_TIMEOUT");
            return -1;
        }
        paused = 1;
    } else if (paused) {
        /* Do not override a pause the user made while apply was running, or
         * resume a stream that has since finished/changed. */
        if (audio_paused()) audio_resume();
        paused = 0;
    }
    return 0;
}

double core_eq_compensation(void *ctx, double want_db) {
    (void)ctx;
    return audio_set_eq_trim_db(want_db);
}

/* ---- control-plane surface ------------------------------------------- */

void core_eq_get_state(EqState *out) {
    if (!out) return;
    pthread_mutex_lock(&g_mu);
    *out = g_state;
    pthread_mutex_unlock(&g_mu);
}

int core_eq_available(void) {
    pthread_mutex_lock(&g_mu);
    int ok = g_backend && eq_backend_available(g_backend);
    pthread_mutex_unlock(&g_mu);
    return ok;
}

int core_eq_state(void) {
    pthread_mutex_lock(&g_mu);
    EqBackendState st = EQ_BACKEND_UNAVAILABLE;
    if (g_backend) eq_backend_get_status(g_backend, &st, NULL, 0);
    pthread_mutex_unlock(&g_mu);
    return (int)st;
}

void core_eq_message(char *out, size_t cap) {
    if (!out || !cap) return;
    out[0] = 0;
    pthread_mutex_lock(&g_mu);
    if (g_backend)
        eq_backend_get_status(g_backend, NULL, out, cap);
    else
        snprintf(out, cap, "@i18n:EQ_NO_BACKEND");
    pthread_mutex_unlock(&g_mu);
}

int core_eq_has_stock(void) {
    pthread_mutex_lock(&g_mu);
    int has = g_backend && eq_backend_has_stock(g_backend);
    pthread_mutex_unlock(&g_mu);
    return has;
}

double core_eq_applied_comp_db(void) {
    pthread_mutex_lock(&g_mu);
    double v = g_applied_comp_db;
    pthread_mutex_unlock(&g_mu);
    return v;
}

static int band_valid(const EqBand *b) {
    if (!b) return 0;
    if (!isfinite(b->fc) || !isfinite(b->q) || !isfinite(b->gain)) return 0;
    if (b->fc < 20.0 || b->fc > 20000.0) return 0;
    if (b->q < 0.1 || b->q > 10.0) return 0;
    if (b->gain < -12.0 || b->gain > 12.0) return 0;
    return 1;
}

int core_eq_set_band(int index, const EqBand *band) {
    if (index < 0 || index >= EQ_BANDS || !band_valid(band)) return -1;
    pthread_mutex_lock(&g_mu);
    g_state.band[index] = *band;
    g_state.dirty = 1;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int core_eq_set_preamp(int auto_gain, double manual_db) {
    if (!isfinite(manual_db)) return -1;
    if (manual_db < -24.0) manual_db = -24.0;
    if (manual_db > 12.0) manual_db = 12.0;
    pthread_mutex_lock(&g_mu);
    g_state.preamp_auto = auto_gain ? 1 : 0;
    g_state.preamp_manual = manual_db;
    g_state.dirty = 1;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int core_eq_set_curve(const EqState *st) {
    if (!st || !isfinite(st->preamp_manual)) return -1;
    for (int i = 0; i < EQ_BANDS; i++)
        if (!band_valid(&st->band[i])) return -1;
    double manual_db = st->preamp_manual;
    if (manual_db < -24.0) manual_db = -24.0;
    if (manual_db > 12.0) manual_db = 12.0;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < EQ_BANDS; i++) g_state.band[i] = st->band[i];
    g_state.preamp_auto = st->preamp_auto ? 1 : 0;
    g_state.preamp_manual = manual_db;
    g_state.view = st->view == EQ_VIEW_PRO ? EQ_VIEW_PRO : EQ_VIEW_SIMPLE;
    g_state.dirty = 1;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int core_eq_apply(unsigned *seq_out, char *err, size_t errn) {
    if (err && errn) err[0] = 0;
    pthread_mutex_lock(&g_mu);
    int rc = program_locked(seq_out, err, errn);
    pthread_mutex_unlock(&g_mu);
    return rc;
}

int core_eq_restore(unsigned *seq_out, char *err, size_t errn) {
    if (err && errn) err[0] = 0;
    pthread_mutex_lock(&g_mu);
    if (!g_backend || !eq_backend_available(g_backend)) {
        char bmsg[160] = "";
        if (g_backend) eq_backend_get_status(g_backend, NULL, bmsg, sizeof(bmsg));
        pthread_mutex_unlock(&g_mu);
        if (err && errn)
            snprintf(err, errn, "%s",
                     bmsg[0] ? bmsg : "@i18n:EQ_NO_PROC");
        return -1;
    }
    EqState flat;
    eq_state_init(&flat);
    flat.family = g_state.family;
    flat.view = g_state.view;
    flat.dirty = 0;
    unsigned seq = ++g_apply_seq;
    if (eq_backend_submit_restore_tag(g_backend, &flat, seq) != 0) {
        pthread_mutex_unlock(&g_mu);
        if (err && errn) snprintf(err, errn, "@i18n:EQ_SUBMIT_RESTORE");
        return -1;
    }
    g_done_seq = 0;
    g_pending_restore = 1;
    g_pending_comp = 0.0;
    g_comp_pending = 1;
    if (seq_out) *seq_out = seq;
    LOG_I("eq", "EQ service: queued stock restore seq=%u\n", seq);
    pthread_mutex_unlock(&g_mu);
    return 0;
}

unsigned core_eq_apply_seq(void) {
    pthread_mutex_lock(&g_mu);
    unsigned seq = g_apply_seq;
    pthread_mutex_unlock(&g_mu);
    return seq;
}

int core_eq_apply_result(unsigned seq, int *ok, char *msg, size_t msgn) {
    pthread_mutex_lock(&g_mu);
    if (!g_done_seq || g_done_seq != seq) {
        pthread_mutex_unlock(&g_mu);
        return 0;   /* pending (or an older job finished first) */
    }
    if (ok) *ok = g_done_ok;
    if (msg && msgn) snprintf(msg, msgn, "%s", g_done_msg);
    pthread_mutex_unlock(&g_mu);
    return 1;
}

int core_eq_service_tick(void) {
    pthread_mutex_lock(&g_mu);
    if (!g_backend) {
        pthread_mutex_unlock(&g_mu);
        return 0;
    }
    int ok = 0;
    unsigned tag = 0;
    char msg[192] = "";
    int completed = 0;
    while (eq_backend_poll_tag(g_backend, &ok, msg, sizeof(msg), &tag)) {
        if (tag != g_apply_seq || tag == 0) continue;   /* stale job */
        g_done_seq = tag;
        g_done_ok = ok;
        snprintf(g_done_msg, sizeof(g_done_msg), "%s",
                 msg[0] ? msg : (ok ? "" : "EQ apply failed"));
        if (ok) {
            if (g_pending_restore) {
                EqFamily fam = g_state.family;
                EqView view = g_state.view;
                eq_state_init(&g_state);
                g_state.family = fam;
                g_state.view = view;
                g_programmed = 0;
            }
            if (g_comp_pending)
                g_applied_comp_db = audio_set_eq_trim_db(g_pending_comp);
            g_state.dirty = 0;
            g_loaded = 1;
        }
        g_comp_pending = 0;
        g_pending_restore = 0;
        completed = 1;
    }
    pthread_mutex_unlock(&g_mu);
    return completed;
}
