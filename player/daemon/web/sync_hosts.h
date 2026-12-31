/* daemon/web/sync_hosts.h - sync apps that wait for a request from this
 * device, and the one current request (RFC-0008).
 *
 * musicos-webd is the authority: it replaces the whole state with
 * `web.sync_hosts`, and nothing here is saved.  musicosd only relays it to the
 * UI and forwards the user's Sync / Cancel.  Main thread only, like the rest
 * of daemon/web.
 */
#ifndef PLAYER_DAEMON_WEB_SYNC_HOSTS_H
#define PLAYER_DAEMON_WEB_SYNC_HOSTS_H

#include "shared/wire/json.h"

#define WEB_SYNC_HOSTS_MAX 8    /* MAX_HOSTS in webd/src/sync_request.rs */

/* Takes the parameters of `web.sync_hosts`.  Returns 0, or -EINVAL with the
 * old state untouched. */
int web_sync_hosts_update(const JsonVal *params);

/* musicos-webd stopped: no app is connected, and a running request is lost. */
void web_sync_hosts_reset(void);

/* Revoke All: no app is known any more. */
void web_sync_hosts_clear(void);

/* The user asked for a sync.  Shows it as waiting until musicos-webd answers.
 * Returns 0, -ENOENT for an unknown app, -ESTALE when it has to be paired
 * again, or -EBUSY while another request runs. */
int web_sync_hosts_start(const char *host_id);

/* 1 while a request is neither done nor failed. */
int web_sync_hosts_active(void);

/* Writes `sync_hosts` and `sync_request` into the open web.get object. */
void web_sync_hosts_write(JsonWriter *out);

#endif /* PLAYER_DAEMON_WEB_SYNC_HOSTS_H */
