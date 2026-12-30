/* bt_snapshot.c - reading BlueZ state into BtSnapshot: properties, codec
 * negotiation, device list.
 */

#include "daemon/bt/private.h"
#include "shared/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>

void snap_state(BtState state)
{
    pthread_mutex_lock(&g_bt_snap_mu);
    g_bt_snap.state = state;
    pthread_mutex_unlock(&g_bt_snap_mu);
}

void snap_error(const char *msg)
{
    pthread_mutex_lock(&g_bt_snap_mu);
    g_bt_snap.state = BT_STATE_ERROR;
    snprintf(g_bt_snap.error, sizeof(g_bt_snap.error), "%s", msg ? msg : "unknown error");
    pthread_mutex_unlock(&g_bt_snap_mu);
}

void snap_clear_error(void)
{
    pthread_mutex_lock(&g_bt_snap_mu);
    g_bt_snap.error[0] = 0;
    pthread_mutex_unlock(&g_bt_snap_mu);
}

void bt_backend_snapshot(BtSnapshot *out)
{
    if (!out) return;
    pthread_mutex_lock(&g_bt_snap_mu);
    *out = g_bt_snap;
    pthread_mutex_unlock(&g_bt_snap_mu);
}

GVariant *call_sync(const char *dest, const char *path,
                           const char *iface, const char *method,
                           GVariant *params, const GVariantType *reply,
                           int timeout_ms, GError **err)
{
    return g_dbus_connection_call_sync(g_bt_bus, dest, path, iface, method,
                                       params, reply, G_DBUS_CALL_FLAGS_NONE,
                                       timeout_ms, NULL, err);
}

int set_u32_prop(const char *iface, const char *name, guint32 value)
{
    GError *err = NULL;
    GVariant *v = call_sync("org.bluez", ADAPTER_PATH,
                            "org.freedesktop.DBus.Properties", "Set",
                            g_variant_new("(ssv)", iface, name,
                                          g_variant_new_uint32(value)),
                            NULL, 5000, &err);
    if (!v) {
        LOG_I("bt", "set %s: %s\n", name, err ? err->message : "failed");
        if (err) g_error_free(err);
        return -1;
    }
    g_variant_unref(v);
    return 0;
}

int set_bool_prop(const char *iface, const char *name, gboolean value)
{
    GError *err = NULL;
    GVariant *v = call_sync("org.bluez", ADAPTER_PATH,
                            "org.freedesktop.DBus.Properties", "Set",
                            g_variant_new("(ssv)", iface, name,
                                          g_variant_new_boolean(value)),
                            NULL, 5000, &err);
    if (!v) {
        LOG_I("bt", "set %s: %s\n", name, err ? err->message : "failed");
        if (err) g_error_free(err);
        return -1;
    }
    g_variant_unref(v);
    return 0;
}

int set_string_prop(const char *iface, const char *name, const char *value)
{
    GError *err = NULL;
    GVariant *v = call_sync("org.bluez", ADAPTER_PATH,
                            "org.freedesktop.DBus.Properties", "Set",
                            g_variant_new("(ssv)", iface, name,
                                          g_variant_new_string(value ? value : "")),
                            NULL, 5000, &err);
    if (!v) {
        LOG_I("bt", "set %s: %s\n", name, err ? err->message : "failed");
        if (err) g_error_free(err);
        return -1;
    }
    g_variant_unref(v);
    return 0;
}

char *device_path_for(const char *addr);

int set_device_trusted(const char *addr)
{
    char *path = device_path_for(addr);
    if (!path) return -1;
    GError *err = NULL;
    GVariant *v = call_sync("org.bluez", path,
                            "org.freedesktop.DBus.Properties", "Set",
                            g_variant_new("(ssv)", "org.bluez.Device1", "Trusted",
                                          g_variant_new_boolean(TRUE)),
                            NULL, 5000, &err);
    free(path);
    if (!v) {
        LOG_I("bt", "set Trusted: %s\n", err ? err->message : "failed");
        if (err) g_error_free(err);
        return -1;
    }
    g_variant_unref(v);
    return 0;
}

