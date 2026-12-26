/* tests/raw_client.h - the frontend side of the control plane.
 *
 * Zero dependencies beyond libc: connect to `/run/musicos/core.sock`, perform
 * the `session.hello` handshake, issue JSON-RPC calls and receive the pushed
 * events.  A frontend written in C links this; other languages speak the same
 * NDJSON lines over the socket (the protocol is documented in ADR-0098 D3).
 *
 * The API is deliberately blocking: a frontend calls `musicos_client_call()`
 * from its own loop and pumps events with `musicos_client_pump()` when idle.
 */
#ifndef PLAYER_TESTS_RAW_CLIENT_H
#define PLAYER_TESTS_RAW_CLIENT_H

#include <stddef.h>

typedef struct MusicosClient MusicosClient;

/* Called for every event line: `event` is the dotted name, `data_json` the
 * raw payload object (borrowed for the duration of the callback). */
typedef void (*MusicosEventCb)(void *ctx, const char *event,
                               const char *data_json);

/* Connect + handshake.  Returns NULL and fills `err` on failure; the hello
 * response (the full state snapshot) is copied into `hello` when provided. */
MusicosClient *musicos_client_connect(const char *sock_path, const char *name,
                                      const char *role, char *hello,
                                      size_t hello_cap, char *err,
                                      size_t err_cap);

/* Issue one call.  `params_json` may be NULL for "no params".  Returns 1 on a
 * successful response (its `result` object copied into `result`), 0 on an
 * error response (code+message in `err`), -1 on I/O failure. */
int musicos_client_call(MusicosClient *c, const char *method,
                        const char *params_json, char *result,
                        size_t result_cap, char *err, size_t err_cap);

/* Install the event sink (may be NULL to ignore events). */
void musicos_client_set_event_cb(MusicosClient *c, MusicosEventCb cb, void *ctx);

/* Wait at most `timeout_ms` for one line; dispatch it (event or a late
 * response) and return the number of lines handled. */
int musicos_client_pump(MusicosClient *c, int timeout_ms);

/* Convenience: send `subscribe: ["*"]`.  Returns 1 on success. */
int musicos_client_subscribe_all(MusicosClient *c);

/* Re-open the same socket with the same client name/role and repeat the hello
 * handshake.  Call after `musicos_client_connected()` turns 0. */
int musicos_client_reconnect(MusicosClient *c, char *err, size_t err_cap);

/* Close the socket but keep the client object (used when a reconnect
 * handshake succeeded but the snapshot was unusable). */
void musicos_client_disconnect(MusicosClient *c);

/* 0 once the daemon closed the connection (pump() marks it dead). */
int musicos_client_connected(const MusicosClient *c);

/* `seq` of the last event delivered to the callback (0 before the first).
 * A gap means the daemon dropped this connection and the frontend must
 * resynchronise with state.snapshot. */
unsigned musicos_client_last_event_seq(const MusicosClient *c);

void musicos_client_close(MusicosClient *c);
/* Socket fd, for an event-driven main loop (poll() on socket + input). */
int musicos_client_fd(const MusicosClient *c);

/* Path helper: $MUSICOS_SOCK, else $XDG_RUNTIME_DIR/musicos.sock, else
 * /tmp/musicos-<uid>.sock on desktop builds and /run/musicos/core.sock on a
 * device build (MUSICOS_DEVICE). */
void musicos_client_default_sock(char *out, size_t cap);
 /* PLAYER_TESTS_RAW_CLIENT_H */
/* If result is a pending envelope, poll system.op_result and replace it with
 * the terminal result body.  Returns 1 when resolved/nothing to do. */
int musicos_client_resolve_pending(MusicosClient *c, char *result, size_t cap,
                                   char *err, size_t err_cap);
/* Internal: request without taking c->mu (already held by the caller). */
int musicos_client__request(MusicosClient *c, const char *method,
                            const char *params, char *result, size_t cap,
                            char *err, size_t err_cap);
#endif
