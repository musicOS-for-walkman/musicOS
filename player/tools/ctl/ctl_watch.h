/* app/ctl_watch.h - typed MfEvent stream for `musicos-ctl --watch`. */
#ifndef PLAYER_APP_CTL_WATCH_H
#define PLAYER_APP_CTL_WATCH_H

#include <musicos_frontend/mf.h>

/* Install as MfConfig.on_event: prints one typed line per event. */
void ctl_watch_on_event(void *ctx, const MfEvent *ev);

/* Run the poll/mf_tick() loop for watch_ms (-1 = until SIGINT/SIGTERM) and
 * print the event count to stderr unless MUSICOS_CTL_QUIET is set. */
int ctl_watch_run(MfClient *mf, int watch_ms);

#endif /* PLAYER_APP_CTL_WATCH_H */