char *device_path_for(const char *addr)
{
    size_t n = strlen(ADAPTER_PATH) + 6 + strlen(addr) + 1;
    char *p = calloc(1, n);
    if (!p) return NULL;
    char *o = p;
    o += sprintf(o, ADAPTER_PATH "/dev_");
    for (const char *a = addr; *a; a++) {
        if (*a == ':') *o++ = '_';
        else *o++ = (char)toupper((unsigned char)*a);
    }
    *o = 0;
    return p;
}

static int query_codec_for(BtSnapshot *s, const char *addr)
{
    if (!addr || !addr[0]) return 0;
    char path[96];
    snprintf(path, sizeof(path), "/org/bluealsa/hci0/dev_");
    char *p = path + strlen(path);
    for (const char *a = addr; *a; a++) {
        if (*a == ':') *p++ = '_';
        else *p++ = (char)toupper((unsigned char)*a);
    }
    strcpy(p, "/a2dpsrc/sink");

    GError *err = NULL;
    GVariant *v = call_sync("org.bluealsa", path,
                            "org.freedesktop.DBus.Properties", "GetAll",
                            g_variant_new("(s)", "org.bluealsa.PCM1"),
                            G_VARIANT_TYPE("(a{sv})"), 1000, &err);
    if (!v) {
        if (err) g_error_free(err);
        return 0;
    }
    GVariant *dict = g_variant_get_child_value(v, 0);
    const char *codec = NULL;
    guint32 rate = 0;
    guint16 delay = 0;
    guint16 volume = 0;
    g_variant_lookup(dict, "Codec", "&s", &codec);
    g_variant_lookup(dict, "Sampling", "u", &rate);
    g_variant_lookup(dict, "Delay", "q", &delay);
    if (g_variant_lookup(dict, "Volume", "q", &volume)) {
        /* packed: high byte ch1 (bit7 mute, low 7 bits level), low byte ch2 */
        int ch1 = (volume >> 8) & 0xFF;
        s->volume = (ch1 & 0x80) ? 0 : (ch1 & 0x7F);
        s->volume_valid = 1;
    }
    snprintf(s->codec, sizeof(s->codec), "%s", codec ? codec : "SBC");
    s->available_codecs[0] = 0;
    {
        GVariant *codecs_v = g_variant_lookup_value(dict, "Codecs",
                                                    G_VARIANT_TYPE_STRING_ARRAY);
        if (codecs_v) {
            size_t pos = 0;
            GVariantIter iter;
            const gchar *cname = NULL;
            g_variant_iter_init(&iter, codecs_v);
            while (g_variant_iter_next(&iter, "&s", &cname)) {
                if (!cname || !cname[0]) continue;
                int n = snprintf(s->available_codecs + pos,
                                 sizeof(s->available_codecs) - pos,
                                 "%s%s", pos ? "," : "", cname);
                if (n <= 0 || (size_t)n >= sizeof(s->available_codecs) - pos)
                    break;
                pos += (size_t)n;
            }
            g_variant_unref(codecs_v);
        }
    }
    s->sample_rate = (int)rate;
    s->delay_ms = delay / 10;
    snprintf(s->source_addr, sizeof(s->source_addr), "%s", addr);
    s->source_connected = 1;
    g_variant_unref(dict);
    g_variant_unref(v);
    return 1;
}

void refresh_codec(BtSnapshot *s)
{
    s->source_connected = 0;
    s->source_addr[0] = 0;
    s->volume_valid = 0;

    /* Pick the peer that actually owns the A2DP-source PCM, not the last
     * connected Device1 object.  A phone connected for the sink page and a
     * headphone connected for playback can coexist; iterating only `current`
     * made the result depend on D-Bus enumeration order. */
    for (int i = 0; i < s->device_count; i++) {
        if (!s->devices[i].connected) continue;
        if (query_codec_for(s, s->devices[i].address)) return;
    }
    if (s->current[0] && query_codec_for(s, s->current)) return;

    snprintf(s->codec, sizeof(s->codec), "%s", "SBC");
    s->available_codecs[0] = 0;
    s->sample_rate = 44100;
    s->delay_ms = 0;
}

/* BlueALSA exposes each open transport as an org.bluealsa.PCM1 object:
 *   /org/bluealsa/hci0/dev_XX_.../a2dpsrc/sink   (A2DP source, playback)
 *   /org/bluealsa/hci0/dev_XX_.../a2dpsnk/source (A2DP sink, capture)
 * The sink page needs the address, codec, rate and BlueALSA's own delay for
 * the receiving transport; there is at most one active sink in this product. */
