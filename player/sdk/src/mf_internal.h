/* frontend/src/mf_internal.h - private state of libmusicos_frontend.a.
 *
 * Not installed, not part of the public contract.  Everything here is
 * `mf__`-prefixed (or static) so A12 can assert that the archive exports only
 * `mf_*` symbols.
 */
#ifndef PLAYER_FRONTEND_MF_INTERNAL_H
#define PLAYER_FRONTEND_MF_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "musicos_frontend/mf.h"
#include "wire/json.h"
#include "wire/strpool.h"

/* The SDK refuses to grow its reassembly buffer past this.  The largest frame
 * the daemon sends is a snapshot or queue event with MF_MAX_TRACKS rows
 * (~350 KiB). */
#define MF_LINE_MAX (512 * 1024)
/* Requests may be as large as the daemon accepts (RPC_MAX_LINE): replacing the
 * queue sends an index and a uid per track. */
#define MF_REQUEST_MAX (2 * 1024 * 1024)
#define MF_INBUF_INITIAL 8192
/* Per-drain read budget (>= MF_LINE_MAX so one max-sized frame always finishes
 * within a single tick, while a flooding peer still yields to the UI loop). */
#define MF_DRAIN_BUDGET_BYTES (512 * 1024)
/* Node arena for one parsed line.  A library page is 128 rows with ~18
 * fields plus the artists array, which stays well under this; a snapshot also
 * carries queue.order[MF_MAX_TRACKS]. */
#define MF_JSON_NODES (MF_MAX_TRACKS + 8192)
#define MF_MAX_REQUESTS 128
#define MF_MAX_OPS 128
#define MF_OP_ID_LEN 40
/* The daemon library is capped at LIBRARY_MAX_TRACKS; mirror it so the
 * replica and queue order have a fixed upper bound. */
#define MF_MAX_TRACKS 50000
#define MF_LIB_PAGE 128
#define MF_REFRESH_INTERVAL_MS 200
#define MF_REFRESH_DOMAIN_INTERVAL_MS 1000
#define MF_FETCH_REQ_TIMEOUT_MS 5000
#define MF_SCOPE_MAX_FRAMES 2048
#define MF_LOUDNESS_CACHE_MAX 32
#define MF_RESYNC_EVENT_CAP 256
#define MF_RESYNC_EVENT_BYTES (512 * 1024)

typedef struct MfBufferedEvent {
    uint32_t seq;
    char *line;
    size_t len;
} MfBufferedEvent;

typedef enum MfReqKind {
    MF_REQ_CALL = 0,
    MF_REQ_HELLO,
    MF_REQ_SNAPSHOT,
    MF_REQ_OP_RESULT,
    MF_REQ_LIB_PAGE,
    MF_REQ_LIB_SUMMARY,
    MF_REQ_DIRS,
    MF_REQ_PLAYLISTS,
    MF_REQ_SETTINGS,
    MF_REQ_ROUTE,
    MF_REQ_STORAGE,
    MF_REQ_BT,
    MF_REQ_WIFI,
    MF_REQ_AIRPLAY,
    MF_REQ_WEB,
    MF_REQ_BTSINK,
    MF_REQ_USBDAC,
    MF_REQ_EQ,
    MF_REQ_DISPLAY,
    MF_REQ_REGION,
    MF_REQ_ARTWORK,
    MF_REQ_SCOPE,
    MF_REQ_PLAYLIST_TRACKS,
    MF_REQ_POWER_CONFIG,
    MF_REQ_LOUDNESS,
    MF_REQ_FRONTEND_PREFS,
    MF_REQ_OPT_USAGE,
    MF_REQ_DSP
} MfReqKind;

/* One outstanding request.  Kept until its response arrives (or the
 * connection is dropped): matching is by `id`, never by order, because events
 * interleave with responses on the same byte stream. */
typedef struct MfRequest {
    bool used;
    uint32_t id;
    MfReqKind kind;
    MfOpId op;
    int aux;                 /* page offset / artwork side / scope source */
    bool fetch;              /* belongs to the shadow fetch, not a refresh */
    char op_str[MF_OP_ID_LEN];
    char method[32];
    char path[MF_MAX_PATH];  /* artwork source path (borrowed by the caller) */
} MfRequest;

typedef struct MfOpSlot {
    bool used;
    MfOpId id;
    char id_str[MF_OP_ID_LEN];
    char method[32];
    char daemon_instance[MF_MAX_DAEMON_INSTANCE];
    MfOpState state;
    MfError code;
    char code_name[32];
    char message[MF_MAX_MESSAGE];
    uint32_t created_ms;
    uint32_t next_poll_ms;
    uint32_t deadline_ms;
    bool poll_armed;
    bool wire_sent;
} MfOpSlot;

