/* core/eq_service.h - the daemon owns the hardware EQ (ADR-0098 Phase 2b).
 *
 * Boot-time ownership of the tone RAM (load current.conf, apply it, follow the
 * output clock family, push the loudness trim into the volume layer) moved
 * from the UI process into the daemon, so a frontend restart no longer leaves
 * the hardware on the stock curve.  Frontends reach it through eq.* RPC.
 */
#ifndef PLAYER_CORE_EQ_SERVICE_H
#define PLAYER_CORE_EQ_SERVICE_H

#include <stddef.h>

#include "shared/wire/eq_math.h"

/* Load the saved curve and program the hardware.  Call once at daemon start. */
void core_eq_service_init(void);

/* Audio rate changes arrive on the audio thread; recorded and applied by
 * core_eq_service_poll(). */
void core_eq_service_set_rate(int rate);

/* Daemon loop: consume a pending rate change (family switch / first write).
 * Returns 1 when the clock family changed, 0 otherwise. */
int core_eq_service_poll(void);

void core_eq_service_shutdown(void);

/* Current curve (copy).  Thread-safe: takes the same lock the writer uses. */
void core_eq_get_state(EqState *out);

/* Replace one band.  Returns 0 on success, -1 for an out-of-range index or an
 * invalid band (frequency/Q outside the model's limits). */
int core_eq_set_band(int index, const EqBand *band);

/* Preamp: auto (true) or a manual dB value. */
int core_eq_set_preamp(int auto_gain, double manual_db);

/* Replace the whole curve (bands, preamp, optional view) atomically. */
int core_eq_set_curve(const EqState *st);

/* Persist and program the current curve asynchronously.  Returns 0 on success
 * and fills *seq_out with the queued job sequence. */
int core_eq_apply(unsigned *seq_out, char *err, size_t errn);
/* Restore the stock (or identity) tone table asynchronously and flatten the
 * saved curve.  Returns 0 on success and fills *seq_out. */
int core_eq_restore(unsigned *seq_out, char *err, size_t errn);
/* Sequence of the latest queued apply; result is reported by
 * core_eq_service_tick() (called from the daemon loop). */
unsigned core_eq_apply_seq(void);
int core_eq_apply_result(unsigned seq, int *ok, char *msg, size_t msgn);
/* Returns 1 when the latest queued job finished during this tick. */
int core_eq_service_tick(void);

/* 1 when the tone helper is available on this machine. */
int core_eq_available(void);
int core_eq_state(void);
void core_eq_message(char *out, size_t cap);
int core_eq_has_stock(void);
double core_eq_applied_comp_db(void);

int core_eq_family(void);

int core_eq_apply_gate(void *ctx, int enter, char *err, size_t errn);
double core_eq_compensation(void *ctx, double want_db);

#endif /* PLAYER_CORE_EQ_SERVICE_H */