static void addr_from_pcm_path(const char *path, char *out, size_t n) {
    const char *p = strstr(path, "/dev_");
    if (!p || n == 0) return;
    p += 5;
    size_t k = 0;
    while (*p && *p != '/' && k + 1 < n) {
        out[k++] = (*p == '_') ? ':' : *p;
        p++;
    }
    out[k] = 0;
}

void refresh_sink(BtSnapshot *s)
{
    s->sink_connected = 0;
    s->sink_running = 0;
    s->sink_addr[0] = 0;
    s->sink_codec[0] = 0;
    s->sink_rate = 0;
    s->sink_delay_ms = 0;
    s->sink_volume = 0;
    s->sink_volume_valid = 0;
    s->sink_soft_volume = 0;
    s->sink_soft_volume_valid = 0;

    GError *err = NULL;
    /* BlueALSA exports its object manager at /org/bluealsa (not "/" like
     * BlueZ); PCM objects live below it, e.g.
     * /org/bluealsa/hci0/dev_AC_12_2F_00_11_01/a2dpsnk/source */
    GVariant *res = call_sync("org.bluealsa", "/org/bluealsa",
                              "org.freedesktop.DBus.ObjectManager",
                              "GetManagedObjects", NULL,
                              G_VARIANT_TYPE("(a{oa{sa{sv}}})"), 1500, &err);
    if (!res) {
        if (err) g_error_free(err);
        return;
    }

    GVariantIter *iter = NULL;
    g_variant_get(res, "(a{oa{sa{sv}}})", &iter);
    const gchar *path;
    GVariant *ifaces;
    while (g_variant_iter_loop(iter, "{&o@a{sa{sv}}}", &path, &ifaces)) {
        if (!strstr(path, "/a2dpsnk/source")) continue;
        GVariant *pp = g_variant_lookup_value(ifaces, "org.bluealsa.PCM1",
                                              G_VARIANT_TYPE("a{sv}"));
        if (!pp) continue;
        const char *codec = NULL;
        guint32 rate = 0;
        guint16 delay = 0;
        guint16 volume = 0;
        gboolean running = FALSE;
        gboolean soft_volume = FALSE;
        g_variant_lookup(pp, "Codec", "&s", &codec);
        g_variant_lookup(pp, "Sampling", "u", &rate);
        g_variant_lookup(pp, "Delay", "q", &delay);
        g_variant_lookup(pp, "Running", "b", &running);
        if (g_variant_lookup(pp, "Volume", "q", &volume)) {
            /* Same packing as the source direction: high byte ch1 (bit7 mute,
             * low 7 bits level), low byte ch2.  This is the remote's AVRCP
             * absolute volume, i.e. the level the phone thinks we play at. */
            int ch1 = (volume >> 8) & 0xFF;
            s->sink_volume = (ch1 & 0x80) ? 0 : (ch1 & 0x7F);
            s->sink_volume_valid = 1;
        }
        if (g_variant_lookup(pp, "SoftVolume", "b", &soft_volume)) {
            s->sink_soft_volume = soft_volume ? 1 : 0;
            s->sink_soft_volume_valid = 1;
        }
        addr_from_pcm_path(path, s->sink_addr, sizeof(s->sink_addr));
        snprintf(s->sink_codec, sizeof(s->sink_codec), "%s", codec ? codec : "SBC");
        s->sink_rate = (int)rate;
        s->sink_delay_ms = delay / 10;
        s->sink_running = running;
        s->sink_connected = 1;
        g_variant_unref(pp);
        break;
    }
    g_variant_iter_free(iter);
    g_variant_unref(res);
}

/* While we receive A2DP from a phone/PC, BlueZ's AVRCP controller may expose
 * the remote player as /org/bluez/hciN/dev_XX/playerN with
 * org.bluez.MediaPlayer1 (Status, Position, Track{Title,Artist,Album,Duration}).
 * These objects are registered directly on the bus, not through the object
 * manager, so ask for player0..3 explicitly.  Absence is normal (phones that do
 * not implement AVRCP TG, or a role where BlueZ is the target). */