typedef struct MfOutMsg {
    char *line;
    size_t len;
    size_t off;
    uint32_t req_id;
    MfOpId op_id;
} MfOutMsg;

/* The committed replica and the one being assembled during a shadow resync.
 * Both are heap objects referenced by the client; the commit swaps pointers,
 * so the old replica stays readable for a callback that captured it and is
 * freed afterwards in the same mf_tick(). */
typedef struct MfLibReplica {
    bool valid;
    MfCommitPoint commit;
    int64_t total;
    int64_t visible;
    bool scanning;
    int capacity;
    int count;
    MfTrackInfo *tracks;     /* indexed by library index */
    StrPool *pool;           /* the strings of those rows */
    int ignored_count;
    char ignored[MF_MAX_IGNORED_DIRS][MF_MAX_PATH];
    int artist_count;
    int artist_cap;
    MfArtistInfo *artists;
    const char **artist_keys;  /* pool pointer of each artists[] name */
    int playlist_count;
    MfPlaylistInfo playlists[MF_MAX_PLAYLISTS];
} MfLibReplica;

/* Fetch order: snapshot (issued by the resync path) -> library pages -> the
 * metadata/peripheral reads -> commit.  A page failure restarts from a new
 * snapshot, which is the only way to guarantee one index space. */
typedef enum MfFetchStage {
    MF_FETCH_NONE = 0,
    MF_FETCH_PAGES,
    MF_FETCH_DIRS,
    MF_FETCH_PLAYLISTS,
    MF_FETCH_SETTINGS,
    MF_FETCH_ROUTE,
    MF_FETCH_STORAGE,
    MF_FETCH_BT,
    MF_FETCH_WIFI,
    MF_FETCH_AIRPLAY,
    MF_FETCH_WEB,
    MF_FETCH_BTSINK,
    MF_FETCH_USBDAC,
    MF_FETCH_EQ,
    MF_FETCH_DISPLAY,
    MF_FETCH_REGION,
    MF_FETCH_DONE
} MfFetchStage;

typedef enum MfRefreshTarget {
    MF_REFRESH_LIBRARY = 0,
    MF_REFRESH_ROUTE,
    MF_REFRESH_STORAGE,
    MF_REFRESH_BT,
    MF_REFRESH_WIFI,
    MF_REFRESH_AIRPLAY,
    MF_REFRESH_WEB,
    MF_REFRESH_BTSINK,
    MF_REFRESH_USBDAC,
    MF_REFRESH_EQ,
    MF_REFRESH_DISPLAY,
    MF_REFRESH_REGION,
    MF_REFRESH_SETTINGS,
    MF_REFRESH_POWER,
    MF_REFRESH_COUNT
} MfRefreshTarget;

typedef struct MfScopeCache {
    int16_t pcm[MF_SCOPE_MAX_FRAMES * 2];
    int frames;
    int read_off;
    int rate;
    int channels;
    uint32_t next_ms;
    uint32_t pending_ms;
    bool pending;
    MfScopeSource source;
} MfScopeCache;

typedef struct MfLoudnessEntry {
    char path[MF_MAX_PATH];
    int state;   /* 0=empty, 1=pending, 2=analyzed, 3=unanalyzed */
    double lufs;
    uint32_t updated_ms;
    uint32_t used;
} MfLoudnessEntry;

struct MfClient {
    MfConfig cfg;
    MfTransport tp;
    bool tp_open;

    MfSyncState sync;
    MfSyncReason sync_reason;
    bool hello_done;

    MfView view;      /* currently committed, readable at any time */
    MfView staging;   /* being assembled during a resync */
    MfHelloInfo hello;
    bool hello_valid;

    MfLibReplica *lib;          /* committed replica */
    MfLibReplica *staging_lib;  /* shadow replica being paged in */
    int queue_order[MF_MAX_TRACKS];
    int queue_order_count;
    int staging_order[MF_MAX_TRACKS];
    int staging_order_count;
    char playlist_path[MF_MAX_PATH];
    int playlist_ids[MF_MAX_TRACKS];
    int playlist_id_count;
    bool playlist_ready;

    uint32_t next_req_id;
    uint32_t expected_seq;
    uint32_t max_seen_seq;
    uint32_t last_rx_ms;

    char *in;         /* newline reassembly buffer */
    size_t in_len;
    size_t in_cap;
    JsonVal *arena;   /* node arena reused for every parsed line */

    MfOutMsg out[MF_SEND_QUEUE_DEPTH];
    int out_head;
    int out_count;

