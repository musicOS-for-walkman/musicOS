/* core/rpc_internal.h - the pieces rpc.c (transport) and rpc_methods.c
 * (dispatch) share.  Not a public header: only the core archive sees it. */
#ifndef PLAYER_CORE_RPC_INTERNAL_H
#define PLAYER_CORE_RPC_INTERNAL_H

#include "shared/wire/json.h"
#include "shared/power.h"
#include "daemon/core/player.h"
#include "daemon/rpc/rpc.h"

/* One frontend connection.
 *
 * `fd` is only meaningful for the AF_UNIX transport (rpc_unix.c); an
 * in-process client (rpc_inproc.c) has fd == -1 and is marked live by
 * `used`.  The transport owns everything below `line_len`: rpc.c only ever
 * hands it bytes (write_fn) and connection teardown (release), which keeps
 * the framing/dispatch half of this file socket-free (ADR-0100 D1). */
typedef enum RpcRole {
    RPC_ROLE_OBSERVER = 0,
    RPC_ROLE_CONTROLLER = 1,
    RPC_ROLE_PRIMARY = 2,
    RPC_ROLE_WEBD = 3
} RpcRole;

#define RPC_MAX_SUBS 24

typedef struct RpcClient {
    int fd;                 /* >= 0 on an accepted socket, -1 otherwise */
    int used;               /* slot live (inproc clients have no fd) */
    int is_primary;
    RpcRole role;
    int has_peer_cred;      /* SO_PEERCRED populated by rpc_unix.c */
    unsigned peer_uid;
    unsigned peer_gid;
    int peer_pid;
    int greeted;            /* session.hello seen */
    int close_after_reply;  /* protocol error: reply, then close */
    unsigned subscribe_all; /* subscribe: ["*"] -> every event */
    int sub_count;
    char subs[RPC_MAX_SUBS][32];
    unsigned event_seq;     /* per-connection monotonic event sequence */
    char *line;             /* reassembly buffer, RPC_MAX_LINE + 1 */
    size_t line_len;
    /* Transport callbacks.  `nonblock` drops the message instead of waiting
     * for a slow reader (event fan-out); returns 0 or -1 with errno set. */
    int (*write_fn)(struct RpcClient *c, const char *buf, size_t len,
                    int nonblock);
    void (*release)(struct RpcClient *c);
    void *transport;
} RpcClient;

#define RPC_OP_SLOTS 256
#define RPC_OP_TTL_MS 60000u
#define RPC_OP_BODY_MAX 4096
typedef struct {
    char op[40];
    char method[32];
    unsigned long long params_hash;
    int state;              /* 0 free, 1 pending, 2 ok, 3 error */
    uint32_t done_ms;
    char code[32];
    char msg[128];
    char *body;             /* terminal result object (owned) */
} RpcOp;

struct RpcServer {
    int listen_fd;          /* AF_UNIX listener, -1 for an inproc-only server */
    int (*close_fn)(struct RpcServer *srv);   /* transport teardown, optional */
    PlayerCore *core;
    RpcClient clients[RPC_MAX_CLIENTS];
    int count;
    unsigned seq;           /* monotonic event sequence */
    unsigned request_seq;   /* bumped for every dispatched request */
    unsigned touch_pokes;   /* power.poke calls: touch input for the PM */
    /* USB-DAC output handover (the daemon owns the PCM/audio stack; the host
     * RPC tests do not link it). */
    void *ud_ctx;
    int (*ud_enter)(void *ctx);
    int (*ud_leave)(void *ctx);
    /* Power-management callbacks owned by the daemon (no global singleton). */
    void *pm_ctx;
    void (*pm_touch)(void *ctx);
    int (*pm_battery)(void *ctx, PowerBattery *out);
    void (*pm_apply)(void *ctx, const PowerConfig *cfg);
    void (*pm_dialog_close)(void *ctx);
    void (*pm_resume_ack)(void *ctx);
    void (*pm_resume_timeout)(void *ctx);
    /* Snapshot hook: the daemon writes the authoritative panel/power state so
     * a cold-started or reconnected frontend starts from the real screen
     * state instead of assuming "on" (2026-12-03 review P1-09). */
    void *ps_ctx;
    void (*ps_write)(void *ctx, JsonWriter *w);
    /* Data-plane paths advertised in session.hello / system.info.  The
     * daemon overrides them from its --tap name; an inproc test server keeps
     * the defaults. */
    char shm_tap_path[128];
    char shm_scope_path[128];
    char shm_sfx_path[128];
    void *sfx_ctx;
    uint32_t (*sfx_epoch_bump)(void *ctx);
    uint32_t (*sfx_epoch_get)(void *ctx);
    uint32_t started_ms;
    uint64_t instance_id;
    RpcOp ops[RPC_OP_SLOTS];
    unsigned op_next;
    /* Pending frontend acknowledgement (daemon-side handshake). */
    int ack_pending;
    char ack_event[32];
    unsigned ack_id;
    unsigned ack_seq;
    uint32_t ack_deadline_ms;
    int ack_received;
};

