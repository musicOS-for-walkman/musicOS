/* daemon/web/revoke.h - Revoke All while musicos-webd cannot be told.
 *
 * musicos-webd owns the approvals in `<data_dir>/sessions.json` and reads them
 * once at startup.  When it is off or still starting, `web.revoke_all` has no
 * listener, so musicosd removes the stored approvals itself. */
#ifndef PLAYER_DAEMON_WEB_REVOKE_H
#define PLAYER_DAEMON_WEB_REVOKE_H

/* Delete every stored approval and forget the sync apps.  musicos-webd must be
 * stopped.  Returns 0 once no approval is left on disk, or -errno. */
int web_revoke_stored(const char *data_dir);

#endif /* PLAYER_DAEMON_WEB_REVOKE_H */