    MfRequest reqs[MF_MAX_REQUESTS];
    MfOpSlot ops[MF_MAX_OPS];
    uint64_t op_salt;
    uint64_t next_op;

    uint32_t resync_started_ms;
    uint32_t resync_next_ms;
    bool resync_req_pending;

    bool fetch_active;
    MfFetchStage fetch_stage;
    int fetch_offset;
    bool fetch_pending;
    uint32_t fetch_pending_ms;
    uint32_t fetch_next_ms;
    uint32_t fetch_started_ms;
    int fetch_retries;

    MfBufferedEvent *resync_evs;
    int resync_ev_count;
    int resync_ev_cap;
    size_t resync_ev_bytes;
    bool resync_ev_overflow;

    uint32_t refresh_next_ms;
    bool refresh_pending;
    uint32_t refresh_pending_ms;
    int refresh_cursor;

    MfScopeCache scope;
    MfTapReader *scope_reader;   /* ARCH-04: SHM ring, opened lazily */
    void *sfx_writer;            /* RFC-0001: SfxWriter*, opened lazily */
    uint32_t sfx_writer_epoch;   /* epoch bound to sfx_writer */
    MfPrefSnapshot *prefs;       /* RFC-0002: cached frontend prefs snapshot */
    MfDspView *dsp;              /* RFC-0004: cached external DSP snapshot */
    MfLoudnessEntry loudness[MF_LOUDNESS_CACHE_MAX];
    uint32_t loudness_clock;

    uint32_t handshake_deadline_ms;
    uint32_t reconnect_at_ms;

    bool in_event;
    MfErrorInfo last_err;
};

/* ---- small helpers (mf_client.c / mf_view.c) ------------------------- */

uint32_t mf__now(MfClient *mf);
void mf__seterr(MfClient *mf, MfError code, const char *msg);
void mf__seterrno(MfClient *mf, MfError code, int os_errno, const char *msg);
bool mf__json_str(const JsonVal *v, char *out, size_t cap);
bool mf__parse_commit_json(const JsonVal *sg, MfCommitPoint *out);
bool mf__commit_equal(const MfCommitPoint *a, const MfCommitPoint *b);
void mf__view_defaults(MfView *v);
void mf__parse_queue(const JsonVal *obj, MfQueueView *out, int *order,
                     int *order_count, int order_cap);
void mf__parse_route(const JsonVal *obj, MfRouteView *out);
void mf__parse_eq(const JsonVal *obj, MfEqView *out);
/* Parse a hello / state.snapshot result into `out`; false when the document
 * is not a complete same-generation snapshot. */
bool mf__parse_view(MfClient *mf, const JsonVal *root, MfView *out);

/* ---- outbound queue and framing (mf_io.c) ---------------------------- */

MfError mf__enqueue(MfClient *mf, MfReqKind kind, MfOpId op,
                    const char *op_str, const char *method,
                    const char *params_json);
MfError mf__enqueue_ex(MfClient *mf, MfReqKind kind, MfOpId op,
                       const char *op_str, const char *method,
                       const char *params_json, int aux, const char *path,
                       bool fetch);
MfError mf__flush(MfClient *mf);
MfError mf__drain(MfClient *mf);
void mf__drop_connection(MfClient *mf, MfSyncReason reason, MfError code,
                         const char *why);
void mf__clear_requests(MfClient *mf);
void mf__free_out_queue(MfClient *mf);
MfRequest *mf__req_find(MfClient *mf, uint32_t id);
void mf__req_release(MfClient *mf, MfRequest *req);
void mf__begin_session(MfClient *mf);

/* ---- protocol engine (mf_proto.c) ------------------------------------ */

void mf__handle_line(MfClient *mf, char *line, size_t len);
void mf__handle_response(MfClient *mf, MfRequest *req, const JsonVal *root);
void mf__handle_event(MfClient *mf, const JsonVal *root, const char *line,
                      size_t len);
void mf__apply_event(MfClient *mf, const JsonVal *root, const char *name,
                     bool emit_control);
void mf__resync_ev_clear(MfClient *mf);
void mf__resync_ev_replay(MfClient *mf);
void mf__emit(MfClient *mf, MfEvent *ev);
void mf__emit_sync(MfClient *mf, MfSyncState state, MfSyncReason reason);
void mf__fill_hello(MfClient *mf, const JsonVal *root);
MfError mf__start_handshake(MfClient *mf);

/* ---- view commit and resync (mf_sync.c) ------------------------------ */

