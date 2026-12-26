/* app/ctl_names.h - human-readable names for SDK enums (musicos-ctl). */
#ifndef PLAYER_APP_CTL_NAMES_H
#define PLAYER_APP_CTL_NAMES_H

#include <musicos_frontend/mf.h>

const char *ctl_sync_name(MfSyncState s);
const char *ctl_mode_name(MfPlayMode m);
const char *ctl_volume_source_name(MfVolumeSource s);
const char *ctl_op_state_name(MfOpState s);
const char *ctl_ext_domain_name(MfExtDomain d);

#endif /* PLAYER_APP_CTL_NAMES_H */