/* Method table entry; returns 0 on success (result written into `out`).
 * `c` is the calling client (session.hello/subscribe update its role and
 * subscription). */
typedef int (*RpcHandler)(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **err_code,
                          const char **err_msg);

typedef struct {
    const char *method;
    RpcHandler fn;
} RpcMethod;

/* Method table (rpc_methods.c). */
const RpcMethod *rpc_find_method(const char *method);

/* Serialize the whole state into `w` (state.snapshot body); `c` supplies the
 * connection-scoped `seq` watermark. */
void rpc_write_snapshot(RpcServer *srv, RpcClient *c, JsonWriter *w);

/* Send one event object to `c`.  `srv` is only needed so a failed send can
 * retire the slot (and its client count) instead of leaving a half-written
 * line in the stream. */
void rpc_send_event(RpcServer *srv, RpcClient *c, const char *event,
                    unsigned seq, const char *data_json);

/* ---- transport boundary (ADR-0100 D1) --------------------------------
 *
 * These are the only ways the protocol half (rpc.c/rpc_ack.c/rpc_async.c)
 * touches a connection.  The concrete transport installs write_fn/release
 * when it accepts a client, so no socket call ever appears outside
 * rpc_unix.c and no core type name appears in the frontend SDK. */

/* Write one frame.  Blocking-with-timeout: used for request replies, where a
 * dropped frame desynchronises the client anyway.  Returns 0 when the whole
 * buffer was written, -1 otherwise (errno set). */
int rpc_client_write(RpcServer *srv, RpcClient *c, const char *buf, size_t len);

/* Same, but never waits for a slow reader: the event fan-out drops the event
 * on EAGAIN instead of parking the daemon (final review P0-05). */
int rpc_client_write_event(RpcServer *srv, RpcClient *c, const char *buf,
                           size_t len);

/* Hand client-side bytes to the framing layer: append to the connection
 * buffer and dispatch every complete request line.  Shared by the AF_UNIX
 * reader and the in-process bridge, so both transports run identical
 * dispatch/generation/op-ledger code. */
void rpc_client_feed(RpcServer *srv, RpcClient *c, const char *bytes,
                     size_t len);

/* Retire a connection slot (idempotent; releases the transport side). */
void rpc_client_close(RpcServer *srv, RpcClient *c);

int rpc_m_library_list(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **err_code,
                        const char **err_msg);
int rpc_m_artwork_resolve(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **err_code,
                          const char **err_msg);
void artwork_shutdown(void);
int rpc_m_audio_set_mix(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg);
int rpc_m_audio_set_mix_format(RpcServer *srv, RpcClient *c,
                               const JsonVal *params, JsonWriter *out,
                               const char **code, const char **msg);
int rpc_m_route_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                    JsonWriter *out, const char **err_code,
                    const char **err_msg);
int rpc_m_route_set_mix(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **err_code,
                        const char **err_msg);
int rpc_m_library_scan(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **err_code,
                       const char **err_msg);
int rpc_m_library_rebuild(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **err_code,
                          const char **err_msg);
int rpc_m_library_scan_status(RpcServer *srv, RpcClient *c,
                              const JsonVal *params, JsonWriter *out,
                              const char **err_code, const char **err_msg);
int rpc_m_playlist_list(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **err_code,
                        const char **err_msg);
int rpc_m_playlist_tracks(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **err_code,
                          const char **err_msg);
int rpc_m_playlist_refresh(RpcServer *srv, RpcClient *c,
                           const JsonVal *params, JsonWriter *out,
                           const char **err_code, const char **err_msg);

/* Table fragment for rpc_power.c (NULL-terminated). */
extern const RpcMethod rpc_power_methods[];
extern const RpcMethod rpc_bt_methods[];
extern const RpcMethod rpc_wifi_methods[];
extern const RpcMethod rpc_airplay_methods[];
extern const RpcMethod rpc_web_methods[];
void rpc_web_emit_changed(RpcServer *srv);
extern const RpcMethod rpc_usbdac_methods[];
extern const RpcMethod rpc_eq_methods[];
extern const RpcMethod rpc_btsink_methods[];
extern const RpcMethod rpc_storage_methods[];
extern const RpcMethod rpc_dirs_methods[];
extern const RpcMethod rpc_queue_methods[];
extern const RpcMethod rpc_display_methods[];
extern const RpcMethod rpc_region_methods[];
extern const RpcMethod rpc_frontend_prefs_methods[];
extern const RpcMethod rpc_dsp_methods[];
void rpc_dsp_emit_changed(RpcServer *srv);
void rpc_region_init(void);
void rpc_region_trigger_ntp_auto(void);
int rpc_m_display_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg);
int rpc_m_display_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg);
int rpc_m_loudness_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg);
int rpc_m_loudness_request(RpcServer *srv, RpcClient *c, const JsonVal *params,
                           JsonWriter *out, const char **code,
                           const char **msg);
