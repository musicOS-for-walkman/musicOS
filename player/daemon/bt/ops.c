/* bt_ops.c - pairing, connecting, and the pairing agent.
 *
 * The agent runs on its own connection and main loop so it can answer BlueZ
 * while the command worker is busy.
 */

#include "daemon/bt/private.h"
#include "shared/fsutil.h"
#include "shared/log.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const char *agent_xml =
    "<node>"
    "<interface name='org.bluez.Agent1'>"
    "<method name='Release'/>"
    "<method name='RequestPinCode'><arg type='o' direction='in'/><arg type='s' direction='out'/></method>"
    "<method name='DisplayPinCode'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
    "<method name='RequestPasskey'><arg type='o' direction='in'/><arg type='u' direction='out'/></method>"
    "<method name='DisplayPasskey'><arg type='o' direction='in'/><arg type='u' direction='in'/><arg type='q' direction='in'/></method>"
    "<method name='RequestConfirmation'><arg type='o' direction='in'/><arg type='u' direction='in'/></method>"
    "<method name='RequestAuthorization'><arg type='o' direction='in'/></method>"
    "<method name='AuthorizeService'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
    "<method name='Cancel'/>"
    "</interface></node>";

static void agent_method(GDBusConnection *conn, const gchar *sender,
                         const gchar *object_path, const gchar *interface_name,
                         const gchar *method_name, GVariant *params,
                         GDBusMethodInvocation *inv, gpointer user_data)
{
    (void)conn; (void)sender; (void)object_path; (void)interface_name;
    (void)params; (void)user_data;
    if (!strcmp(method_name, "RequestPinCode"))
        g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", "0000"));
    else if (!strcmp(method_name, "RequestPasskey"))
        g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", 0u));
    else
        g_dbus_method_invocation_return_value(inv, g_variant_new("()"));
}

static const GDBusInterfaceVTable agent_vtable = {
    .method_call = agent_method,
    .get_property = NULL,
    .set_property = NULL,
};

static gboolean pair_timeout_cb(gpointer data)
{
    (void)data;
    g_bt_pair_ok = -1;
    if (g_bt_pair_loop) g_main_loop_quit(g_bt_pair_loop);
    return G_SOURCE_REMOVE;
}

static void pair_done_cb(GObject *src, GAsyncResult *res, gpointer data)
{
    (void)data;
    GError *err = NULL;
    GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (!v) {
        LOG_I("bt", "Pair: %s\n", err ? err->message : "failed");
        if (err) g_error_free(err);
        g_bt_pair_ok = -1;
    } else {
        g_variant_unref(v);
        g_bt_pair_ok = 0;
    }
    if (g_bt_pair_loop) g_main_loop_quit(g_bt_pair_loop);
}

int do_pair(const char *addr)
{
    char *path = device_path_for(addr);
    if (!path) return -1;

    snap_state(BT_STATE_PAIRING);
    g_bt_pair_ok = -1;
    g_bt_pair_loop = g_main_loop_new(g_bt_ctx, FALSE);
    GSource *src = g_timeout_source_new_seconds(35);
    g_source_set_callback(src, pair_timeout_cb, NULL, NULL);
    g_source_attach(src, g_bt_ctx);
    g_bt_pair_source = src; /* one ref is ours, one is held by the context */

    g_dbus_connection_call(g_bt_bus, "org.bluez", path,
                           "org.bluez.Device1", "Pair", NULL, NULL,
                           G_DBUS_CALL_FLAGS_NONE, 30000, NULL,
                           pair_done_cb, NULL);
    g_main_loop_run(g_bt_pair_loop);
    if (g_bt_pair_source) {
        g_source_destroy(g_bt_pair_source);
        g_source_unref(g_bt_pair_source);
        g_bt_pair_source = NULL;
    }
    g_main_loop_unref(g_bt_pair_loop);
    g_bt_pair_loop = NULL;
    free(path);
    return g_bt_pair_ok;
}

