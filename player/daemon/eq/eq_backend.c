/* eq_backend.c - see eq_backend.h. */
#define _GNU_SOURCE
#include "daemon/eq/eq_backend.h"
#include "shared/fsutil.h"

#include "shared/eq_profile.h"

#include "shared/pathcfg.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#define EQ_PROC_TCT   "/proc/icx_audio_cxd3778gf_data/tct_sg"
#define EQ_PROC_APPLY "/proc/cxd3778gf_tone_apply"

struct EqBackend {
    char dir[512];
    char stock_path[560];
    char tct_path[560];
    char apply_path[560];
    int  simulated;
    int  available;
    int  has_stock;
    int  has_current;
    EqBackendState state;
    char message[160];
    uint8_t stock[EQ_TABLE_BODY];
    uint8_t current[EQ_TABLE_SEALED];

    EqBackendGate gate;
    void *gate_ctx;

    pthread_t worker;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int worker_started;
    int worker_run;
    int pending;
    int pending_restore;
    int busy;
    int finished;
    unsigned pending_tag, last_tag;
    int last_ok;
    char last_msg[256];
    EqState pending_state;
};

static void set_msg(EqBackend *b, EqBackendState state, const char *text) {
    if (!b) return;
    pthread_mutex_lock(&b->mu);
    b->state = state;
    snprintf(b->message, sizeof(b->message), "%s", text ? text : "");
    pthread_mutex_unlock(&b->mu);
}

static void set_err(char *err, size_t errn, const char *text) {
    if (err && errn) snprintf(err, errn, "%s", text ? text : "");
}

static int gate_enter(EqBackend *b, char *err, size_t errn) {
    if (b->gate) return b->gate(b->gate_ctx, 1, err, errn);
    if (b->simulated) return 0;
    set_err(err, errn, "@i18n:EQ_GATE_ERR");
    return -1;
}

static void gate_leave(EqBackend *b) {
    if (b->gate) (void)b->gate(b->gate_ctx, 0, NULL, 0);
}

static int write_exact(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wbe");
    if (!f) return -1;
    int ok = fwrite(data, 1, n, f) == n;
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}

static int read_exact(const char *path, void *data, size_t n) {
    FILE *f = fopen(path, "rbe");
    if (!f) return -1;
    size_t got = fread(data, 1, n, f);
    fclose(f);
    return got == n ? 0 : -1;
}

static int all_zero(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (p[i]) return 0;
    return 1;
}

static int load_stock(EqBackend *b) {
    if (read_exact(b->stock_path, b->stock, sizeof(b->stock)) == 0 &&
        !all_zero(b->stock, sizeof(b->stock))) {
        b->has_stock = 1;
        return 0;
    }
    if (!b->available) return -1;
    uint8_t body[EQ_TABLE_BODY];
    if (read_exact(b->tct_path, body, sizeof(body)) != 0) return -1;
    if (all_zero(body, sizeof(body))) return -1;
    memcpy(b->stock, body, sizeof(b->stock));
    b->has_stock = 1;
    (void)write_exact(b->stock_path, b->stock, sizeof(b->stock));
    return 0;
}

