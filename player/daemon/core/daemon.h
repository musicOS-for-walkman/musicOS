/* core/daemon.h - the headless player daemon (ADR-0098 Phase 2).
 *
 * `musicosd` owns everything that is not pixels: the audio engine and its tap,
 * the library scanner, session persistence, settings, the hardware backends
 * (on device), the power policy (on device) and the control plane.  A frontend
 * connects over `core.sock`, reads the state, renders it and sends commands.
 *
 * This header is the embeddable core of the daemon: `make host` builds the
 * same object set with the desktop audio backend so the two-process topology
 * can be tested without a device.
 */
#ifndef PLAYER_CORE_DAEMON_H
#define PLAYER_CORE_DAEMON_H

#include "daemon/core/player.h"
#include "daemon/rpc/rpc.h"
#include "shared/wire/tap_shm.h"

typedef struct {
    const char *socket_path;   /* NULL -> daemon_default_socket() */
    const char *tap_name;      /* NULL -> MUSICOS_TAP_NAME */
    int no_session;            /* skip session restore (tests) */
    int inproc;                /* attach an in-process RPC channel, no AF_UNIX */
    int no_audio;              /* never open the output device (tests) */
    int idle_scale;            /* idle-time multiplier in percent (tests: 1000) */
} DaemonOptions;

typedef struct MusicosDaemon MusicosDaemon;
typedef struct RpcInproc RpcInproc;

/* Initialize core state, library, settings and the socket; optionally restore
 * the session.  Returns NULL on failure (a message is logged). */
MusicosDaemon *daemon_start(const DaemonOptions *opt);

/* In-process transport channel attached when opt->inproc is set (used by the
 * host/wasm in-process shell).  NULL for the AF_UNIX daemon. */
RpcInproc *daemon_inproc_channel(MusicosDaemon *d);

/* Wait up to `timeout_ms` for control-plane work, run the periodic ticks and
 * publish the tap.  Returns when the process should check its stop flag. */
void daemon_poll(MusicosDaemon *d, int timeout_ms);

/* Emit a toast event (used by the power/backends for user-facing messages). */
void daemon_toast(MusicosDaemon *d, const char *text);

/* Run one full loop iteration at the daemon's own cadence (used by --once in
 * tests: one audio tick, one library poll, one session tick). */
void daemon_tick_once(MusicosDaemon *d);

PlayerCore *daemon_core(MusicosDaemon *d);
RpcServer *daemon_rpc(MusicosDaemon *d);

/* Signal-safe stop flag: the main loop exits when this returns 1. */
int daemon_stop_requested(void);
void daemon_request_stop(int sig);

void daemon_stop(MusicosDaemon *d);

#endif /* PLAYER_CORE_DAEMON_H */
