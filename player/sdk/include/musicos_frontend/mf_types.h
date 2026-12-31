/* mf_types.h - core value types of the musicOS frontend SDK (ADR-0100 D4).
 *
 * This header is the bottom of the public include graph: it depends only on
 * the three ISO C99 headers below, so an external C / C++ / Rust (bindgen)
 * consumer can include it with no project include path at all.
 *
 * Conventions shared by every header in musicos_frontend:
 *   - `mf_*` / `Mf*` names are the public surface; nothing else is exported
 *     from libmusicos_frontend.a (ADR-0100 A12).
 *   - Time is always milliseconds.  Track/queue identities are opaque values
 *     from the SDK; callers never do index arithmetic on them.
 *   - API version is source-level: MF_API_VERSION is a compile-time constant,
 *     not a promise of binary ABI compatibility across releases (ADR-0100 D2).
 *
 * Frozen: ADR-0100 Phase 2b (2026-12-13).  Phase 2a/2b exercised this
 * header from a headless CLI and a non-LVGL reference frontend; no
 * signature change was needed.  Changing it now requires a new ADR.
 *
 * Phase 3 prerequisite exception (2026-12-13): MF_MAX_CODEC 16 -> 32.  The
 * daemon's library rows carry the rendered format ("44.1 kHz / 16 bit") and
 * 16 bytes truncated it to "16 b" in the split shell.  This is a buffer
 * capacity fix, not a signature/contract change: no function, struct field or
 * JSON name moved, MF_API_VERSION stays 1, and the SDK makes no binary ABI
 * promise across releases (D2).
 */
#ifndef MUSICOS_FRONTEND_MF_TYPES_H
#define MUSICOS_FRONTEND_MF_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MF_API_VERSION 1
/* Wire protocol this SDK speaks.  Must stay in lockstep with
 * core/rpc.h:RPC_PROTOCOL_VERSION and docs/frontend-protocol.md. */
#define MF_PROTOCOL_VERSION 2

#define MF_MAX_DAEMON_INSTANCE 40
#define MF_MAX_TRACK_UID 40
#define MF_MAX_PATH 512
#define MF_MAX_TITLE 128
#define MF_MAX_ARTIST 96
#define MF_MAX_ALBUM 96
#define MF_MAX_LABEL 128
#define MF_MAX_TOAST 160
#define MF_MAX_MESSAGE 192
/* Long enough for a track's rendered "44.1 kHz / 16 bit" subtitle, which the
 * daemon's library rows carry verbatim: 16 truncated it to "16 b" in the
 * split shell (ADR-0100 Phase 3 prerequisite, found by dump-regress). */
#define MF_MAX_CODEC 32

/* Protocol limits mirrored here so callers can size buffers and reason about
 * back pressure without including an internal header. */
#define MF_SEND_QUEUE_DEPTH 64
#define MF_HEARTBEAT_INTERVAL_MS 5000
#define MF_HEARTBEAT_TIMEOUT_MS 12000
#define MF_HANDSHAKE_TIMEOUT_MS 5000
#define MF_RESYNC_INTERVAL_MS 250
#define MF_RESYNC_BUDGET_MS 30000
#define MF_OP_POLL_INTERVAL_MS 50
#define MF_OP_BUDGET_MS 60000
#define MF_RECONNECT_DELAY_MS 250

/* Opaque client handle.  Declared exactly once for the whole public API. */
typedef struct MfClient MfClient;

/* Result codes.  MF_OK is success; every negative value is a failure.  The
 * wire error codes in docs/frontend-protocol.md §7 map onto these values in
 * mf_error_from_code(). */
typedef enum MfError {
    MF_OK = 0,
    MF_ERR_IO = -1,
    MF_ERR_PROTOCOL = -2,
    MF_ERR_TIMEOUT = -3,
    MF_ERR_BUSY = -4,
    MF_ERR_STALE = -5,
    MF_ERR_NOT_FOUND = -6,
    MF_ERR_BAD_PARAMS = -7,
    MF_ERR_UNSUPPORTED = -8,
    MF_ERR_ROLE_TAKEN = -9,
    MF_ERR_OUTCOME_UNKNOWN = -10,
    MF_ERR_OVERLOAD = -11,
    MF_ERR_NOT_CONNECTED = -12,
    MF_ERR_INVALID_ARG = -13,
    MF_ERR_NOMEM = -14
} MfError;

/* Frontend role in the v2 handshake.  Exactly one primary may be connected;
 * only the primary may answer screen/suspend ACKs (ADR-0100 D2/D4). */
typedef enum MfRole {
    MF_ROLE_OBSERVER = 0,
    MF_ROLE_CONTROLLER = 1,
    MF_ROLE_PRIMARY = 2
} MfRole;

/* Lifecycle of the local protocol engine.  MF_SYNC_ONLINE means the view in
 * memory is complete; every other state means the last committed view is kept
 * readable but must not drive media writes. */
typedef enum MfSyncState {
    MF_SYNC_OFFLINE = 0,
    MF_SYNC_CONNECTING = 1,
    MF_SYNC_SYNCING = 2,
    MF_SYNC_RESYNCING = 3,
    MF_SYNC_ONLINE = 4
} MfSyncState;