void refresh_sink_player(BtSnapshot *s)
{
    s->sink_title[0] = 0;
    s->sink_artist[0] = 0;
    s->sink_album[0] = 0;
    s->sink_player_status[0] = 0;
    s->sink_position_ms = 0;
    s->sink_duration_ms = 0;
    if (!s->sink_connected || !s->sink_addr[0]) return;

    char *base = device_path_for(s->sink_addr);
    if (!base) return;

    for (int id = 0; id < 4; id++) {
        char path[128];
        snprintf(path, sizeof(path), "%s/player%d", base, id);
        GError *err = NULL;
        GVariant *v = call_sync("org.bluez", path,
                                "org.freedesktop.DBus.Properties", "GetAll",
                                g_variant_new("(s)", "org.bluez.MediaPlayer1"),
                                G_VARIANT_TYPE("(a{sv})"), 800, &err);
        if (!v) {
            if (err) g_error_free(err);
            continue;
        }
        GVariant *dict = g_variant_get_child_value(v, 0);
        const char *status = NULL;
        guint32 pos = 0;
        if (g_variant_lookup(dict, "Status", "&s", &status) && status)
            snprintf(s->sink_player_status, sizeof(s->sink_player_status),
                     "%s", status);
        if (g_variant_lookup(dict, "Position", "u", &pos))
            s->sink_position_ms = (int)pos;

        GVariant *track = g_variant_lookup_value(dict, "Track",
                                                 G_VARIANT_TYPE("a{sv}"));
        if (track) {
            const char *str = NULL;
            guint32 dur = 0;
            if (g_variant_lookup(track, "Title", "&s", &str) && str)
                snprintf(s->sink_title, sizeof(s->sink_title), "%s", str);
            if (g_variant_lookup(track, "Artist", "&s", &str) && str)
                snprintf(s->sink_artist, sizeof(s->sink_artist), "%s", str);
            if (g_variant_lookup(track, "Album", "&s", &str) && str)
                snprintf(s->sink_album, sizeof(s->sink_album), "%s", str);
            if (g_variant_lookup(track, "Duration", "u", &dur))
                s->sink_duration_ms = (int)dur;
            g_variant_unref(track);
        }
        g_variant_unref(dict);
        g_variant_unref(v);
        break; /* player0 exists; even an empty one means no other id to read */
    }
    free(base);
}

static int bt_device_cmp(const void *pa, const void *pb)
{
    const BtDevice *a = (const BtDevice *)pa;
    const BtDevice *b = (const BtDevice *)pb;
    if (a->connected != b->connected) return b->connected - a->connected;
    if (a->paired != b->paired) return b->paired - a->paired;
    if (!a->paired) {
        int a_has = a->rssi != 0;
        int b_has = b->rssi != 0;
        if (a_has != b_has) return b_has - a_has;
        if (a->rssi != b->rssi) return b->rssi - a->rssi;
    }
    int nc = strcasecmp(a->name, b->name);
    if (nc != 0) return nc;
    return strcmp(a->address, b->address);
}