EqBackend *eq_backend_create(const char *workdir) {
    EqBackend *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    if (pthread_mutex_init(&b->mu, NULL) != 0) {
        free(b);
        return NULL;
    }
    if (pthread_cond_init(&b->cv, NULL) != 0) {
        pthread_mutex_destroy(&b->mu);
        free(b);
        return NULL;
    }

    if (workdir && workdir[0]) {
        snprintf(b->dir, sizeof(b->dir), "%s", workdir);
    } else {
        snprintf(b->dir, sizeof(b->dir), "%s/eq", music_config_dir());
    }
    snprintf(b->stock_path, sizeof(b->stock_path), "%s/stock_sg.bin", b->dir);
    (void)fsutil_mkdir_p(b->dir);

#ifdef MUSICOS_HOST
    b->simulated = 1;
    b->available = 1;
    snprintf(b->tct_path, sizeof(b->tct_path), "%s/sim_tct_sg", b->dir);
    snprintf(b->apply_path, sizeof(b->apply_path), "%s/sim_tone_apply", b->dir);
#else
    b->simulated = 0;
    snprintf(b->tct_path, sizeof(b->tct_path), "%s", EQ_PROC_TCT);
    snprintf(b->apply_path, sizeof(b->apply_path), "%s", EQ_PROC_APPLY);
    b->available = access(b->tct_path, F_OK) == 0 &&
                   access(b->apply_path, F_OK) == 0;
#endif

    if (!b->available) {
        set_msg(b, EQ_BACKEND_UNAVAILABLE, "@i18n:EQ_NO_PROC");
        return b;
    }
    if (load_stock(b) != 0)
        b->has_stock = 0;
    set_msg(b, EQ_BACKEND_READY,
            b->simulated ? "@i18n:EQ_READY_SIM" : "@i18n:EQ_READY_HW");
    return b;
}

void eq_backend_destroy(EqBackend *b) {
    if (!b) return;
    eq_backend_stop(b);
    pthread_cond_destroy(&b->cv);
    pthread_mutex_destroy(&b->mu);
    free(b);
}

int eq_backend_available(const EqBackend *b) { return b && b->available; }
EqBackendState eq_backend_state(const EqBackend *b) {
    return b ? b->state : EQ_BACKEND_UNAVAILABLE;
}
const char *eq_backend_message(const EqBackend *b) {
    return b ? b->message : "@i18n:EQ_BACKEND_NA";
}
void eq_backend_get_status(EqBackend *b, EqBackendState *state, char *msg,
                           size_t msgn) {
    if (!b) {
        if (state) *state = EQ_BACKEND_UNAVAILABLE;
        if (msg && msgn) snprintf(msg, msgn, "@i18n:EQ_BACKEND_NA");
        return;
    }
    pthread_mutex_lock(&b->mu);
    if (state) *state = b->state;
    if (msg && msgn) snprintf(msg, msgn, "%s", b->message);
    pthread_mutex_unlock(&b->mu);
}
int eq_backend_has_stock(const EqBackend *b) { return b && b->has_stock; }
const char *eq_backend_dir(const EqBackend *b) { return b ? b->dir : ""; }
const uint8_t *eq_backend_last_table(const EqBackend *b) {
    return b && b->has_current ? b->current : NULL;
}

static int write_table(EqBackend *b, const uint8_t sealed[EQ_TABLE_SEALED]) {
    if (write_exact(b->tct_path, sealed, EQ_TABLE_SEALED) != 0) {
        set_msg(b, EQ_BACKEND_ERROR, "@i18n:EQ_WRITE_ERR");
        return -1;
    }
    const char *cmd = "apply 5\n";
    if (write_exact(b->apply_path, cmd, strlen(cmd)) != 0) {
        set_msg(b, EQ_BACKEND_ERROR, "@i18n:EQ_APPLY_ERR");
        return -1;
    }
    return 0;
}

static int verify_readback(EqBackend *b, const uint8_t body[EQ_TABLE_BODY]) {
    uint8_t back[EQ_TABLE_BODY];
    if (read_exact(b->tct_path, back, sizeof(back)) != 0) {
        set_msg(b, EQ_BACKEND_ERROR, "@i18n:EQ_READBACK_ERR");
        return -1;
    }
    if (memcmp(back, body, sizeof(back)) != 0) {
        set_msg(b, EQ_BACKEND_ERROR, "@i18n:EQ_READBACK_MISMATCH");
        return -1;
    }
    return 0;
}