int rpc_m_queue_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                    JsonWriter *out, const char **code, const char **msg);
int rpc_m_queue_set_shuffled(RpcServer *srv, RpcClient *c,
                             const JsonVal *params, JsonWriter *out,
                             const char **code, const char **msg);
int rpc_m_library_dirs(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg);
int rpc_m_library_set_dir_ignored(RpcServer *srv, RpcClient *c,
                                  const JsonVal *params, JsonWriter *out,
                                  const char **code, const char **msg);
int rpc_m_storage_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg);
int rpc_m_storage_mount(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code, const char **msg);
int rpc_m_storage_unmount(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code, const char **msg);
int rpc_m_storage_set_auto_mount(RpcServer *srv, RpcClient *c,
                                 const JsonVal *params, JsonWriter *out,
                                 const char **code, const char **msg);
int rpc_m_storage_ums(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg);

/* Finish the pending ack handshake: emits power.screen_applied when the ack
 * matched or the deadline passed.  Called from the daemon loop. */
int rpc_server_ack_tick(RpcServer *srv, int *acked);
/* Write the authoritative session_generation object. */
void rpc_write_session_generation(RpcServer *srv, JsonWriter *w);
/* Validate the complete session_generation carried by a mutating request. */
int rpc_validate_session(RpcServer *srv, const JsonVal *params,
                         const char **code, const char **msg);
int rpc_method_is_mutating(const char *method);
int rpc_session_gate(RpcServer *srv, RpcClient *c, const char *method,
                     const JsonVal *params, const char *id);
int rpc_media_slow(const char *method);
int rpc_media_ums_on(const JsonVal *params);
int rpc_media_dispatch(RpcServer *srv, RpcClient *c, const char *method,
                       const JsonVal *params, const char *id, const char *op);
void rpc_media_error(int sr, const char **code, const char **msg);
int rpc_media_async_busy(void);
int rpc_media_async_start(RpcServer *srv, const char *method, const char *op,
                          int ums_on);
void rpc_media_async_tick(RpcServer *srv);
int rpc_eq_dispatch(RpcServer *srv, RpcClient *c, const char *method,
                    const JsonVal *params, const char *id, const char *op);
int rpc_eq_async_busy(void);
void rpc_eq_async_tick(RpcServer *srv);
int storage_helper_main(const char *method);
/* Operation ledger: 0 new (recorded pending), 1 replay ok (body), 2 replay
 * error, -1 same id with a different request. */
int rpc_op_lookup(RpcServer *srv, const char *op, const char *method,
                  unsigned long long hash, const char **body,
                  const char **code, const char **msg);
/* Fill the query response for an op_id; returns -1 when unknown. */
int rpc_op_query(RpcServer *srv, const char *op, JsonWriter *out);
int rpc_m_system_op_result(RpcServer *srv, RpcClient *c, const JsonVal *params,
                           JsonWriter *out, const char **code,
                           const char **msg);
int rpc_m_switch_frontend(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg);
unsigned long long rpc_op_hash(const JsonVal *params);
void rpc_op_finish_ok(RpcServer *srv, const char *op, const char *body);
void rpc_op_finish_err(RpcServer *srv, const char *op, const char *code,
                       const char *msg);
void rpc_op_free(RpcServer *srv);
void rpc_send_success(RpcServer *srv, RpcClient *c, const char *id,
                      const char *body);
/* Replay an existing op_id if already in the ledger (before session_generation
 * validation, so retries of epoch-advancing ops return their stored result
 * instead of STALE).  Returns 1 when it handled the reply. */
int rpc_op_check_replay(RpcServer *srv, RpcClient *c, const char *method,
                        const JsonVal *params, const char *id_json);
/* Allocate a new pending op_id slot (or replay if present); returns 1 when it
 * handled the reply. */
int rpc_op_replay(RpcServer *srv, RpcClient *c, const char *method,
                  const JsonVal *params, const char *id_json);
void rpc_client_send_error(RpcServer *srv, RpcClient *c, const char *id,
                           const char *code, const char *msg);
void rpc_client_send_result(RpcServer *srv, RpcClient *c, const char *id,
                            const char *body);

/* Monotonic counter of dispatched requests: the daemon's power policy treats a
 * new value as user activity. */
unsigned rpc_server_request_seq(RpcServer *srv);
unsigned rpc_server_touch_pokes(RpcServer *srv);

/* Daemon-side decoded RGBA artwork cache (rpc_art_cache.c). */
void rpc_art_cache_path(const char *path, int side, char *out, size_t cap);
int  rpc_art_cache_ready(const char *file, size_t want);
int  rpc_art_cache_build(const char *path, int side);

#endif /* PLAYER_CORE_RPC_INTERNAL_H */
