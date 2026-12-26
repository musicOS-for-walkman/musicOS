// SPDX-License-Identifier: GPL-2.0
/*
 * btctl - minimal BlueZ D-Bus control prototype for musicOS
 *
 * This is a prerequisite/test tool for the player BT backend (ADR-0023).  It
 * talks to org.bluez over the system bus with GDBus, registers a
 * NoInputNoOutput agent for pairing, and prints a simple text state.  It is
 * deliberately not used by the player yet and does not write NVRAM.
 */
#include <gio/gio.h>
#include <glib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#define ADAPTER_PATH "/org/bluez/hci0"
#define AGENT_PATH "/org/musicos/agent"

static GDBusConnection *bus;
static GMainLoop *loop;
static int result;

static const char *agent_xml =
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

static GVariant *call_sync(const char *dest, const char *path,
			   const char *iface, const char *method,
			   GVariant *params, const GVariantType *reply,
			   int timeout_ms, GError **err)
{
	return g_dbus_connection_call_sync(bus, dest, path, iface, method,
					   params, reply,
					   G_DBUS_CALL_FLAGS_NONE,
					   timeout_ms, NULL, err);
}

static GVariant *get_prop(const char *path, const char *iface, const char *name)
{
	GError *err = NULL;
	GVariant *v = call_sync("org.bluez", path,
				"org.freedesktop.DBus.Properties", "Get",
				g_variant_new("(ss)", iface, name),
				G_VARIANT_TYPE("(v)"), 5000, &err);
	if (!v) {
		if (err) g_error_free(err);
		return NULL;
	}
	GVariant *child = g_variant_get_child_value(v, 0);
	GVariant *inner = g_variant_get_variant(child);
	g_variant_unref(child);
	g_variant_unref(v);
	return inner;
}

static gboolean get_bool(const char *path, const char *iface, const char *name)
{
	GVariant *v = get_prop(path, iface, name);
	gboolean b = FALSE;
	if (v) { b = g_variant_get_boolean(v); g_variant_unref(v); }
	return b;
}

static char *get_string(const char *path, const char *iface, const char *name)
{
	GVariant *v = get_prop(path, iface, name);
	char *s = NULL;
	if (v) { s = g_variant_dup_string(v, NULL); g_variant_unref(v); }
	return s;
}

static int set_bool(const char *path, const char *iface, const char *name, gboolean value)
{
	GError *err = NULL;
	GVariant *v = call_sync("org.bluez", path,
				"org.freedesktop.DBus.Properties", "Set",
				g_variant_new("(ssv)", iface, name,
					      g_variant_new_boolean(value)),
				NULL, 5000, &err);
	if (!v) {
		fprintf(stderr, "set %s.%s: %s\n", iface, name,
			err ? err->message : "failed");
		if (err) g_error_free(err);
		return -1;
	}
	g_variant_unref(v);
	return 0;
}

static char *device_path(const char *addr)
{
	char *p = g_malloc0(strlen(ADAPTER_PATH) + 7 + strlen(addr) + 1);
	char *out = p;
	strcpy(out, ADAPTER_PATH "/dev_");
	out += strlen(out);
	for (const char *a = addr; *a; a++) {
		if (*a == ':') *out++ = '_';
		else *out++ = (char)toupper((unsigned char)*a);
	}
	*out = 0;
	return p;
}