static int apply_locked(EqBackend *b, const EqState *st, char *err, size_t errn) {
    if (!b || !st) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    if (!b->available) {
        set_err(err, errn, b->message);
        return -1;
    }

    uint8_t body[EQ_TABLE_BODY];
    uint8_t sealed[EQ_TABLE_SEALED];
    char why[160];
    EqTableInfo info;
    if (eq_table_build_current(st, body, &info, why, sizeof(why)) != 0) {
        set_msg(b, EQ_BACKEND_ERROR, why);
        set_err(err, errn, why);
        return -1;
    }
    eq_table_seal(body, sealed);
    if (!eq_table_verify(sealed)) {
        set_msg(b, EQ_BACKEND_ERROR, "@i18n:EQ_CHECKSUM_ERR");
        set_err(err, errn, "@i18n:EQ_CHECKSUM_ERR");
        return -1;
    }
    if (write_table(b, sealed) != 0 || verify_readback(b, body) != 0) {
        set_err(err, errn, b->message);
        return -1;
    }
    memcpy(b->current, sealed, sizeof(b->current));
    b->has_current = 1;
    set_msg(b, EQ_BACKEND_APPLIED,
            b->simulated ? "@i18n:EQ_APPLIED_SIM" : "@i18n:EQ_APPLIED_HW");
    set_err(err, errn, "");
    return 0;
}

static int restore_locked(EqBackend *b, char *err, size_t errn) {
    if (!b) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    if (!b->available) {
        set_err(err, errn, b->message);
        return -1;
    }

    uint8_t body[EQ_TABLE_BODY];
    const char *what;
    if (b->has_stock) {
        memcpy(body, b->stock, sizeof(body));
        what = "@i18n:EQ_RESTORED_STOCK";
    } else {
        eq_table_identity(body);
        what = "@i18n:EQ_RESTORED_ID";
    }
    uint8_t sealed[EQ_TABLE_SEALED];
    eq_table_seal(body, sealed);
    if (write_table(b, sealed) != 0 || verify_readback(b, body) != 0) {
        set_err(err, errn, b->message);
        return -1;
    }
    memcpy(b->current, sealed, sizeof(b->current));
    b->has_current = 1;
    set_msg(b, EQ_BACKEND_APPLIED, what);
    set_err(err, errn, "");
    return 0;
}

int eq_backend_apply(EqBackend *b, const EqState *st, char *err, size_t errn) {
    if (!b) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    if (gate_enter(b, err, errn) != 0) return -1;
    int rc = apply_locked(b, st, err, errn);
    gate_leave(b);
    return rc;
}

int eq_backend_restore(EqBackend *b, char *err, size_t errn) {
    if (!b) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    if (gate_enter(b, err, errn) != 0) return -1;
    int rc = restore_locked(b, err, errn);
    gate_leave(b);
    return rc;
}

void eq_backend_set_gate(EqBackend *b, EqBackendGate gate, void *ctx) {
    if (!b) return;
    b->gate = gate;
    b->gate_ctx = ctx;
}

static void *worker_main(void *arg) {
    EqBackend *b = arg;
    pthread_mutex_lock(&b->mu);
    for (;;) {
        while (b->worker_run && !b->pending)
            pthread_cond_wait(&b->cv, &b->mu);
        if (!b->worker_run) break;
        EqState st = b->pending_state;
        unsigned tag = b->pending_tag;
        int restore = b->pending_restore;
        b->pending = 0;
        b->pending_restore = 0;
        b->busy = 1;
        pthread_mutex_unlock(&b->mu);

        char err[256] = "";
        int rc = -1;
        int entered = gate_enter(b, err, sizeof(err));
        if (entered == 0) {
            rc = restore ? restore_locked(b, err, sizeof(err))
                         : apply_locked(b, &st, err, sizeof(err));
            gate_leave(b);
        } else {
            set_msg(b, EQ_BACKEND_ERROR, err);
        }
        if (rc == 0) {
            char save_err[160] = "";
            if (eq_backend_save_profile(b, &st, save_err, sizeof(save_err)) != 0)
                snprintf(err, sizeof(err), "@i18n:EQ_NOT_SAVED|%s", b->message);
        } else if (!err[0]) {
            snprintf(err, sizeof(err), "%s", b->message);
        }

        pthread_mutex_lock(&b->mu);
        b->busy = 0;
        b->finished = 1;
        b->last_ok = rc == 0;
        snprintf(b->last_msg, sizeof(b->last_msg), "%s",
                 err[0] ? err : b->message);
        b->last_tag = tag;
        pthread_mutex_unlock(&b->mu);
    }
    pthread_mutex_unlock(&b->mu);
    return NULL;
}