int do_connect(const char *addr)
{
    char *path = device_path_for(addr);
    if (!path) return -1;
    snap_state(BT_STATE_CONNECTING);
    GError *err = NULL;
    GVariant *v = call_sync("org.bluez", path, "org.bluez.Device1",
                            "Connect", NULL, NULL, 30000, &err);
    free(path);
    if (!v) {
        snap_error(err ? err->message : "Connect failed");
        if (err) g_error_free(err);
        return -1;
    }
    g_variant_unref(v);
    set_device_trusted(addr);
    pthread_mutex_lock(&g_bt_snap_mu);
    snprintf(g_bt_snap.current, sizeof(g_bt_snap.current), "%s", addr);
    g_bt_snap.state = BT_STATE_CONNECTED;
    pthread_mutex_unlock(&g_bt_snap_mu);
    refresh_snapshot();
    return 0;
}

/* Drop `address` (or the current source peer when NULL) through BlueZ.
 * Receiver mode uses the explicit form: the phone connected to us as an A2DP
 * sink is not necessarily the peer in g_bt_snap.current (a source headphone
 * may be connected at the same time), and leaving receiver mode must tear the
 * incoming link down instead of only stopping our capture thread. */
void do_disconnect(const char *address)
{
    char addr[BT_ADDR_LEN] = {0};
    if (address && address[0]) {
        snprintf(addr, sizeof(addr), "%s", address);
    } else {
        pthread_mutex_lock(&g_bt_snap_mu);
        snprintf(addr, sizeof(addr), "%s", g_bt_snap.current);
        pthread_mutex_unlock(&g_bt_snap_mu);
    }
    if (!addr[0]) return;
    char *path = device_path_for(addr);
    if (!path) return;
    GError *err = NULL;
    GVariant *v = call_sync("org.bluez", path, "org.bluez.Device1",
                            "Disconnect", NULL, NULL, 5000, &err);
    free(path);
    if (!v) {
        LOG_I("bt", "disconnect %s: %s\n", addr,
                err ? err->message : "failed");
        if (err) g_error_free(err);
    } else {
        g_variant_unref(v);
    }
    pthread_mutex_lock(&g_bt_snap_mu);
    if (!strcmp(g_bt_snap.current, addr)) {
        g_bt_snap.current[0] = 0;
        g_bt_snap.state = BT_STATE_READY;
    }
    pthread_mutex_unlock(&g_bt_snap_mu);
}

