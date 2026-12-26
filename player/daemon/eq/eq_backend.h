/* eq_backend.h - hardware tone-table apply/restore seam.
 *
 * The UI never calls this directly: a control thread owns an EqBackend and
 * serializes apply/restore against the audio stream.  On the host the same
 * interface writes a simulated proc tree so the full build -> seal -> write ->
 * read-back -> compare path can be unit-tested without a device.
 *
 * Device paths (provisioned at boot by S89eq + cxd3778gf_tone_apply.ko):
 *   /proc/icx_audio_cxd3778gf_data/tct_sg
 *   /proc/cxd3778gf_tone_apply
 */
#ifndef PLAYER_EQ_BACKEND_H
#define PLAYER_EQ_BACKEND_H

#include "shared/wire/eq_math.h"
#include "daemon/eq/eq_table.h"

#include <stddef.h>
#include <stdint.h>

#include "shared/eq_types.h"

/* workdir == NULL uses music_config_dir()/eq; tests pass a temporary dir.
 * Returns NULL only on allocation failure. */
EqBackend *eq_backend_create(const char *workdir);
void eq_backend_destroy(EqBackend *b);

int  eq_backend_available(const EqBackend *b);
EqBackendState eq_backend_state(const EqBackend *b);
const char *eq_backend_message(const EqBackend *b);
void eq_backend_get_status(EqBackend *b, EqBackendState *state, char *msg,
                           size_t msgn);
int  eq_backend_has_stock(const EqBackend *b);
/* Directory that owns current.conf, stock_sg.bin and profiles/.  Never NULL. */
const char *eq_backend_dir(const EqBackend *b);
/* Last successfully applied sealed table, or NULL before the first apply. */
const uint8_t *eq_backend_last_table(const EqBackend *b);

/* Build/seal/write/read-back.  Returns 0 on success.  Call from the control
 * thread only; it may block on proc/file I/O. */
int eq_backend_apply(EqBackend *b, const EqState *st, char *err, size_t errn);
/* Restore stock_sg.bin when valid, otherwise the explicit identity table. */
int eq_backend_restore(EqBackend *b, char *err, size_t errn);

/* Async apply path for the UI/control thread.  start() creates one worker;
 * submit() coalesces to the newest state; poll() returns 1 once a job has
 * finished (ok=1 success), 0 while busy/idle.  stop() joins the worker. */
void eq_backend_set_gate(EqBackend *b, EqBackendGate gate, void *ctx);
int  eq_backend_start(EqBackend *b);
void eq_backend_stop(EqBackend *b);
int  eq_backend_submit(EqBackend *b, const EqState *st);
int  eq_backend_poll(EqBackend *b, int *ok, char *msg, size_t msgn);
/* Tagged variant: the caller can tell which submission a completion belongs
 * to, so an older in-flight job cannot be mistaken for the newest request
 * (2026-12-03 final review P0-04). */
int  eq_backend_submit_tag(EqBackend *b, const EqState *st, unsigned tag);
int  eq_backend_submit_restore_tag(EqBackend *b, const EqState *st,
                                   unsigned tag);
int  eq_backend_poll_tag(EqBackend *b, int *ok, char *msg, size_t msgn,
                         unsigned *tag);

/* Profile persistence lives next to stock_sg.bin; the control thread calls
 * these, not the LVGL thread.  load returns 0 loaded, 1 no file, -1 invalid. */
int eq_backend_save_profile(EqBackend *b, const EqState *st, char *err,
                            size_t errn);
int eq_backend_load_profile(EqBackend *b, EqState *st, char *err, size_t errn);

#endif /* PLAYER_EQ_BACKEND_H */