int eq_backend_start(EqBackend *b) {
    if (!b) return -1;
    pthread_mutex_lock(&b->mu);
    if (b->worker_started) {
        pthread_mutex_unlock(&b->mu);
        return 0;
    }
    b->worker_run = 1;
    if (pthread_create(&b->worker, NULL, worker_main, b) != 0) {
        b->worker_run = 0;
        pthread_mutex_unlock(&b->mu);
        return -1;
    }
    b->worker_started = 1;
    pthread_mutex_unlock(&b->mu);
    return 0;
}

void eq_backend_stop(EqBackend *b) {
    if (!b) return;
    pthread_mutex_lock(&b->mu);
    if (!b->worker_started) {
        pthread_mutex_unlock(&b->mu);
        return;
    }
    b->worker_run = 0;
    pthread_cond_broadcast(&b->cv);
    pthread_mutex_unlock(&b->mu);
    pthread_join(b->worker, NULL);
    pthread_mutex_lock(&b->mu);
    b->worker_started = 0;
    b->pending = 0;
    b->busy = 0;
    b->finished = 0;
    pthread_mutex_unlock(&b->mu);
}

int eq_backend_submit_tag(EqBackend *b, const EqState *st, unsigned tag) {
    if (!b || !st) return -1;
    pthread_mutex_lock(&b->mu);
    if (!b->worker_started) {
        pthread_mutex_unlock(&b->mu);
        return -1;
    }
    b->pending_state = *st;
    b->pending_tag = tag;
    b->pending_restore = 0;
    b->pending = 1;
    pthread_cond_signal(&b->cv);
    pthread_mutex_unlock(&b->mu);
    return 0;
}

int eq_backend_submit_restore_tag(EqBackend *b, const EqState *st,
                                  unsigned tag) {
    if (!b || !st) return -1;
    pthread_mutex_lock(&b->mu);
    if (!b->worker_started) {
        pthread_mutex_unlock(&b->mu);
        return -1;
    }
    b->pending_state = *st;
    b->pending_tag = tag;
    b->pending_restore = 1;
    b->pending = 1;
    pthread_cond_signal(&b->cv);
    pthread_mutex_unlock(&b->mu);
    return 0;
}

int eq_backend_submit(EqBackend *b, const EqState *st) {
    return eq_backend_submit_tag(b, st, 0);
}

int eq_backend_poll_tag(EqBackend *b, int *ok, char *msg, size_t msgn,
                        unsigned *tag) {
    if (!b) return 0;
    pthread_mutex_lock(&b->mu);
    if (!b->finished) {
        pthread_mutex_unlock(&b->mu);
        return 0;
    }
    b->finished = 0;
    if (ok) *ok = b->last_ok;
    if (msg && msgn) snprintf(msg, msgn, "%s", b->last_msg);
    if (tag) *tag = b->last_tag;
    pthread_mutex_unlock(&b->mu);
    return 1;
}

int eq_backend_poll(EqBackend *b, int *ok, char *msg, size_t msgn) {
    return eq_backend_poll_tag(b, ok, msg, msgn, NULL);
}

int eq_backend_save_profile(EqBackend *b, const EqState *st, char *err,
                            size_t errn) {
    if (!b || !st) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    return eq_profile_save(st, b->dir, err, errn);
}

int eq_backend_load_profile(EqBackend *b, EqState *st, char *err, size_t errn) {
    if (!b || !st) {
        set_err(err, errn, "@i18n:EQ_INVALID");
        return -1;
    }
    return eq_profile_load(st, b->dir, err, errn);
}