void refresh_snapshot(void)
{
    GError *err = NULL;
    GVariant *res = call_sync("org.bluez", "/",
                              "org.freedesktop.DBus.ObjectManager",
                              "GetManagedObjects", NULL,
                              G_VARIANT_TYPE("(a{oa{sa{sv}}})"),
                              5000, &err);
    if (!res) {
        snap_error(err ? err->message : "GetManagedObjects failed");
        if (err) g_error_free(err);
        return;
    }

    BtSnapshot s;
    memset(&s, 0, sizeof(s));
    s.state = BT_STATE_READY;
    snprintf(s.adapter, sizeof(s.adapter), "%s", "??:??:??:??:??:??");
    snprintf(s.adapter_name, sizeof(s.adapter_name), "%s", "musicOS");

    GVariantIter *iter = NULL;
    g_variant_get(res, "(a{oa{sa{sv}}})", &iter);
    const gchar *path;
    GVariant *ifaces;
    while (g_variant_iter_loop(iter, "{&o@a{sa{sv}}}", &path, &ifaces)) {
        GVariant *ap = g_variant_lookup_value(ifaces, "org.bluez.Adapter1",
                                              G_VARIANT_TYPE("a{sv}"));
        if (ap) {
            const char *addr = NULL, *alias = NULL;
            gboolean powered = FALSE, pairable = FALSE, discovering = FALSE;
            gboolean discoverable = FALSE;
            g_variant_lookup(ap, "Address", "&s", &addr);
            g_variant_lookup(ap, "Alias", "&s", &alias);
            g_variant_lookup(ap, "Powered", "b", &powered);
            g_variant_lookup(ap, "Pairable", "b", &pairable);
            g_variant_lookup(ap, "Discovering", "b", &discovering);
            g_variant_lookup(ap, "Discoverable", "b", &discoverable);
            if (addr) snprintf(s.adapter, sizeof(s.adapter), "%s", addr);
            if (alias) snprintf(s.adapter_name, sizeof(s.adapter_name), "%s", alias);
            s.powered = powered;
            s.pairable = pairable;
            s.discoverable = discoverable;
            s.discovering = discovering;
            g_variant_unref(ap);
        }

        GVariant *dp = g_variant_lookup_value(ifaces, "org.bluez.Device1",
                                              G_VARIANT_TYPE("a{sv}"));
        if (!dp) continue;
        const char *addr = NULL, *name = NULL, *alias = NULL;
        gboolean paired = FALSE, connected = FALSE;
        gint16 rssi = 0;
        g_variant_lookup(dp, "Address", "&s", &addr);
        g_variant_lookup(dp, "Name", "&s", &name);
        g_variant_lookup(dp, "Alias", "&s", &alias);
        g_variant_lookup(dp, "Paired", "b", &paired);
        g_variant_lookup(dp, "Connected", "b", &connected);
        g_variant_lookup(dp, "RSSI", "n", &rssi);
        if (addr) {
            BtDevice cand;
            memset(&cand, 0, sizeof(cand));
            snprintf(cand.address, sizeof(cand.address), "%s", addr);
            snprintf(cand.name, sizeof(cand.name), "%s",
                     name ? name : (alias ? alias : addr));
            cand.paired = paired;
            cand.connected = connected;
            cand.rssi = rssi;
            {
                GVariant *uuids_v = g_variant_lookup_value(
                    dp, "UUIDs", G_VARIANT_TYPE_STRING_ARRAY);
                if (uuids_v) {
                    GVariantIter uiter;
                    const gchar *u = NULL;
                    g_variant_iter_init(&uiter, uuids_v);
                    while (g_variant_iter_next(&uiter, "&s", &u)) {
                        if (!u || !u[0]) continue;
                        if (!strcasecmp(u, "0000110b-0000-1000-8000-00805f9b34fb"))
                            cand.a2dp_sink = 1;
                        else if (!strcasecmp(u, "0000110a-0000-1000-8000-00805f9b34fb"))
                            cand.a2dp_source = 1;
                    }
                    g_variant_unref(uuids_v);
                }
            }

            if (s.device_count < BT_MAX_DEVICES) {
                s.devices[s.device_count++] = cand;
            } else {
                int worst = 0;
                for (int i = 1; i < s.device_count; i++) {
                    if (bt_device_cmp(&s.devices[i], &s.devices[worst]) > 0)
                        worst = i;
                }
                if (bt_device_cmp(&cand, &s.devices[worst]) < 0)
                    s.devices[worst] = cand;
            }
        }
        g_variant_unref(dp);
    }
    g_variant_iter_free(iter);
    g_variant_unref(res);

    if (s.device_count > 1)
        qsort(s.devices, (size_t)s.device_count, sizeof(s.devices[0]),
              bt_device_cmp);

    /* Classify A2DP source and sink transports independently: a phone linked
     * only as an A2DP sink peer must not populate s.current or mark the
     * transmitter state as BT_STATE_CONNECTED. */
    refresh_codec(&s);
    if (s.source_connected && s.source_addr[0]) {
        snprintf(s.current, sizeof(s.current), "%s", s.source_addr);
        s.state = BT_STATE_CONNECTED;
    } else {
        s.current[0] = 0;
        s.state = BT_STATE_READY;
    }
    refresh_sink(&s);
    refresh_sink_player(&s);

    pthread_mutex_lock(&g_bt_snap_mu);
    if (!s.source_connected && g_bt_snap.error[0])
        snprintf(s.error, sizeof(s.error), "%s", g_bt_snap.error);
    g_bt_snap = s;
    pthread_mutex_unlock(&g_bt_snap_mu);
}
