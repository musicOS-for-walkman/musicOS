/* core/rpc.h - the control plane: NDJSON JSON-RPC 2.0 over a Unix socket
 * (ADR-0098 D3).
 *
 * Server side lives in `musicosd`: it owns the core state, accepts up to
 * RPC_MAX_CLIENTS connections, dispatches `method` calls into core_* APIs and
 * pushes state events to whoever subscribed.  A frontend only ever sees
 * JSON: no shared structs, no LVGL, no audio headers.
 *
 * Framing: one UTF-8 JSON object per line, '\n' terminated, RPC_MAX_LINE
 * bytes per message.  Requests carry an `id`; responses echo it.  Events are
 * objects with `event` + `data` and no `id`.
 */
#ifndef PLAYER_CORE_RPC_H
#define PLAYER_CORE_RPC_H

#include <stdint.h>

#include "shared/wire/json.h"
#include "daemon/core/player.h"
#include "shared/power.h"

#define RPC_PROTOCOL_VERSION 2
#define RPC_MAX_CLIENTS 8
#define RPC_MAX_LINE (2 * 1024 * 1024)
/* Request arena.  `queue.set` carries an index and a uid per row and the queue
 * accepts LIBRARY_MAX_TRACKS rows (rpc_queue.c), so 2048 nodes rejected a legal
 * full-library queue before the handler ever ran.  Size for the row cap plus
 * the envelope instead of for "typical" messages (2026-12-03 review P1-11). */
#define RPC_MAX_NODES (108 * 1024)

typedef struct RpcServer RpcServer;

/* Create the server with no transport attached: either rpc_server_open()
 * below (AF_UNIX) or rpc_server_open_inproc() (core/rpc_inproc.h) drives it.
 * The protocol half of the server never touches a socket (ADR-0100 D1). */
RpcServer *rpc_server_create(PlayerCore *core);

/* Bind `path` (parent directory must exist) and start listening.  Returns NULL
 * on failure.  The socket is chmod 0660: the shell runs as the same user. */
RpcServer *rpc_server_open(PlayerCore *core, const char *path);

void rpc_server_close(RpcServer *srv);

/* Accept connections and service every pending request, waiting at most
 * `timeout_ms`.  Returns the number of requests handled. */
int rpc_server_poll(RpcServer *srv, int timeout_ms);
/* Same, but also waits on caller-owned fds (the evdev key devices).  `ready`
 * gets a bitmask of the extra fds that became readable. */
int rpc_server_poll_ex(RpcServer *srv, int timeout_ms, const int *extra,
                       int nextra, unsigned *ready);

/* Power-management hooks: the daemon owns the Power instance, the RPC layer
 * must not reach for a global. */
void rpc_server_set_pm(RpcServer *srv, void *ctx, void (*touch)(void *ctx),
                       int (*battery)(void *ctx, PowerBattery *out),
                       void (*apply)(void *ctx, const PowerConfig *cfg));

/* Panel/power snapshot hook: `write` appends {"state":..,"backlight":..} to
 * the hello/snapshot payload.  Optional (the host tests run without it). */
void rpc_server_set_power_snapshot(RpcServer *srv, void *ctx,
                                   void (*write)(void *ctx, JsonWriter *w));

/* USB-DAC output handover: enter() stops local playback and takes the DAC,
 * leave() gives it back.  Optional (the host tests run without it). */
void rpc_server_set_usbdac(RpcServer *srv, void *ctx, int (*enter)(void *ctx),
                           int (*leave)(void *ctx));

/* Push one event to every subscribed client: `event` is the dotted name,
 * `data_json` the already-serialized payload object ("{}" when empty). */
void rpc_server_emit(RpcServer *srv, const char *event, const char *data_json);

/* Translate a CORE_DIRTY_* mask into the v1 event set.  The daemon installs
 * this from its PlayerCoreHooks.changed callback. */
void rpc_server_notify_dirty(RpcServer *srv, unsigned dirty);

/* Screen-off / power handshake (ADR-0098 D6): the daemon asks the frontend to
 * blank its panel and waits for `frontend.ack` before cutting the panel power.
 * The request is asynchronous: it emits `power.screen_off` and returns, the
 * daemon loop finishes the handshake when the ack arrives or the deadline
 * passes (then it reports `acked: 0` in `power.screen_applied`). */
unsigned rpc_server_request_ack(RpcServer *srv, const char *event,
                                const char *data_json, int timeout_ms);
/* Record an ack for `event` and transition `id`.  Returns 1 when both match
 * the pending request (final review: late/wrong ACKs must not complete it). */
int rpc_server_ack(RpcServer *srv, const char *event, unsigned id);

/* Per-daemon-lifecycle identity; changes on every start. */
uint64_t rpc_server_instance_id(RpcServer *srv);

/* 1 while at least one client holds the "primary" role. */
int rpc_server_has_primary(RpcServer *srv);

/* Number of connected clients (diagnostics / --dump). */
int rpc_server_client_count(RpcServer *srv);

#endif /* PLAYER_CORE_RPC_H */
