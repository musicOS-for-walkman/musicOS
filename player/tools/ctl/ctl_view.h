/* app/ctl_view.h - MfView -> JSON for `musicos-ctl --status`. */
#ifndef PLAYER_APP_CTL_VIEW_H
#define PLAYER_APP_CTL_VIEW_H

#include <musicos_frontend/mf.h>

/* Pump mf_tick() until the peripheral views are complete (bounded), then print
 * the committed view as one JSON object.  Returns 0 on success. */
int ctl_view_status(MfClient *mf);

#endif /* PLAYER_APP_CTL_VIEW_H */