static void print_devices(void)
{
	GError *err = NULL;
	GVariant *res = call_sync("org.bluez", "/",
				  "org.freedesktop.DBus.ObjectManager",
				  "GetManagedObjects", NULL,
				  G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
				  5000, &err);
	if (!res) {
		fprintf(stderr, "GetManagedObjects: %s\n",
			err ? err->message : "failed");
		if (err) g_error_free(err);
		return;
	}

	GVariantIter *iter = NULL;
	g_variant_get(res, "(a{oa{sa{sv}}})", &iter);
	const gchar *path;
	GVariant *ifaces;
	while (g_variant_iter_loop(iter, "{&o@a{sa{sv}}}", &path, &ifaces)) {
		GVariant *props = g_variant_lookup_value(ifaces,
					"org.bluez.Device1",
					G_VARIANT_TYPE("a{sv}"));
		if (!props) continue;

		const char *addr = NULL, *name = NULL, *alias = NULL;
		gboolean paired = FALSE, connected = FALSE;
		gint16 rssi = 0;
		g_variant_lookup(props, "Address", "&s", &addr);
		g_variant_lookup(props, "Name", "&s", &name);
		g_variant_lookup(props, "Alias", "&s", &alias);
		g_variant_lookup(props, "Paired", "b", &paired);
		g_variant_lookup(props, "Connected", "b", &connected);
		g_variant_lookup(props, "RSSI", "n", &rssi);
		if (addr)
			printf("%s\t%s\tpaired=%d connected=%d rssi=%d\n",
			       addr, name ? name : (alias ? alias : "?"),
			       paired, connected, rssi);
		g_variant_unref(props);
	}
	g_variant_iter_free(iter);
	g_variant_unref(res);
}

static void print_status(void)
{
	char *addr = get_string(ADAPTER_PATH, "org.bluez.Adapter1", "Address");
	char *name = get_string(ADAPTER_PATH, "org.bluez.Adapter1", "Alias");
	printf("adapter %s name=%s powered=%d pairable=%d discovering=%d\n",
	       addr ? addr : "?", name ? name : "?",
	       get_bool(ADAPTER_PATH, "org.bluez.Adapter1", "Powered"),
	       get_bool(ADAPTER_PATH, "org.bluez.Adapter1", "Pairable"),
	       get_bool(ADAPTER_PATH, "org.bluez.Adapter1", "Discovering"));
	g_free(addr); g_free(name);
	print_devices();
}

static guint pair_timeout_id;

static gboolean pair_timeout(gpointer data)
{
	(void)data;
	fprintf(stderr, "Pair: timeout\n");
	result = 1;
	pair_timeout_id = 0;
	if (loop) g_main_loop_quit(loop);
	return G_SOURCE_REMOVE;
}

static void pair_done(GObject *src, GAsyncResult *res, gpointer data);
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

static gboolean quit_cb(gpointer data)
{
	(void)data;
	g_main_loop_quit(loop);
	return G_SOURCE_REMOVE;
}

static int cmd_scan(int seconds)
{
	GError *err = NULL;
	GVariant *v;

	set_bool(ADAPTER_PATH, "org.bluez.Adapter1", "Pairable", TRUE);
	set_bool(ADAPTER_PATH, "org.bluez.Adapter1", "Discoverable", TRUE);
	v = call_sync("org.bluez", ADAPTER_PATH, "org.bluez.Adapter1",
		      "StartDiscovery", NULL, NULL, 5000, &err);
	if (!v) {
		fprintf(stderr, "StartDiscovery: %s\n", err ? err->message : "failed");
		if (err) g_error_free(err);
		return 1;
	}
	g_variant_unref(v);
	g_timeout_add_seconds((guint)seconds, quit_cb, NULL);
	g_main_loop_run(loop);
	call_sync("org.bluez", ADAPTER_PATH, "org.bluez.Adapter1",
		  "StopDiscovery", NULL, NULL, 5000, NULL);
	print_devices();
	return 0;
}

static void pair_done(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	if (pair_timeout_id) {
		g_source_remove(pair_timeout_id);
		pair_timeout_id = 0;
	}
	GError *err = NULL;
	GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (!v) {
		fprintf(stderr, "Pair: %s\n", err ? err->message : "failed");
		if (err) g_error_free(err);
		result = 1;
	} else {
		printf("Pair: ok\n");
		g_variant_unref(v);
	}
	if (loop) g_main_loop_quit(loop);
}

