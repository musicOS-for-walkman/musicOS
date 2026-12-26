/* core/daemon_stop.c - the daemon's signal-driven stop flag.
 *
 * The flag and the two accessors live outside daemon.c on purpose: a signal
 * handler may only set it (async-signal-safe), and the main loop polls
 * daemon_stop_requested() between daemon_poll() calls.  Keeping it in its own
 * translation unit also lets daemon.c stay inside the 600-line ratchet.
 */
#include "daemon/core/daemon.h"

#include <signal.h>

static volatile sig_atomic_t g_stop;

int daemon_stop_requested(void) { return g_stop != 0; }

void daemon_request_stop(int sig) {
    (void)sig;
    g_stop = 1;
}