void *agent_worker(void *arg)
{
    (void)arg;
    g_bt_agent_ctx = g_main_context_new();
    g_main_context_push_thread_default(g_bt_agent_ctx);

    GError *err = NULL;
    gchar *addr = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
    if (!addr) {
        LOG_I("bt", "agent bus address: %s\n", err ? err->message : "failed");
        if (err) g_error_free(err);
        g_bt_agent_rc = -1;
        goto ready;
    }
    g_bt_agent_bus = g_dbus_connection_new_for_address_sync(addr,
                    G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                    G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                    NULL, NULL, &err);
    g_free(addr);
    if (!g_bt_agent_bus) {
        LOG_I("bt", "agent bus connect: %s\n", err ? err->message : "failed");
        if (err) g_error_free(err);
        g_bt_agent_rc = -1;
        goto ready;
    }
    g_dbus_connection_set_exit_on_close(g_bt_agent_bus, FALSE);

    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(agent_xml, &err);
    if (!node) {
        LOG_I("bt", "agent XML: %s\n", err ? err->message : "failed");
        if (err) g_error_free(err);
        g_bt_agent_rc = -1;
        goto ready;
    }
    g_bt_agent_reg = g_dbus_connection_register_object(g_bt_agent_bus, AGENT_PATH,
                    node->interfaces[0], &agent_vtable, NULL, NULL, &err);
    g_dbus_node_info_unref(node);
    if (!g_bt_agent_reg) {
        LOG_I("bt", "agent register: %s\n", err ? err->message : "failed");
        if (err) g_error_free(err);
        g_bt_agent_rc = -1;
        goto ready;
    }

    /* bluetoothd (S40) runs with --background and the player (S90) can reach
     * this point before it has claimed org.bluez.  Failing here used to leave
     * the whole BT backend uninitialized until the user pressed "打开发射"
     * again; logs from 2026-11-02 show RegisterAgent returning ServiceUnknown
     * on such starts.  Wait for the name for up to 10 s instead. */
    GVariant *v = NULL;
    for (int attempt = 0; attempt < 20; attempt++) {
        if (err) { g_error_free(err); err = NULL; }
        v = g_dbus_connection_call_sync(g_bt_agent_bus, "org.bluez",
                        "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent",
                        g_variant_new("(os)", AGENT_PATH, "NoInputNoOutput"),
                        NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &err);
        if (v) break;
        if (!err || !g_error_matches(err, G_DBUS_ERROR,
                                     G_DBUS_ERROR_SERVICE_UNKNOWN))
            break;
        if (attempt == 0)
            LOG_I("bt", "waiting for org.bluez before RegisterAgent\n");
        g_usleep(500000);
    }
    if (!v) {
        LOG_I("bt", "RegisterAgent: %s\n", err ? err->message : "failed");
        if (err) g_error_free(err);
        g_bt_agent_rc = -1;
        goto ready;
    }
    g_variant_unref(v);
    if (err) { g_error_free(err); err = NULL; }
    LOG_I("bt", "agent registered\n");
    v = g_dbus_connection_call_sync(g_bt_agent_bus, "org.bluez", "/org/bluez",
                    "org.bluez.AgentManager1", "RequestDefaultAgent",
                    g_variant_new("(o)", AGENT_PATH), NULL,
                    G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &err);
    if (!v) {
        LOG_I("bt", "RequestDefaultAgent: %s\n",
                err ? err->message : "failed");
        if (err) g_error_free(err);
        /* Not fatal: another default agent may exist. */
    } else {
        g_variant_unref(v);
    }

    g_bt_agent_loop = g_main_loop_new(g_bt_agent_ctx, FALSE);
    g_bt_agent_rc = 0;

ready:
    pthread_mutex_lock(&g_bt_agent_mu);
    g_bt_agent_ready = 1;
    pthread_cond_broadcast(&g_bt_agent_cv);
    pthread_mutex_unlock(&g_bt_agent_mu);

    if (g_bt_agent_rc == 0 && g_bt_agent_loop)
        g_main_loop_run(g_bt_agent_loop);

    if (g_bt_agent_reg) {
        g_dbus_connection_unregister_object(g_bt_agent_bus, g_bt_agent_reg);
        g_bt_agent_reg = 0;
    }
    if (g_bt_agent_bus) g_object_unref(g_bt_agent_bus);
    g_bt_agent_bus = NULL;
    if (g_bt_agent_loop) { g_main_loop_unref(g_bt_agent_loop); g_bt_agent_loop = NULL; }
    if (g_bt_agent_ctx) {
        g_main_context_pop_thread_default(g_bt_agent_ctx);
        g_main_context_unref(g_bt_agent_ctx);
        g_bt_agent_ctx = NULL;
    }
    return NULL;
}

static const char *pick_auto_codec(const char *avail) {
    if (!avail || !avail[0]) return "SBC";
    if (strstr(avail, "LDAC")) return "LDAC";
    if (strstr(avail, "AAC")) return "AAC";
    return "SBC";
}

int bt_backend_set_codec(const char *codec) {
    if (!codec || !codec[0]) return -1;
    BtSnapshot snap;
    bt_backend_snapshot(&snap);
    if (!snap.source_connected || !snap.source_addr[0]) return -1;

    const char *target = !strcmp(codec, "auto")
                             ? pick_auto_codec(snap.available_codecs)
                             : codec;
    if (strcmp(target, "LDAC") && strcmp(target, "AAC") &&
        strcmp(target, "SBC"))
        return -1;
    if (snap.codec[0] && !strcmp(snap.codec, target)) return 0;

    char pcm_path[96];
    snprintf(pcm_path, sizeof(pcm_path), "/org/bluealsa/hci0/dev_");
    char *p = pcm_path + strlen(pcm_path);
    for (const char *a = snap.source_addr; *a; a++)
        *p++ = (*a == ':') ? '_' : (char)toupper((unsigned char)*a);
    strcpy(p, "/a2dpsrc/sink");

    char *const argv[] = {
        (char *)"bluealsa-cli", (char *)"--quiet", (char *)"codec",
        pcm_path, (char *)target, NULL
    };
    int rc = proc_run("/usr/bin/bluealsa-cli", argv, PROC_SPAWN_QUIET);
    LOG_I("bt", "set_codec %s -> %s rc=%d\n", pcm_path, target, rc);
    if (rc == 0) (void)bt_backend_request_refresh();
    return rc == 0 ? 0 : -1;
}
