/* shell_inproc.h - in-process shell runtime (host debug + wasm).
 *
 * The split product runs musicosd + musicos-shell over AF_UNIX.  The desktop
 * host harness and the browser build have no socket: they start the same
 * daemon (same core, backends, timers and RpcServer) in the UI process and
 * attach its in-process RpcInproc channel as the shell's MfTransport.
 */
#ifndef PLAYER_APP_SHELL_INPROC_H
#define PLAYER_APP_SHELL_INPROC_H

#include "daemon/core/daemon.h"
#include "musicos_frontend/mf_client.h"

typedef struct ShellInproc ShellInproc;

/* Start the daemon with an in-process RPC channel and fill `out_tp` with the
 * frontend transport.  Returns NULL on failure. */
ShellInproc *shell_inproc_start(MfTransport *out_tp);

/* Advance daemon periodic work (non-blocking; call once per UI loop). */
void shell_inproc_poll(ShellInproc *rt);

/* Destroy the daemon and its channel (after the MfClient is closed). */
void shell_inproc_stop(ShellInproc *rt);

/* Pump the runtime last started via shell_inproc_start() (for dump loops
 * owned by other modules; no-op when none is active). */
void shell_inproc_pump(void);

#endif /* PLAYER_APP_SHELL_INPROC_H */