void mf__commit_staged(MfClient *mf);
void mf__enter_resync(MfClient *mf, MfSyncReason reason, const char *why);
void mf__resync_tick(MfClient *mf, uint32_t now);
void mf__maybe_reconnect(MfClient *mf, uint32_t now);
MfError mf__reconnect_now(MfClient *mf);
void mf__start_fetch(MfClient *mf, bool initial, uint32_t seq);
void mf__fetch_tick(MfClient *mf, uint32_t now);
void mf__fetch_response(MfClient *mf, MfReqKind kind, int aux,
                        const JsonVal *root, const JsonVal *errv);
void mf__refresh_tick(MfClient *mf, uint32_t now);
void mf__free_replica(MfLibReplica *r);
MfLibReplica *mf__replica_new(int capacity, const MfCommitPoint *commit);
void mf__replica_finalize(MfLibReplica *r);

/* ---- domain/event projection (mf_view.c) ----------------------------- */

void mf__apply_domain(MfClient *mf, MfReqKind kind, const JsonVal *root,
                      const JsonVal *errv);
void mf__parse_wifi(const JsonVal *root, MfWifiView *out);
void mf__parse_airplay(const JsonVal *root, MfAirplayView *out);
void mf__apply_airplay_event(MfClient *mf, const JsonVal *data);
void mf__parse_web(const JsonVal *root, MfWebView *out);
void mf__apply_web_event(MfClient *mf, const JsonVal *data);
void mf__apply_web_confirm_event(MfClient *mf, uint32_t seq, const JsonVal *data);
int mf__apply_library_page(MfClient *mf, int offset, const JsonVal *root,
                           const JsonVal *errv);
void mf__apply_dirs(MfClient *mf, const JsonVal *root);
void mf__apply_playlists(MfClient *mf, const JsonVal *root);
void mf__apply_settings(MfClient *mf, const JsonVal *root);
void mf__apply_playlist_tracks(MfClient *mf, const char *path,
                               const JsonVal *root, const JsonVal *errv);
void mf__handle_scope_response(MfClient *mf, int source, const JsonVal *root,
                               const JsonVal *errv);
void mf__sfx_close(MfClient *mf);
void mf__prefs_free(MfClient *mf);
void mf__handle_prefs_response(MfClient *mf, MfOpId op, const JsonVal *root,
                               const JsonVal *errv);
void mf__apply_prefs_event(MfClient *mf, uint32_t seq, const JsonVal *data);
void mf__dsp_free(MfClient *mf);
void mf__handle_dsp_response(MfClient *mf, MfOpId op, const JsonVal *root,
                             const JsonVal *errv);
void mf__apply_dsp_event(MfClient *mf, const JsonVal *data);
void mf__handle_loudness_response(MfClient *mf, const char *path,
                                  const JsonVal *root, const JsonVal *errv);
void mf__emit_ext(MfClient *mf, MfExtDomain domain, MfDirtyFlags dirty);
void mf__request_refresh(MfClient *mf, MfRefreshTarget target);
MfError mf__enqueue_read_kind(MfClient *mf, MfReqKind kind, int aux,
                              const char *method, const char *params);

/* ---- operation ledger (mf_ops.c) ------------------------------------- */

MfOpSlot *mf__op_new(MfClient *mf, const char *method, char *id_out,
                     size_t id_cap);
MfOpSlot *mf__op_find(MfClient *mf, MfOpId id);
MfOpSlot *mf__op_find_str(MfClient *mf, const char *id_str);
void mf__op_set(MfClient *mf, MfOpSlot *slot, MfOpState state, MfError code,
                const char *code_name, const char *message);
void mf__op_tick(MfClient *mf, uint32_t now);
void mf__op_on_disconnect(MfClient *mf, const char *why);
void mf__op_on_hello(MfClient *mf);
void mf__op_fail_all(MfClient *mf, MfOpState state, const char *why);

/* ---- command plumbing (mf_commands.c) -------------------------------- */

MfError mf__command(MfClient *mf, const char *method, const char *extra_json,
                    MfOpId *op_out);
MfError mf__command_dynamic(MfClient *mf, const char *method, char *body,
                            size_t body_len, MfOpId *op_out);
MfError mf__command_kind(MfClient *mf, MfReqKind kind, const char *method,
                         const char *body, size_t body_len, MfOpId *op_out);
MfError mf__read_call(MfClient *mf, const char *method, const char *params);
MfError mf__require_commit(MfClient *mf, const MfCommitPoint *commit);

/* Transitional compat_shim accessor: the legacy PlayerCore mirror needs the
 * queue's library indices, which the public API deliberately does not expose. */
int mf__queue_index_at(const MfClient *mf, int row);

#endif /* PLAYER_FRONTEND_MF_INTERNAL_H */