static int pair_or_connect(const char *addr, gboolean do_pair)
{
	char *path = device_path(addr);
	GError *err = NULL;
	GVariant *v;
	int rc = 0;
	guint agent_reg = 0;

	if (do_pair) {
		GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(agent_xml, &err);
		if (!node) {
			fprintf(stderr, "agent XML: %s\n", err ? err->message : "failed");
			g_free(path);
			return 1;
		}
		agent_reg = g_dbus_connection_register_object(bus, AGENT_PATH,
					node->interfaces[0], &agent_vtable,
					NULL, NULL, &err);
		if (!agent_reg) {
			fprintf(stderr, "register agent: %s\n", err ? err->message : "failed");
			if (err) g_error_free(err);
			g_dbus_node_info_unref(node);
			g_free(path);
			return 1;
		}
		v = call_sync("org.bluez", "/org/bluez",
			      "org.bluez.AgentManager1", "RegisterAgent",
			      g_variant_new("(os)", AGENT_PATH, "NoInputNoOutput"),
			      NULL, 5000, &err);
		if (!v) {
			fprintf(stderr, "RegisterAgent: %s\n", err ? err->message : "failed");
			if (err) g_error_free(err);
			rc = 1;
			goto done;
		}
		g_variant_unref(v);
		call_sync("org.bluez", "/org/bluez",
			  "org.bluez.AgentManager1", "RequestDefaultAgent",
			  g_variant_new("(o)", AGENT_PATH), NULL, 5000, NULL);

		g_dbus_connection_call(bus, "org.bluez", path,
				       "org.bluez.Device1", "Pair", NULL, NULL,
				       G_DBUS_CALL_FLAGS_NONE, 30000, NULL,
				       pair_done, NULL);
		pair_timeout_id = g_timeout_add_seconds(30, pair_timeout, NULL);
		g_main_loop_run(loop);
		if (result) { rc = result; goto done; }
	}

	v = call_sync("org.bluez", path, "org.bluez.Device1",
		      "Connect", NULL, NULL, 30000, &err);
	if (!v) {
		fprintf(stderr, "Connect: %s\n", err ? err->message : "failed");
		if (err) g_error_free(err);
		rc = 1;
	} else {
		printf("Connect: ok\n");
		g_variant_unref(v);
	}
done:
	if (agent_reg)
		g_dbus_connection_unregister_object(bus, agent_reg);
	g_free(path);
	return rc;
}

static int cmd_disconnect(const char *addr)
{
	char *path = device_path(addr);
	GError *err = NULL;
	GVariant *v = call_sync("org.bluez", path, "org.bluez.Device1",
				"Disconnect", NULL, NULL, 5000, &err);
	if (!v) {
		fprintf(stderr, "Disconnect: %s\n", err ? err->message : "failed");
		if (err) g_error_free(err);
		g_free(path);
		return 1;
	}
	g_variant_unref(v);
	printf("Disconnect: ok\n");
	g_free(path);
	return 0;
}

static void usage(const char *argv0)
{
	printf("usage: %s status|scan [sec]|pair ADDR|connect ADDR|disconnect ADDR\n", argv0);
}

int main(int argc, char **argv)
{
	GError *err = NULL;

	bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
	if (!bus) {
		fprintf(stderr, "system bus: %s\n", err ? err->message : "failed");
		return 1;
	}
	loop = g_main_loop_new(NULL, FALSE);

	int rc = 1;
	if (argc < 2) { usage(argv[0]); goto out; }
	if (!strcmp(argv[1], "status")) {
		print_status(); rc = 0;
	} else if (!strcmp(argv[1], "scan")) {
		rc = cmd_scan(argc > 2 ? atoi(argv[2]) : 10);
	} else if (!strcmp(argv[1], "pair") && argc > 2) {
		rc = pair_or_connect(argv[2], TRUE);
	} else if (!strcmp(argv[1], "connect") && argc > 2) {
		rc = pair_or_connect(argv[2], FALSE);
	} else if (!strcmp(argv[1], "disconnect") && argc > 2) {
		rc = cmd_disconnect(argv[2]);
	} else {
		usage(argv[0]);
	}
out:
	if (loop) g_main_loop_unref(loop);
	if (bus) g_object_unref(bus);
	return rc;
}
