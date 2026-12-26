/* app/inproc_bridge.h - host-side in-process transport for mf-test / wasm
 * (ADR-0100 D2.2).
 *
 * Lives in app/ on purpose: it includes core/player.h and core/rpc.h, while
 * libmusicos_frontend.a must stay 100% free of daemon types (A11/A12).  A
 * single-process host that links both archives uses this bridge to hand the
 * SDK a standard MfTransport whose peer is a real RpcServer driven through
 * core/rpc_inproc.c - the exact same framing, commit-point and op-ledger code
 * as the AF_UNIX daemon.
 *
 * Pumping model: transport.write() feeds rpc_client_feed(), which dispatches
 * synchronously and queues the reply + any events it emitted into the s2c
 * ring; the frontend's mf_tick() drains it.  musicos_inproc_bridge_pump()
 * runs the daemon-side handshake tick (screen ACK completion) between ticks.
 *
 * Ownership: the bridge installs PlayerCoreHooks on the core while open (so
 * core state changes fan out as real events) and restores the previous table
 * on close.  The core itself stays owned by the caller.
 */
#ifndef PLAYER_APP_INPROC_BRIDGE_H
#define PLAYER_APP_INPROC_BRIDGE_H

#include "daemon/core/player.h"
#include "daemon/rpc/rpc.h"
#include "musicos_frontend/mf_client.h"

typedef struct MusicosInprocBridge MusicosInprocBridge;

/* Create the RpcServer + duplex ring around `core`.  On success writes the
 * server (for the daemon-side pump/asserts) and a transport handle the SDK
 * can consume.  Returns NULL on allocation/slot failure. */
MusicosInprocBridge *musicos_inproc_bridge_open(PlayerCore *core,
                                                RpcServer **out_srv,
                                                MfTransport *out_tp);

/* Tear the connection down and restore the core hooks.  Safe on NULL. */
void musicos_inproc_bridge_close(MusicosInprocBridge *bridge);

/* Run the daemon-side periodic work that matters to the control plane: the
 * pending screen/suspend ACK deadline.  Call between mf_tick() rounds. */
void musicos_inproc_bridge_pump(MusicosInprocBridge *bridge);

#endif /* PLAYER_APP_INPROC_BRIDGE_H */