/* Why the engine last entered MF_SYNC_RESYNCING / MF_SYNC_OFFLINE. */
typedef enum MfSyncReason {
    MF_SYNC_REASON_NONE = 0,
    MF_SYNC_REASON_LOCAL = 1,
    MF_SYNC_REASON_SEQUENCE_GAP = 2,
    MF_SYNC_REASON_STALE = 3,
    MF_SYNC_REASON_IO = 4,
    MF_SYNC_REASON_TIMEOUT = 5,
    MF_SYNC_REASON_RECONNECT = 6
} MfSyncReason;

/* Terminal state of one write operation (protocol spec E03).  MF_OP_PENDING
 * covers the window between send and the response / op_result query. */
typedef enum MfOpState {
    MF_OP_UNKNOWN = 0,
    MF_OP_PENDING = 1,
    MF_OP_APPLIED = 2,
    MF_OP_REJECTED = 3,
    MF_OP_STALE = 4,
    MF_OP_OUTCOME_UNKNOWN = 5
} MfOpState;

/* Opaque, instance-unique operation identity.  0 is never a valid id. */
typedef uint64_t MfOpId;

/* Capability bitmap advertised by session.hello. */
typedef uint32_t MfCapFlags;
#define MF_CAP_BT_SOURCE (1u << 0)
#define MF_CAP_BT_SINK (1u << 1)
#define MF_CAP_USBDAC (1u << 2)
#define MF_CAP_MIX (1u << 3)
#define MF_CAP_UMS (1u << 4)
#define MF_CAP_HW_PEQ (1u << 5)
#define MF_CAP_DSP (1u << 6)

/* Which parts of MfView changed. */
typedef uint32_t MfDirtyFlags;
#define MF_DIRTY_PLAYBACK (1u << 0)
#define MF_DIRTY_QUEUE (1u << 1)
#define MF_DIRTY_VOLUME (1u << 2)
#define MF_DIRTY_POWER (1u << 3)
#define MF_DIRTY_LIBRARY (1u << 4)
#define MF_DIRTY_ROUTE (1u << 5)
#define MF_DIRTY_BT (1u << 6)
#define MF_DIRTY_STORAGE (1u << 7)
#define MF_DIRTY_BTSINK (1u << 8)
#define MF_DIRTY_USBDAC (1u << 9)
#define MF_DIRTY_EQ (1u << 10)
#define MF_DIRTY_DISPLAY (1u << 11)
#define MF_DIRTY_SETTINGS (1u << 12)
#define MF_DIRTY_WIFI (1u << 13)
#define MF_DIRTY_REGION (1u << 14)
#define MF_DIRTY_AIRPLAY (1u << 15)
#define MF_DIRTY_WEB (1u << 16)
#define MF_DIRTY_OPT_USAGE (1u << 17)
#define MF_DIRTY_DSP (1u << 18)
#define MF_DIRTY_ALL 0xffffffffu

/* Selective /opt3 reset category bitmask for mf_cmd_opt_reset(). */
#define MF_OPT_RESET_CACHE (1u << 0)
#define MF_OPT_RESET_LIBRARY (1u << 1)
#define MF_OPT_RESET_ADDONS (1u << 2)
#define MF_OPT_RESET_SETTINGS (1u << 3)

/* Complete commit point (spec V01): two snapshots are the same generation if
 * and only if all three fields match.  local_seq is the connection watermark
 * used for resync accounting only and is never sent on the wire. */
typedef struct MfCommitPoint {
    char daemon_instance[MF_MAX_DAEMON_INSTANCE];
    uint32_t library_generation;
    uint64_t queue_epoch;
    uint32_t local_seq;
} MfCommitPoint;

/* A rendered track identity.  queue_row == -1 for non-queue contexts; a queue
 * row disambiguates duplicate tracks without exposing a raw library index. */
typedef struct MfTrackRef {
    MfCommitPoint commit;
    char track_uid[MF_MAX_TRACK_UID];
    char path[MF_MAX_PATH];
    int32_t queue_row;
} MfTrackRef;

/* Optional "back to album/artist/folder" identity for a temporary queue
 * (same fields the daemon's QueueOrigin persists). */
typedef struct MfQueueOrigin {
    int32_t kind;
    char arg[512];
    char arg2[128];
    int32_t scroll_y;
    int32_t parent_scroll_y;
    char trail[256];   /* route to the page, written and read by the frontend */
    int32_t focus;
} MfQueueOrigin;

/* Error detail for the last synchronous failure. */
typedef struct MfErrorInfo {
    MfError code;
    int os_errno;
    char message[MF_MAX_MESSAGE];
} MfErrorInfo;

/* Human-readable name ("OK", "STALE", ...), never NULL. */
const char *mf_error_name(MfError err);
/* Map a protocol error code string to the matching MfError. */
MfError mf_error_from_code(const char *code);

#endif /* MUSICOS_FRONTEND_MF_TYPES_H */
