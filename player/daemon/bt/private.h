/* bt_private.h - state shared by the BlueZ backend's files.
 *
 * bt_backend.c was 838 lines under one #ifdef MUSICOS_HOST: the snapshot
 * reader, the pairing agent, the command worker and the public API.  The
 * device side is now three files plus this header; the desktop links
 * bt_stub.c instead of all three.
 *
 * One D-Bus connection, one snapshot, one command queue: the state is one
 * object.  Private to the module.
 */
#ifndef PLAYER_BT_PRIVATE_H
#define PLAYER_BT_PRIVATE_H

#include "daemon/bt/backend.h"

#include <gio/gio.h>
#include <glib.h>

#include <pthread.h>
#include <stdint.h>


#define ADAPTER_PATH "/org/bluez/hci0"
#define AGENT_PATH "/org/musicos/agent"


extern GMainContext *g_bt_ctx;
extern GDBusConnection *g_bt_bus;

/* The pairing agent must outlive individual commands: BlueZ may ask it for
 * AVRCP/A2DP authorization while the player is streaming.  A dedicated
 * connection + main loop avoids the command worker blocking on the agent. */
extern pthread_t g_bt_agent_thread;
extern GMainContext *g_bt_agent_ctx;
extern GMainLoop *g_bt_agent_loop;
extern GDBusConnection *g_bt_agent_bus;
extern guint g_bt_agent_reg;
extern int g_bt_agent_ready, g_bt_agent_rc;
extern pthread_mutex_t g_bt_agent_mu;
extern pthread_cond_t g_bt_agent_cv;

extern GMainLoop *g_bt_pair_loop;
extern GSource *g_bt_pair_source;
extern int g_bt_pair_ok;

extern pthread_t g_bt_worker;
extern pthread_t g_bt_init_thread;
extern int g_bt_init_started;
extern pthread_mutex_t g_bt_cmd_mu;
extern pthread_cond_t g_bt_cmd_cv;
extern pthread_cond_t g_bt_done_cv;
extern int g_bt_ready, g_bt_init_rc;
extern int g_bt_cmd_pending, g_bt_cmd_done;
/* CMD_SCAN sleeps for its whole inquiry window, so StopDiscovery cannot be a
 * queued command: the UI sets g_bt_scan_cancel and the scan loop breaks at the
 * next 1 s tick.  g_bt_scan_active tells the UI whether there is a scan to
 * stop.  Both are guarded by g_bt_cmd_mu. */
extern int g_bt_scan_active, g_bt_scan_cancel;
extern BtSnapshot g_bt_snap;
extern pthread_mutex_t g_bt_snap_mu;

typedef enum {
    CMD_REFRESH, CMD_SCAN, CMD_PAIR, CMD_CONNECT, CMD_DISCONNECT,
    CMD_POWER, CMD_FORGET, CMD_DISCOVERABLE, CMD_SINK_SOFTVOL
} CmdType;
typedef struct {
    CmdType type;
    int seconds;
    int value;
    char address[BT_ADDR_LEN];
    int result;
} Cmd;
extern Cmd g_bt_cmd;

/* UI requests wait in this small FIFO when the worker is busy.  Without it a
 * background refresh (player poll every 2 s, sink watch every 800 ms) could
 * silently swallow a pair/power/discoverable request. */
#define BT_CMD_QUEUE_LEN 4

extern const char *agent_xml;

/* ---- bt_snapshot.c --------------------------------------------------- */
void snap_state(BtState state);
void snap_error(const char *msg);
void snap_clear_error(void);
void refresh_snapshot(void);
void refresh_codec(BtSnapshot *s);
void refresh_sink(BtSnapshot *s);
void refresh_sink_player(BtSnapshot *s);

/* D-Bus helpers (bt_snapshot.c) */
GVariant *call_sync(const char *dest, const char *path, const char *iface,
                    const char *method, GVariant *params,
                    const GVariantType *reply_type, int timeout_ms, GError **err);
int set_bool_prop(const char *iface, const char *name, gboolean value);
int set_u32_prop(const char *iface, const char *name, guint32 value);
int set_string_prop(const char *iface, const char *name, const char *value);
int set_device_trusted(const char *addr);
char *device_path_for(const char *addr);

/* ---- bt_ops.c -------------------------------------------------------- */
int do_pair(const char *address);
int do_connect(const char *address);
void do_disconnect(const char *address);
void *agent_worker(void *arg);

/* ---- bt_backend.c ---------------------------------------------------- */
int init_thread_start(void);

#endif /* PLAYER_BT_PRIVATE_H */
