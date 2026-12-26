/* eq_frontend.h - frontend-owned EQ page API (ADR-0100 Phase 3d).
 *
 * The EQ pages used to call eq_backend_*; in the split shell those names are
 * shadowed by a proxy over MfEqView/mf_cmd_eq_*.  The pages now call ui_eq_*,
 * which the shell answers from the committed view and the in-process/wasm
 * builds forward to the real eq/eq_backend.c.
 */
#ifndef PLAYER_EQ_EQ_FRONTEND_H
#define PLAYER_EQ_EQ_FRONTEND_H

#include "shared/eq_types.h"
#include "shared/wire/eq_math.h"
#include "musicos_frontend/mf_client.h"

void ui_eq_bind(MfClient *mf);

EqBackend *ui_eq_create(const char *workdir);
void ui_eq_destroy(EqBackend *b);
int ui_eq_available(const EqBackend *b);
EqBackendState ui_eq_state(const EqBackend *b);
const char *ui_eq_message(const EqBackend *b);
int ui_eq_has_stock(const EqBackend *b);
double ui_eq_applied_comp_db(const EqBackend *b);
const char *ui_eq_dir(const EqBackend *b);
const uint8_t *ui_eq_last_table(const EqBackend *b);
int ui_eq_apply(EqBackend *b, const EqState *st, char *err, size_t errn);
int ui_eq_restore(EqBackend *b, char *err, size_t errn);
void ui_eq_set_gate(EqBackend *b, EqBackendGate gate, void *ctx);
int ui_eq_start(EqBackend *b);
void ui_eq_stop(EqBackend *b);
int ui_eq_submit(EqBackend *b, const EqState *st);
int ui_eq_poll(EqBackend *b, int *ok, char *msg, size_t msgn);
int ui_eq_save_profile(EqBackend *b, const EqState *st, char *err, size_t errn);
int ui_eq_load_profile(EqBackend *b, EqState *st, char *err, size_t errn);

#endif /* PLAYER_EQ_EQ_FRONTEND_H */
