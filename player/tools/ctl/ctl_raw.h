/* app/ctl_raw.h - the raw JSON-line debug session behind `musicos-ctl`.
 *
 * ADR-0100 Phase 2a makes `musicos-ctl` a libmusicos_frontend.a consumer.  The
 * two byte/JSON level debugging contracts (`METHOD [PARAMS_JSON]` and
 * `--events MS`) deliberately stay outside the SDK's business surface: this
 * header is compiled only into the CLI and speaks NDJSON over one MfTransport,
 * reusing wire/json for the envelope.
 *
 * Not part of libmusicos_frontend.a and not usable as a frontend API.
 */
#ifndef PLAYER_APP_CTL_RAW_H
#define PLAYER_APP_CTL_RAW_H

#include <stddef.h>

#include <musicos_frontend/mf_client.h>

typedef struct CtlRaw CtlRaw;

/* Called for every pushed event line; both strings are borrowed for the
 * duration of the callback. */
typedef void (*CtlRawEventFn)(void *ctx, const char *event, const char *data_json);

/* Connect, then run the `session.hello` handshake with `name` / `role`.
 * Returns NULL and fills `err` on failure. */
CtlRaw *ctl_raw_open(const char *sock_path, const char *name, const char *role,
                     char *err, size_t err_cap);

void ctl_raw_close(CtlRaw *raw);
void ctl_raw_set_event_cb(CtlRaw *raw, CtlRawEventFn cb, void *ctx);

/* One blocking request.  Returns 1 when the `result` object was copied,
 * 0 on an error response (formatted "CODE: message" into `err`), -1 on I/O.
 * A `pending` result is resolved through `system.op_result` first (spec E03),
 * exactly like the pre-SDK CLI did. */
int ctl_raw_call(CtlRaw *raw, const char *method, const char *params_json,
                 char *result, size_t result_cap, char *err, size_t err_cap);

/* Wait at most `timeout_ms` (0 = only buffered data) and dispatch any complete
 * lines.  Returns the number of lines handled, or -1 when the peer closed. */
int ctl_raw_pump(CtlRaw *raw, int timeout_ms);

#endif /* PLAYER_APP_CTL_RAW_H */
