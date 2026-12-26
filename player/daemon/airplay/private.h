/* daemon/airplay/private.h - internal IPC helpers between backend.c and ipc.c. */
#ifndef PLAYER_DAEMON_AIRPLAY_PRIVATE_H
#define PLAYER_DAEMON_AIRPLAY_PRIVATE_H

#include "daemon/airplay/backend.h"
#include <stddef.h>

int  airplay_ipc_connect(const char *path);
int  airplay_ipc_rpc(int fd, const char *req_line, char *resp, size_t resp_cap,
                     int timeout_ms);
void airplay_ipc_json_esc(const char *in, char *out, size_t cap);
int  airplay_ipc_jget_str(const char *obj, const char *key, char *out, size_t cap);
int  airplay_ipc_jget_int(const char *obj, const char *key, int defv);
void airplay_ipc_parse_devices(const char *resp, AirplayPeer *out, int *count,
                               const char *connected_id);

#endif
