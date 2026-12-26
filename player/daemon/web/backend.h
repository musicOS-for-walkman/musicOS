/* daemon/web/backend.h - musicos-webd supervision, Avahi registration, pairing,
 * device confirmation, power lease, and synchronous storage quiesce (ADR-0103).
 *
 * musicosd owns this service lifecycle and persists its root-only config in
 * `<config_dir>/web.conf` so a compromised non-root `musicos-webd` cannot
 * weaken `high_security` or change exposure mode.
 */
#ifndef PLAYER_DAEMON_WEB_BACKEND_H
#define PLAYER_DAEMON_WEB_BACKEND_H

#include <stddef.h>
#include <stdint.h>

typedef struct RpcServer RpcServer;

typedef enum {
    WEB_MODE_OFF = 0,
    WEB_MODE_LAN = 1,
    WEB_MODE_TUNNEL = 2,
} WebMode;

typedef struct {
    int available;              /* musicos-webd binary found */
    WebMode mode;               /* off / lan / tunnel */
    int running;                /* child process currently alive */
    int high_security;          /* require device confirmation for agent/tokens */
    int port;                   /* HTTP listen port (default 8080) */
    char lan_ip[46];            /* bound wlan0 IP when in LAN mode */
    char hostname[64];          /* system mDNS hostname (walkman-xxxxxx) */
    char url[128];              /* primary URL for display (IPv4 or 127.0.0.1) */
    char mdns_url[128];         /* http://<hostname>.local:<port> when in LAN */

    /* Active browser pairing code (8 digits, 300 s TTL). */
    int pair_active;
    char pair_code[16];
    char pair_url[160];
    int pair_remaining_s;

    /* Pending device confirmation modal (one at a time, 60 s TTL). */
    int confirm_pending;
    char confirm_id[48];
    char confirm_kind[16];      /* "agent" | "token" */
    char confirm_name[64];
    char confirm_scopes[64];
    char confirm_code[16];
    char confirm_source[64];
    int confirm_remaining_s;

    int lease_active;           /* temporary power_inhibit_mem lease */
    int lease_remaining_s;
    int quiescing;              /* storage unmount / UMS in progress */
    char error[128];
} WebSnapshot;

const char *web_mode_name(WebMode mode);
int web_mode_parse(const char *s, WebMode *out);

int web_backend_start(const char *core_sock_path);
void web_backend_shutdown(void);
void web_backend_snapshot(WebSnapshot *out);

int web_backend_set_mode(WebMode mode);
int web_backend_set_high_security(int on);

int web_backend_pair_start(void);
void web_backend_pair_stop(void);

/* Called by musicos-webd (RPC_ROLE_WEBD) to request a device modal.
 * Returns 0 on accept, -EBUSY if another confirm is pending, -EINVAL on bad args. */
int web_backend_confirm_request(const char *id, const char *kind,
                                const char *name, const char *scopes,
                                const char *code, const char *source,
                                int ttl_s);

/* Called by primary UI to approve/deny pending confirmation.
 * Returns 0 if matched and resolved, -ENOENT if not pending / id mismatch. */
int web_backend_confirm_decide(const char *id, int approved,
                               char *resolved_id, size_t cap);

/* Temporary power_inhibit_mem lease owned by musicos-webd during active sync.
 * ttl_s == 0 releases immediately; otherwise clamped to 1..600 s. */
int web_backend_set_lease(int ttl_s);
int web_backend_lease_active(void);

/* Synchronous storage quiesce before UMS or SD unmount (ADR-0103 D5).
 * Emits `web.quiesce`, waits up to timeout_ms for `web.quiesce_ack`, and
 * force-kills musicos-webd on timeout so no media FDs survive into umount(). */
void web_backend_quiesce_sync(RpcServer *srv, int timeout_ms);
void web_backend_quiesce_ack(unsigned quiesce_id);
void web_backend_resume_storage(void);

/* Periodic tick (called ~1 Hz from daemon_poll). Updates child state, Wi-Fi IP
 * changes, pairing/confirm/lease expiry. If a pending confirmation timed out,
 * writes its id into `expired_confirm_id` (when non-NULL) and returns 1. */
int web_backend_tick(uint32_t now_ms, const char *wifi_ip, int wifi_connected,
                     char *expired_confirm_id, size_t expired_cap);

/* Suspend hook: stop webd cleanly when entering mem sleep (lease_active must
 * already have been checked to veto suspend). */
void web_backend_suspend(void);

#endif /* PLAYER_DAEMON_WEB_BACKEND_H */
