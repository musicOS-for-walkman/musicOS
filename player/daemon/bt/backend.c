/* bt_backend.c - the command queue, the worker, and the public API.
 *
 * Every request is queued and answered through BtSnapshot; callers never
 * touch D-Bus directly.
 */

#include "daemon/bt/private.h"
#include "shared/log.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* The MTK controller comes up with a chip-default public address
 * (00:00:46:85:90:01), identical on every unit.  Sony stores the real
 * per-device address in /data/BT_Addr; without programming it a phone that
 * already knows another musicOS unit (ZX300A) treats this one as the same
 * device and hides it from the "new devices" list (2026-11-02, WM1A).
 *
 * 0xfc1a is the vendor command Sony's libbtdrv and upstream btusb's
 * set_bdaddr handler use.  A controller reset (BT power cycle, firmware
 * recovery, suspend/resume) restores the default one; a small monitor
 * re-reads Read_BD_Addr and re-applies it, so the address cannot stay stale
 * after the initial programming.
 */
#define BT_VS_MTK_WRITE_BD_ADDR 0xfc1a
#define BT_OP_READ_BD_ADDR      0x1009

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#define BT_BTPROTO_HCI 1
#define BT_HCI_CHANNEL_RAW 0
#define BT_HCI_COMMAND_PKT 0x01
#define BT_HCI_EVENT_PKT 0x04
#define BT_EV_COMMAND_COMPLETE 0x0e

struct bt_sockaddr_hci {
    sa_family_t hci_family;
    unsigned short hci_dev;
    unsigned short hci_channel;
};

/* A raw HCI socket starts with an empty event filter: without this,
 * Command Complete events are never delivered to us (hcitool sets the same
 * filter). */
#define BT_SOL_HCI 0
#define BT_HCI_FILTER 2
struct bt_hci_filter {
    unsigned long type_mask;
    unsigned long event_mask[2];
    unsigned short opcode;
};

/* Serializes the raw HCI commands between the worker and the address
 * monitor, and protects g_addr_stop. */
static pthread_mutex_t g_addr_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_addr_thread;
static int g_addr_started, g_addr_stop;

static unsigned char g_desired_addr[6];
static int g_desired_addr_state;   /* 0 = unknown, 1 = valid, -1 = unusable */
static int g_alias_applied;

/* Send one HCI command and wait for its Command Complete.  Returns 0 only
 * when the controller reported success. */
static int hci_cmd(unsigned short opcode, const unsigned char *param, int plen,
                   unsigned char *reply, int reply_max, int timeout_ms)
{
    if (plen < 0 || plen > 255) return -1;

    int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, BT_BTPROTO_HCI);
    if (fd < 0) return -1;

    struct bt_sockaddr_hci sa = {
        .hci_family = AF_BLUETOOTH,
        .hci_dev = 0,
        .hci_channel = BT_HCI_CHANNEL_RAW,
    };
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        return -1;
    }

    struct bt_hci_filter flt;
    memset(&flt, 0, sizeof(flt));
    flt.type_mask = 1UL << BT_HCI_EVENT_PKT;
    flt.event_mask[0] = 0xffffffffUL;
    flt.event_mask[1] = 0xffffffffUL;
    if (setsockopt(fd, BT_SOL_HCI, BT_HCI_FILTER, &flt, sizeof(flt)) < 0) {
        close(fd);
        return -1;
    }

    /* Raw HCI socket packets start with the packet type byte. */
    unsigned char pkt[4 + 255];
    pkt[0] = BT_HCI_COMMAND_PKT;
    pkt[1] = (unsigned char)(opcode & 0xff);
    pkt[2] = (unsigned char)(opcode >> 8);
    pkt[3] = (unsigned char)plen;
    if (plen) memcpy(pkt + 4, param, (size_t)plen);

    ssize_t n = write(fd, pkt, (size_t)(4 + plen));
    if (n != 4 + plen) {
        close(fd);
        return -1;
    }

    struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    int rc = -1;
    for (;;) {
        unsigned char ev[260];
        ssize_t en = recv(fd, ev, sizeof(ev), 0);
        /* This kernel's raw HCI sockets deliver the packet type as the first
         * byte (hcitool relies on it too): [04][event][plen][params...]. */
        if (en < 7) break;
        if (ev[0] != BT_HCI_EVENT_PKT) continue;
        if (ev[1] != BT_EV_COMMAND_COMPLETE) continue;
        unsigned short op = (unsigned short)(ev[4] | (ev[5] << 8));
        if (op != opcode) continue;
        int status = ev[6];
        if (status != 0) break;
        int len = (int)en - 7;
        if (len > reply_max) len = reply_max;
        if (reply && len > 0) memcpy(reply, ev + 7, (size_t)len);
        rc = 0;
        break;
    }
    close(fd);
    return rc;
}

static int read_sony_bd_addr(unsigned char addr_le[6])
{
    if (g_desired_addr_state) {
        if (g_desired_addr_state != 1) return -1;
        memcpy(addr_le, g_desired_addr, 6);
        return 0;
    }

    /* musicOS mounts Sony's p28 (usrdata) read-only at /run/p28: its /data is
     * a loop-mounted data.ext4, so the stock /data/BT_Addr path does not
     * exist here.  Keep /data as a fallback for stock-root layouts. */
    static const char *paths[] = { "/run/p28/BT_Addr", "/data/BT_Addr" };
    FILE *f = NULL;
    const char *path = NULL;
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        f = fopen(paths[i], "rbe");
        if (f) { path = paths[i]; break; }
    }
    if (!f) {
        /* p28 may not be mounted yet; stay "unknown" so the 2 s monitor
         * retries instead of giving up for this boot. */
        static int logged;
        if (!logged) {
            LOG_I("bt", "no BT_Addr (looked under /run/p28 and /data); "
                            "keeping the controller address\n");
            logged = 1;
        }
        return -1;
    }
    unsigned char raw[6];
    size_t n = fread(raw, 1, sizeof(raw), f);
    fclose(f);
    if (n != sizeof(raw) ||
        (raw[0] == 0x00 && raw[1] == 0x00 && raw[2] == 0x00) ||
        (raw[0] == 0xff && raw[1] == 0xff && raw[2] == 0xff)) {
        LOG_I("bt", "%s is not usable; keeping %02X:%02X:%02X...\n",
                path, raw[0], raw[1], raw[2]);
        g_desired_addr_state = -1;
        return -1;
    }
    /* The file is MSB-first; HCI wants bdaddr_t little-endian.  The first
     * three bytes are the WNC OUI (8C:57:9B on WM1A, E0:37:BF on ZX300A),
     * which confirms the order. */
    for (int i = 0; i < 6; i++) addr_le[i] = raw[5 - i];
    memcpy(g_desired_addr, addr_le, 6);
    g_desired_addr_state = 1;
    return 0;
}

static void fmt_bdaddr(const unsigned char le[6], char out[18])
{
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
             le[5], le[4], le[3], le[2], le[1], le[0]);
}

/* Verify the controller's current address and program it when it differs
 * from /data/BT_Addr.  Safe to call while connected: when the address is
 * already correct no HCI write happens. */
static void bt_apply_public_address(void)
{
    pthread_mutex_lock(&g_addr_mu);
    BtSnapshot s;
    bt_backend_snapshot(&s);
    if (!s.powered) goto out;

    unsigned char want[6];
    if (read_sony_bd_addr(want) != 0) goto out;

    unsigned char have[6];
    if (hci_cmd(BT_OP_READ_BD_ADDR, NULL, 0, have, 6, 800) != 0) {
        /* The controller is not answering yet (boot/setup or a transient
         * reset).  Do not write blindly: a vendor command during a partial
         * init can corrupt the address.  The monitor retries every 2 s. */
        static int logged;
        if (!logged) {
            LOG_I("bt", "controller not ready for Read_BD_Addr; "
                            "will retry\n");
            logged = 1;
        }
        goto out;
    }
    if (!memcmp(have, want, 6)) goto out;

    if (hci_cmd(BT_VS_MTK_WRITE_BD_ADDR, want, 6, NULL, 0, 1000) == 0) {
        char want_s[18], have_s[18];
        fmt_bdaddr(want, want_s);
        fmt_bdaddr(have, have_s);
        LOG_I("bt", "public address %s (controller had %s, BlueZ cached %s)\n",
                want_s, have_s, s.adapter);
    } else {
        LOG_I("bt", "set public address failed (errno %d)\n", errno);
    }
out:
    pthread_mutex_unlock(&g_addr_mu);
}

/* Re-check after every controller reset: the reset restores the chip-default
 * address, and no user action may happen for a while (e.g. the phone is
 * already scanning).  Runs on its own thread, never on the UI thread. */
static void *addr_worker(void *arg)
{
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_addr_mu);
        int stop = g_addr_stop;
        pthread_mutex_unlock(&g_addr_mu);
        if (stop) break;

        bt_apply_public_address();

        for (int i = 0; i < 20; i++) {
            usleep(100000);
            pthread_mutex_lock(&g_addr_mu);
            stop = g_addr_stop;
            pthread_mutex_unlock(&g_addr_mu);
            if (stop) break;
        }
    }
    return NULL;
}

/* The advertised name must distinguish units: a phone that knows the ZX300A
 * should also show "musicOS - WM1A" for this one.  BlueZ's Alias is what gets
 * written to the controller as the local name; board is in musicos-release. */
static void bt_apply_alias(void)
{
    if (g_alias_applied) return;

    BtSnapshot s;
    bt_backend_snapshot(&s);
    if (!s.powered) return;

    char alias[64] = "musicOS";
    FILE *f = fopen("/etc/musicos-release", "re");
    if (f) {
        char line[160];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "board=", 6) != 0) continue;
            if (strstr(line, "WM1A")) snprintf(alias, sizeof(alias), "musicOS - WM1A");
            else if (strstr(line, "ZX300")) snprintf(alias, sizeof(alias), "musicOS - ZX300A");
            break;
        }
        fclose(f);
    }
    if (set_string_prop("org.bluez.Adapter1", "Alias", alias) != 0) {
        LOG_I("bt", "set alias \"%s\" failed\n", alias);
        return;
    }
    g_alias_applied = 1;
    LOG_I("bt", "adapter alias \"%s\"\n", alias);
}

const char *bt_state_name(BtState state)
{
    switch (state) {
    case BT_STATE_OFF: return "off";
    case BT_STATE_INIT: return "init";
    case BT_STATE_READY: return "ready";
    case BT_STATE_SCANNING: return "scanning";
    case BT_STATE_PAIRING: return "pairing";
    case BT_STATE_CONNECTING: return "connecting";
    case BT_STATE_CONNECTED: return "connected";
    case BT_STATE_ERROR: return "error";
    }
    return "?";
}



GMainContext *g_bt_ctx;
GDBusConnection *g_bt_bus;

/* The pairing agent must outlive individual commands: BlueZ may ask it for
 * AVRCP/A2DP authorization while the player is streaming.  A dedicated
 * connection + main loop avoids the command worker blocking on the agent. */
pthread_t g_bt_agent_thread;
GMainContext *g_bt_agent_ctx;
GMainLoop *g_bt_agent_loop;
GDBusConnection *g_bt_agent_bus;
guint g_bt_agent_reg;
int g_bt_agent_ready, g_bt_agent_rc;
pthread_mutex_t g_bt_agent_mu = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_bt_agent_cv = PTHREAD_COND_INITIALIZER;

GMainLoop *g_bt_pair_loop;
GSource *g_bt_pair_source;
int g_bt_pair_ok;

/* Volume changes are queued and coalesced: volume-key autorepeat can produce
 * one request every ~90 ms, and a D-Bus call must never stall LVGL. */
static pthread_t g_bt_vol_thread;
static int g_bt_vol_started, g_bt_vol_stop;
/* 0 = A2DP source PCM (headset), 1 = A2DP sink PCM (receiver mode).  Both
 * directions share the worker so volume-key autorepeat cannot stall LVGL, but
 * they need *separate* pending slots: with one slot a receiver-mode write
 * queued by the AVRCP readback could be overwritten by (or overwrite) the
 * headset write before the worker drained it, leaving one side at a stale
 * level (2026-11-24 review, bt 双向音量槽). */
static int g_bt_vol_pending[2] = { -1, -1 };
/* Per slot: 1 when the pending value is already an AVRCP level (0..127). */
static int g_bt_vol_raw[2];
static pthread_mutex_t g_bt_vol_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_bt_vol_cv = PTHREAD_COND_INITIALIZER;

pthread_t g_bt_worker;
pthread_t g_bt_init_thread;
int g_bt_init_started;
/* pthread_create succeeded: the thread stays joinable until shutdown joins
 * it.  Joining only while `starting` leaked its stack on every clean init
 * (2026-11-24 review). */
static int g_bt_init_created;
pthread_mutex_t g_bt_cmd_mu = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_bt_cmd_cv = PTHREAD_COND_INITIALIZER;
pthread_cond_t g_bt_done_cv = PTHREAD_COND_INITIALIZER;
int g_bt_ready, g_bt_init_rc = -1, g_bt_stop;
int g_bt_cmd_pending, g_bt_cmd_done;
int g_bt_scan_active, g_bt_scan_cancel;
BtSnapshot g_bt_snap;
pthread_mutex_t g_bt_snap_mu = PTHREAD_MUTEX_INITIALIZER;

Cmd g_bt_cmd;

static int pcm_path_for(const char *addr, int sink, char *out, size_t n);

static int dispatch(Cmd *cmd)
{
    /* Ensure the real per-device BD address is programmed before any radio
     * operation.  The address monitor below re-checks it after resets. */
    if (cmd->type != CMD_REFRESH && cmd->type != CMD_POWER &&
            cmd->type != CMD_SINK_SOFTVOL) {
        bt_apply_public_address();
        bt_apply_alias();
    }

    switch (cmd->type) {
    case CMD_REFRESH:
        refresh_snapshot();
        return 0;
    case CMD_SCAN: {
        pthread_mutex_lock(&g_bt_cmd_mu);
        g_bt_scan_active = 1;
        int canceled = g_bt_scan_cancel;
        pthread_mutex_unlock(&g_bt_cmd_mu);
        if (canceled) {
            /* The UI pressed stop between queueing this scan and the worker
             * waking up; do not start an inquiry just to stop it. */
            pthread_mutex_lock(&g_bt_cmd_mu);
            g_bt_scan_active = 0;
            g_bt_scan_cancel = 0;
            pthread_mutex_unlock(&g_bt_cmd_mu);
            refresh_snapshot();
            snap_clear_error();
            LOG_I("bt", "scan canceled before StartDiscovery\n");
            return 0;
        }
        snap_state(BT_STATE_SCANNING);
        set_bool_prop("org.bluez.Adapter1", "Pairable", TRUE);
        set_bool_prop("org.bluez.Adapter1", "Discoverable", TRUE);
        GError *err = NULL;
        GVariant *v = call_sync("org.bluez", ADAPTER_PATH, "org.bluez.Adapter1",
                                "StartDiscovery", NULL, NULL, 5000, &err);
        if (!v) {
            pthread_mutex_lock(&g_bt_cmd_mu);
            g_bt_scan_active = 0;
            g_bt_scan_cancel = 0;
            pthread_mutex_unlock(&g_bt_cmd_mu);
            snap_error(err ? err->message : "StartDiscovery failed");
            if (err) g_error_free(err);
            return -1;
        }
        g_variant_unref(v);
        /* Publish devices while the inquiry is still running: a single sleep
         * here made the page look dead for the whole scan and pushed every
         * result to the very end, when BlueZ may already be dropping
         * temporary devices.  The loop also checks the UI's stop request once
         * per second; StopDiscovery itself cannot be queued because this
         * command owns the worker for the whole window. */
        int seconds = cmd->seconds > 0 ? cmd->seconds : 10;
        int stopped = 0;
        for (int i = 0; i < seconds; i++) {
            g_usleep(1000000UL);
            pthread_mutex_lock(&g_bt_cmd_mu);
            int cancel = g_bt_scan_cancel;
            pthread_mutex_unlock(&g_bt_cmd_mu);
            if (cancel) {
                stopped = 1;
                break;
            }
            refresh_snapshot();
        }
        call_sync("org.bluez", ADAPTER_PATH, "org.bluez.Adapter1",
                  "StopDiscovery", NULL, NULL, 5000, NULL);
        pthread_mutex_lock(&g_bt_cmd_mu);
        g_bt_scan_active = 0;
        g_bt_scan_cancel = 0;
        pthread_mutex_unlock(&g_bt_cmd_mu);
        refresh_snapshot();
        snap_clear_error();
        if (stopped) LOG_I("bt", "scan stopped by request\n");
        return 0;
    }
    case CMD_PAIR: {
        refresh_snapshot();
        int paired = 0;
        pthread_mutex_lock(&g_bt_snap_mu);
        for (int i = 0; i < g_bt_snap.device_count; i++)
            if (!strcmp(g_bt_snap.devices[i].address, cmd->address) &&
                g_bt_snap.devices[i].paired) {
                paired = 1;
                break;
            }
        pthread_mutex_unlock(&g_bt_snap_mu);
        if (paired) {
            printf("[bt] %s already paired; connecting\n", cmd->address);
            return do_connect(cmd->address);
        }
        int pair_rc = do_pair(cmd->address);
        if (pair_rc != 0) {
            /* A BlueZ Pair() that failed with a timeout usually means the
             * peer never answered; immediately trying Connect() would only
             * block the worker for another 30 s.  Only continue when the
             * device actually became bonded (e.g. Pair returned
             * AlreadyExists, common when --bt-play is repeated). */
            refresh_snapshot();
            int bonded = 0;
            pthread_mutex_lock(&g_bt_snap_mu);
            for (int i = 0; i < g_bt_snap.device_count; i++)
                if (!strcmp(g_bt_snap.devices[i].address, cmd->address) &&
                    g_bt_snap.devices[i].paired) {
                    bonded = 1;
                    break;
                }
            pthread_mutex_unlock(&g_bt_snap_mu);
            if (!bonded) {
                LOG_I("bt", "pair failed and device is not bonded; giving up\n");
                snap_error("@i18n:BT_PAIR_REJECTED");
                return -1;
            }
            LOG_I("bt", "pair error but device is bonded; connecting\n");
        }
        return do_connect(cmd->address);
    }
    case CMD_CONNECT:
        return do_connect(cmd->address);
    case CMD_DISCONNECT:
        do_disconnect(cmd->address[0] ? cmd->address : NULL);
        return 0;
    case CMD_DISCOVERABLE: {
        if (cmd->value) {
            /* Receiver mode may be entered when the adapter is off (BT off,
             * auto-off, or a fresh boot where bluetoothd has not powered it
             * yet).  Powering it and setting discoverable used to be two
             * separate submit_async() calls from the caller; the second one
             * was rejected while the first was in flight, so the page waited
             * forever at "当前不可被发现".  Do both here, in one command. */
            BtSnapshot s;
            bt_backend_snapshot(&s);
            if (!s.powered) {
                LOG_I("bt", "discoverable: powering adapter on\n");
                if (set_bool_prop("org.bluez.Adapter1", "Powered", TRUE) != 0)
                    return -1;
                for (int i = 0; i < 30; i++) {
                    g_usleep(100000);
                    refresh_snapshot();
                    bt_backend_snapshot(&s);
                    if (s.powered) break;
                }
                if (!s.powered) {
                    snap_error("@i18n:BT_POWER_TIMEOUT");
                    return -1;
                }
            }
            /* The reset that came with power-on restored the chip-default
             * address; program the per-device one before advertising. */
            bt_apply_public_address();
            bt_apply_alias();
            /* Receiver mode waits for an incoming connection, which can take
             * minutes; BlueZ's default adapter timeout is 180 s.  0 means
             * "until turned off".  Pairable covers a first-time phone. */
            set_u32_prop("org.bluez.Adapter1", "DiscoverableTimeout", 0);
            set_bool_prop("org.bluez.Adapter1", "Pairable", TRUE);
        } else {
            /* Turning discoverability off must also close the pairing window;
             * otherwise a nearby device can still bond while the UI says the
             * adapter is no longer discoverable. */
            set_bool_prop("org.bluez.Adapter1", "Pairable", FALSE);
            set_u32_prop("org.bluez.Adapter1", "DiscoverableTimeout", 180);
        }
        if (set_bool_prop("org.bluez.Adapter1", "Discoverable",
                          cmd->value ? TRUE : FALSE) != 0)
            return -1;
        refresh_snapshot();
        {
            BtSnapshot s;
            bt_backend_snapshot(&s);
            LOG_I("bt", "discoverable=%d powered=%d adapter=%s name=%s\n",
                    s.discoverable, s.powered, s.adapter, s.adapter_name);
        }
        return 0;
    }
    case CMD_POWER:
        refresh_snapshot();
        if (!cmd->value) {
            do_disconnect(NULL);
            /* Controller reset; the monitor and the next power-on re-apply
             * the address and alias. */
            g_desired_addr_state = 0;
            g_alias_applied = 0;
        }
        if (set_bool_prop("org.bluez.Adapter1", "Powered",
                          cmd->value ? TRUE : FALSE) != 0)
            return -1;
        refresh_snapshot();
        if (cmd->value) {
            bt_apply_public_address();
            bt_apply_alias();
        }
        return 0;
    case CMD_SINK_SOFTVOL: {
        /* Receiver mode wants the decoded PCM at full scale: the DAC owns the
         * level.  bluealsa restores SoftVolume from /var/lib/bluealsa, which
         * overrides --a2dp-volume, so a PCM that was once stored with
         * SoftVolume=true keeps scaling every later session.  Turn it off
         * explicitly on the live object. */
        char addr[BT_ADDR_LEN];
        pthread_mutex_lock(&g_bt_snap_mu);
        snprintf(addr, sizeof(addr), "%s", g_bt_snap.sink_addr);
        pthread_mutex_unlock(&g_bt_snap_mu);
        char path[128];
        if (pcm_path_for(addr, 1, path, sizeof(path)) != 0) return -1;
        GError *err = NULL;
        GVariant *v = call_sync("org.bluealsa", path,
                                "org.freedesktop.DBus.Properties", "Set",
                                g_variant_new("(ssv)", "org.bluealsa.PCM1",
                                              "SoftVolume",
                                              g_variant_new_boolean(FALSE)),
                                NULL, 1000, &err);
        if (!v) {
            LOG_I("bt", "sink soft volume off: %s\n",
                    err ? err->message : "failed");
            if (err) g_error_free(err);
            return -1;
        }
        g_variant_unref(v);
        LOG_I("bt", "sink soft volume off %s\n", path);
        return 0;
    }
    case CMD_FORGET: {
        char *path = device_path_for(cmd->address);
        if (!path) return -1;
        GError *err = NULL;
        GVariant *v = call_sync("org.bluez", ADAPTER_PATH,
                                "org.bluez.Adapter1", "RemoveDevice",
                                g_variant_new("(o)", path), NULL, 5000, &err);
        free(path);
        if (!v) {
            snap_error(err ? err->message : "RemoveDevice failed");
            if (err) g_error_free(err);
            return -1;
        }
        g_variant_unref(v);
        refresh_snapshot();
        return 0;
    }
    }
    return -1;
}

/* UI requests are queued behind the command that is running instead of being
 * rejected.  They used to fail with -1 whenever the worker was busy, and the
 * worker is busy often: the player polls a refresh every 2 s and the sink
 * watch thread every 800 ms.  That is how "启用接收模式" lost its
 * Discoverable request (the page then sat at "当前不可被发现" while a phone
 * could not find the device) and how tapping a scanned phone showed
 * "配对启动失败" - the 12 s inquiry owns the worker for its whole window. */
static Cmd g_bt_queue[BT_CMD_QUEUE_LEN];
static int g_bt_queue_len;

/* A queued scan can be dropped before it starts; the UI treats "stop" as a
 * cancel flag because a running query owns the worker. */
static int queue_remove_type(CmdType type)
{
    int found = 0;
    for (int i = 0; i < g_bt_queue_len; ) {
        if (g_bt_queue[i].type == type) {
            memmove(&g_bt_queue[i], &g_bt_queue[i + 1],
                    sizeof(g_bt_queue[0]) * (size_t)(g_bt_queue_len - i - 1));
            g_bt_queue_len--;
            found = 1;
        } else {
            i++;
        }
    }
    return found;
}

static int queue_has_type(CmdType type)
{
    for (int i = 0; i < g_bt_queue_len; i++)
        if (g_bt_queue[i].type == type) return 1;
    return 0;
}

static int submit_async_ex(Cmd *cmd, int allow_queue)
{
    pthread_mutex_lock(&g_bt_cmd_mu);
    /* Commands may arrive while bt_backend_start() is still bringing the
     * agent/worker up; let the worker pick them up when it is ready.  A failed
     * init still wakes the worker, which then fails the commands normally. */
    if (!g_bt_ready && !g_bt_init_started) {
        pthread_mutex_unlock(&g_bt_cmd_mu);
        return -1;
    }

    int busy = g_bt_cmd_pending || g_bt_queue_len > 0;
    if (busy && !allow_queue) {
        pthread_mutex_unlock(&g_bt_cmd_mu);
        return -1;
    }

    /* A double tap on the scan button must not queue a second 12 s inquiry. */
    if (cmd->type == CMD_SCAN &&
        (g_bt_scan_active ||
         (g_bt_cmd_pending && g_bt_cmd.type == CMD_SCAN) ||
         queue_has_type(CMD_SCAN))) {
        pthread_mutex_unlock(&g_bt_cmd_mu);
        return 0;
    }

    /* A scan owns the worker for up to its full window.  Any newer request
     * means the user has moved on (pair/connect/power/discoverable/forget),
     * so end the inquiry now; the scan loop sees the flag at its next 1 s tick
     * and the request runs right after StopDiscovery.  Refreshes must not
     * cancel an inquiry. */
    if (cmd->type != CMD_REFRESH && cmd->type != CMD_SCAN) {
        int running_scan = g_bt_scan_active ||
                           (g_bt_cmd_pending && g_bt_cmd.type == CMD_SCAN);
        /* A scan that has not started yet is simply dropped. */
        queue_remove_type(CMD_SCAN);
        if (running_scan) g_bt_scan_cancel = 1;
    }

    if (!busy) {
        g_bt_cmd = *cmd;
        g_bt_cmd_pending = 1;
        g_bt_cmd_done = 0;
        /* Queueing a new scan clears a stop that arrived after the previous
         * one ended, under the same lock the stop uses. */
        if (cmd->type == CMD_SCAN) g_bt_scan_cancel = 0;
        pthread_cond_signal(&g_bt_cmd_cv);
        pthread_mutex_unlock(&g_bt_cmd_mu);
        return 0;
    }

    /* Coalesce idempotent state requests; refreshes are the most frequent
     * (player poll + sink watch), discoverable/power are re-asserted by the
     * sink watch.  A duplicate must not use a queue slot that a pair request
     * may need. */
    if (cmd->type == CMD_REFRESH ||
        cmd->type == CMD_DISCOVERABLE || cmd->type == CMD_POWER) {
        for (int i = 0; i < g_bt_queue_len; i++) {
            Cmd *q = &g_bt_queue[i];
            if (q->type != cmd->type) continue;
            if (cmd->type != CMD_REFRESH && q->value != cmd->value) continue;
            pthread_mutex_unlock(&g_bt_cmd_mu);
            return 0;
        }
    }
    if (g_bt_queue_len >= BT_CMD_QUEUE_LEN) {
        pthread_mutex_unlock(&g_bt_cmd_mu);
        return -1;
    }
    g_bt_queue[g_bt_queue_len++] = *cmd;
    pthread_mutex_unlock(&g_bt_cmd_mu);
    return 0;
}

static int submit_async(Cmd *cmd)
{
    return submit_async_ex(cmd, 1);
}

/* Blocking CLI path (no UI thread): it must not queue behind another command
 * and return someone else's result, so it keeps the old "busy = -1" contract. */
static int submit(Cmd *cmd)
{
    if (submit_async_ex(cmd, 0) != 0) return -1;
    pthread_mutex_lock(&g_bt_cmd_mu);
    while (!g_bt_cmd_done) pthread_cond_wait(&g_bt_done_cv, &g_bt_cmd_mu);
    int rc = g_bt_cmd.result;
    pthread_mutex_unlock(&g_bt_cmd_mu);
    return rc;
}

static void *worker(void *arg)
{
    (void)arg;
    g_bt_ctx = g_main_context_new();
    g_main_context_push_thread_default(g_bt_ctx);

    GError *err = NULL;
    g_bt_bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
    if (!g_bt_bus) {
        snap_error(err ? err->message : "system bus unavailable");
        if (err) g_error_free(err);
        g_bt_init_rc = -1;
        /* Publish the failure and exit.  Previously this fell through to the
         * command loop, but bt_backend_init() joins the worker on rc != 0
         * without setting g_bt_stop, so the init thread hung forever. */
        pthread_mutex_lock(&g_bt_cmd_mu);
        g_bt_ready = 1;
        pthread_cond_broadcast(&g_bt_done_cv);
        pthread_mutex_unlock(&g_bt_cmd_mu);
        if (g_bt_ctx) {
            g_main_context_pop_thread_default(g_bt_ctx);
            g_main_context_unref(g_bt_ctx);
            g_bt_ctx = NULL;
        }
        return NULL;
    }
    g_dbus_connection_set_exit_on_close(g_bt_bus, FALSE);

    refresh_snapshot();
    bt_apply_public_address();
    bt_apply_alias();
    g_bt_init_rc = 0;

    pthread_mutex_lock(&g_bt_cmd_mu);
    g_bt_ready = 1;
    pthread_cond_broadcast(&g_bt_done_cv);
    pthread_mutex_unlock(&g_bt_cmd_mu);

    for (;;) {
        pthread_mutex_lock(&g_bt_cmd_mu);
        while (!g_bt_cmd_pending && !g_bt_stop)
            pthread_cond_wait(&g_bt_cmd_cv, &g_bt_cmd_mu);
        if (g_bt_stop) {
            pthread_mutex_unlock(&g_bt_cmd_mu);
            break;
        }
        Cmd cmd = g_bt_cmd;
        pthread_mutex_unlock(&g_bt_cmd_mu);

        int rc = dispatch(&cmd);

        pthread_mutex_lock(&g_bt_cmd_mu);
        g_bt_cmd.result = rc;
        g_bt_cmd_done = 1;
        pthread_cond_broadcast(&g_bt_done_cv);
        if (!g_bt_stop && g_bt_queue_len > 0) {
            g_bt_cmd = g_bt_queue[0];
            memmove(&g_bt_queue[0], &g_bt_queue[1],
                    sizeof(g_bt_queue[0]) * (size_t)(g_bt_queue_len - 1));
            g_bt_queue_len--;
            g_bt_cmd_pending = 1;
            g_bt_cmd_done = 0;
        } else {
            g_bt_cmd_pending = 0;
        }
        pthread_mutex_unlock(&g_bt_cmd_mu);
    }

    if (g_bt_bus) g_object_unref(g_bt_bus);
    g_bt_bus = NULL;
    if (g_bt_ctx) {
        g_main_context_pop_thread_default(g_bt_ctx);
        g_main_context_unref(g_bt_ctx);
        g_bt_ctx = NULL;
    }
    return NULL;
}

static void *init_thread(void *arg)
{
    (void)arg;
    int rc = bt_backend_init();
    pthread_mutex_lock(&g_bt_cmd_mu);
    g_bt_init_started = 0;
    pthread_mutex_unlock(&g_bt_cmd_mu);
    if (rc != 0)
        snap_error("Bluetooth backend initialization failed");
    return NULL;
}

int bt_backend_start(void)
{
    pthread_mutex_lock(&g_bt_cmd_mu);
    if (g_bt_ready) {
        pthread_mutex_unlock(&g_bt_cmd_mu);
        return 0;
    }
    if (g_bt_init_started) {
        pthread_mutex_unlock(&g_bt_cmd_mu);
        return 0;
    }
    g_bt_init_started = 1;
    pthread_mutex_unlock(&g_bt_cmd_mu);

    snap_state(BT_STATE_INIT);
    if (pthread_create(&g_bt_init_thread, NULL, init_thread, NULL) != 0) {
        pthread_mutex_lock(&g_bt_cmd_mu);
        g_bt_init_started = 0;
        pthread_mutex_unlock(&g_bt_cmd_mu);
        snap_error("cannot start Bluetooth backend");
        return -1;
    }
    pthread_mutex_lock(&g_bt_cmd_mu);
    g_bt_init_created = 1;
    pthread_mutex_unlock(&g_bt_cmd_mu);
    return 0;
}

/* BlueALSA's PCM volume is the AVRCP bridge: with `--a2dp-volume` the daemon
 * forwards it to BlueZ MediaTransport1.Volume, so the peer's own volume
 * follows the player slider.  Without native volume it still scales PCM
 * server-side.  Both A2DP directions expose the same PCM1 interface, so the
 * setter takes the direction and builds the matching object path:
 *   /org/bluealsa/hci0/dev_XX/a2dpsrc/sink    (we play to a headset)
 *   /org/bluealsa/hci0/dev_XX/a2dpsnk/source  (a phone plays to us)
 * The sink direction is what closes the volume loop in receiver mode: writing
 * the level makes bluealsa set BlueZ MediaTransport1.Volume, which BlueZ (as
 * AVRCP TG) forwards to the phone as EVENT_VOLUME_CHANGED. */
static int pcm_path_for(const char *addr, int sink, char *out, size_t n)
{
    if (!addr || !addr[0]) return -1;
    int k = snprintf(out, n, "/org/bluealsa/hci0/dev_");
    for (const char *a = addr; *a && k < (int)n - 1; a++) {
        char c = *a;
        if (c == ':') c = '_';
        else if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out[k++] = c;
    }
    snprintf(out + k, n - (size_t)k, "%s",
             sink ? "/a2dpsnk/source" : "/a2dpsrc/sink");
    return 0;
}

/* `volume` is the DAC axis (0..120) unless `raw_avrcp` is set, in which case it
 * is already an AVRCP level (0..127).  Converting 0..120 -> 0..127 -> 0..120 on
 * every round trip drifted the value upwards (P1-02). */
static int set_pcm_volume_ex(GDBusConnection *bus, int volume, int sink,
                             int raw_avrcp)
{
    if (!bus) return -1;
    char addr[BT_ADDR_LEN];
    pthread_mutex_lock(&g_bt_snap_mu);
    snprintf(addr, sizeof(addr), "%s",
             sink ? g_bt_snap.sink_addr
                  : (g_bt_snap.source_addr[0] ? g_bt_snap.source_addr
                                              : g_bt_snap.current));
    pthread_mutex_unlock(&g_bt_snap_mu);

    char path[128];
    if (pcm_path_for(addr, sink, path, sizeof(path)) != 0) return -1;

    int level = raw_avrcp ? volume : (volume * 127 + 60) / 120;
    if (level < 0) level = 0;
    if (level > 127) level = 127;
    uint16_t packed = (uint16_t)((level << 8) | level);

    GError *err = NULL;
    GVariant *reply = g_dbus_connection_call_sync(
        bus, "org.bluealsa", path,
        "org.freedesktop.DBus.Properties", "Set",
        g_variant_new("(ssv)", "org.bluealsa.PCM1", "Volume",
                      g_variant_new_uint16(packed)),
        NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &err);
    if (!reply) {
        LOG_I("bt", "set volume %d: %s\n", volume,
                err ? err->message : "failed");
        if (err) g_error_free(err);
        return -1;
    }
    g_variant_unref(reply);
    LOG_I("bt", "%s volume=%d level=%d/127\n", sink ? "sink" : "source",
            volume, level);
    return 0;
}

static void *volume_worker(void *arg)
{
    (void)arg;
    /* Use a private connection owned by this thread: g_bus_get_sync() returns
     * the process-wide shared connection, which is driven by the command
     * worker's context, so a sync call from another thread can time out. */
    GError *err = NULL;
    gchar *addr = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
    GDBusConnection *bus = NULL;
    if (addr)
        bus = g_dbus_connection_new_for_address_sync(
            addr,
            G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
            G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
            NULL, NULL, &err);
    g_free(addr);
    if (!bus)
        LOG_I("bt", "volume bus: %s\n", err ? err->message : "failed");
    if (err) g_error_free(err);
    if (bus) g_dbus_connection_set_exit_on_close(bus, FALSE);

    for (;;) {
        pthread_mutex_lock(&g_bt_vol_mu);
        while (!g_bt_vol_stop && g_bt_vol_pending[0] < 0 &&
               g_bt_vol_pending[1] < 0)
            pthread_cond_wait(&g_bt_vol_cv, &g_bt_vol_mu);
        if (g_bt_vol_stop) {
            pthread_mutex_unlock(&g_bt_vol_mu);
            break;
        }
        int v[2], raw[2];
        v[0] = g_bt_vol_pending[0];
        v[1] = g_bt_vol_pending[1];
        raw[0] = g_bt_vol_raw[0];
        raw[1] = g_bt_vol_raw[1];
        g_bt_vol_pending[0] = g_bt_vol_pending[1] = -1;
        g_bt_vol_raw[0] = g_bt_vol_raw[1] = 0;
        pthread_mutex_unlock(&g_bt_vol_mu);
        for (int d = 0; d < 2; d++)
            if (v[d] >= 0) set_pcm_volume_ex(bus, v[d], d, raw[d]);
    }
    if (bus) g_object_unref(bus);
    return NULL;
}

int bt_backend_init(void)
{
    if (g_bt_ready) return 0;
    memset(&g_bt_snap, 0, sizeof(g_bt_snap));
    g_bt_snap.state = BT_STATE_INIT;
    snprintf(g_bt_snap.error, sizeof(g_bt_snap.error), "%s", "");
    g_bt_stop = 0;
    g_bt_init_rc = -1;
    g_bt_agent_ready = 0;
    g_bt_agent_rc = -1;
    g_desired_addr_state = 0;
    g_alias_applied = 0;
    pthread_mutex_lock(&g_addr_mu);
    g_addr_stop = 0;
    g_addr_started = 0;
    pthread_mutex_unlock(&g_addr_mu);
    pthread_mutex_lock(&g_bt_cmd_mu);
    g_bt_queue_len = 0;
    g_bt_cmd_pending = 0;
    g_bt_cmd_done = 0;
    pthread_mutex_unlock(&g_bt_cmd_mu);
    if (pthread_create(&g_bt_agent_thread, NULL, agent_worker, NULL) != 0)
        return -1;
    pthread_mutex_lock(&g_bt_agent_mu);
    while (!g_bt_agent_ready) pthread_cond_wait(&g_bt_agent_cv, &g_bt_agent_mu);
    pthread_mutex_unlock(&g_bt_agent_mu);
    if (g_bt_agent_rc != 0) {
        pthread_join(g_bt_agent_thread, NULL);
        return -1;
    }
    if (pthread_create(&g_bt_worker, NULL, worker, NULL) != 0) {
        g_main_loop_quit(g_bt_agent_loop);
        pthread_join(g_bt_agent_thread, NULL);
        return -1;
    }
    pthread_mutex_lock(&g_bt_cmd_mu);
    while (!g_bt_ready) pthread_cond_wait(&g_bt_done_cv, &g_bt_cmd_mu);
    pthread_mutex_unlock(&g_bt_cmd_mu);
    if (g_bt_init_rc != 0) {
        pthread_join(g_bt_worker, NULL);
        if (g_bt_agent_loop) g_main_loop_quit(g_bt_agent_loop);
        pthread_join(g_bt_agent_thread, NULL);
        /* ready was only the "init finished" handshake; a failed init must
         * not make shutdown() try to join threads that never started. */
        pthread_mutex_lock(&g_bt_cmd_mu);
        g_bt_ready = 0;
        pthread_mutex_unlock(&g_bt_cmd_mu);
        return -1;
    }
    snap_clear_error();
    snap_state(BT_STATE_READY);
    pthread_mutex_lock(&g_addr_mu);
    g_addr_stop = 0;
    pthread_mutex_unlock(&g_addr_mu);
    if (pthread_create(&g_addr_thread, NULL, addr_worker, NULL) == 0) {
        pthread_mutex_lock(&g_addr_mu);
        g_addr_started = 1;
        pthread_mutex_unlock(&g_addr_mu);
    }
    pthread_mutex_lock(&g_bt_vol_mu);
    g_bt_vol_stop = 0;
    g_bt_vol_pending[0] = -1;
    g_bt_vol_pending[1] = -1;
    pthread_mutex_unlock(&g_bt_vol_mu);
    if (pthread_create(&g_bt_vol_thread, NULL, volume_worker, NULL) == 0)
        g_bt_vol_started = 1;
    return 0;
}

void bt_backend_shutdown(void)
{
    pthread_mutex_lock(&g_bt_cmd_mu);
    int created = g_bt_init_created;
    g_bt_init_created = 0;
    pthread_mutex_unlock(&g_bt_cmd_mu);
    if (created) {
        /* Waits out an init still in progress as well: the thread is joinable
         * from create to here. */
        pthread_join(g_bt_init_thread, NULL);
    }
    if (!g_bt_ready) return;
    if (g_bt_vol_started) {
        pthread_mutex_lock(&g_bt_vol_mu);
        g_bt_vol_stop = 1;
        pthread_cond_broadcast(&g_bt_vol_cv);
        pthread_mutex_unlock(&g_bt_vol_mu);
        pthread_join(g_bt_vol_thread, NULL);
        g_bt_vol_started = 0;
    }
    pthread_mutex_lock(&g_addr_mu);
    int addr_started = g_addr_started;
    g_addr_stop = 1;
    pthread_mutex_unlock(&g_addr_mu);
    if (addr_started) {
        pthread_join(g_addr_thread, NULL);
        pthread_mutex_lock(&g_addr_mu);
        g_addr_started = 0;
        pthread_mutex_unlock(&g_addr_mu);
    }
    pthread_mutex_lock(&g_bt_cmd_mu);
    g_bt_stop = 1;
    pthread_cond_broadcast(&g_bt_cmd_cv);
    pthread_mutex_unlock(&g_bt_cmd_mu);
    pthread_join(g_bt_worker, NULL);
    g_bt_ready = 0;
    if (g_bt_agent_loop)
        g_main_loop_quit(g_bt_agent_loop);
    pthread_join(g_bt_agent_thread, NULL);
}

int bt_backend_set_volume(int volume)
{
    if (volume < 0) volume = 0;
    if (volume > 120) volume = 120;
    pthread_mutex_lock(&g_bt_vol_mu);
    if (!g_bt_vol_started || g_bt_vol_stop) {
        pthread_mutex_unlock(&g_bt_vol_mu);
        return -1;
    }
    g_bt_vol_pending[0] = volume;
    pthread_cond_signal(&g_bt_vol_cv);
    pthread_mutex_unlock(&g_bt_vol_mu);
    return 0;
}

/* Receiver mode: the phone's AVRCP level is the other end of the same volume.
 * Writing it back keeps the two sliders from fighting each other. */
int bt_backend_sink_set_volume(int volume)
{
    if (volume < 0) volume = 0;
    if (volume > 120) volume = 120;
    pthread_mutex_lock(&g_bt_vol_mu);
    if (!g_bt_vol_started || g_bt_vol_stop) {
        pthread_mutex_unlock(&g_bt_vol_mu);
        return -1;
    }
    g_bt_vol_pending[1] = volume;
    g_bt_vol_raw[1] = 0;
    pthread_cond_signal(&g_bt_vol_cv);
    pthread_mutex_unlock(&g_bt_vol_mu);
    return 0;
}

/* Queued: only sent while the snapshot says the sink PCM still scales. */
int bt_backend_sink_soft_volume_off(void)
{
    Cmd c = { .type = CMD_SINK_SOFTVOL };
    return submit_async(&c);
}

static int set_pcm_volume(GDBusConnection *bus, int volume, int sink)
{
    return set_pcm_volume_ex(bus, volume, sink, 0);
}

/* Same as bt_backend_sink_set_volume(), but `level` is the AVRCP 0..127 value:
 * the source fader is defined on that axis, so converting it to 0..120 and back
 * distorted it (P1-02). */
int bt_backend_sink_set_avrcp_level(int level)
{
    if (level < 0) level = 0;
    if (level > 127) level = 127;
    pthread_mutex_lock(&g_bt_vol_mu);
    if (!g_bt_vol_started || g_bt_vol_stop) {
        pthread_mutex_unlock(&g_bt_vol_mu);
        return -1;
    }
    g_bt_vol_pending[1] = level;
    g_bt_vol_raw[1] = 1;
    pthread_cond_signal(&g_bt_vol_cv);
    pthread_mutex_unlock(&g_bt_vol_mu);
    return 0;
}

int bt_backend_refresh(void)
{
    Cmd c = { .type = CMD_REFRESH };
    return submit(&c);
}

int bt_backend_scan(int seconds)
{
    Cmd c = { .type = CMD_SCAN, .seconds = seconds };
    return submit(&c);
}

int bt_backend_pair(const char *address)
{
    Cmd c = { .type = CMD_PAIR };
    snprintf(c.address, sizeof(c.address), "%s", address ? address : "");
    return submit(&c);
}

int bt_backend_connect(const char *address)
{
    Cmd c = { .type = CMD_CONNECT };
    snprintf(c.address, sizeof(c.address), "%s", address ? address : "");
    return submit(&c);
}

int bt_backend_disconnect(void)
{
    Cmd c = { .type = CMD_DISCONNECT };
    return submit(&c);
}

int bt_backend_request_refresh(void)
{
    Cmd c = { .type = CMD_REFRESH };
    return submit_async(&c);
}

int bt_backend_request_scan(int seconds)
{
    Cmd c = { .type = CMD_SCAN, .seconds = seconds };
    int rc = submit_async(&c);
    if (rc == 0) snap_state(BT_STATE_SCANNING);
    return rc;
}

int bt_backend_request_scan_stop(void)
{
    pthread_mutex_lock(&g_bt_cmd_mu);
    /* A scan that is queued but has not reached the worker yet is stopped the
     * same way: the dispatch loop checks the flag before StartDiscovery. */
    int active = g_bt_scan_active ||
                 (g_bt_cmd_pending && g_bt_cmd.type == CMD_SCAN);
    if (!active) {
        /* A scan may still be waiting in the FIFO behind a refresh; drop it
         * rather than let it start after the user pressed "stop". */
        active = queue_remove_type(CMD_SCAN);
    }
    if (active) g_bt_scan_cancel = 1;
    pthread_mutex_unlock(&g_bt_cmd_mu);
    if (!active) return -1;
    /* The worker sees this at its next 1 s tick, performs StopDiscovery and
     * then refreshes the snapshot; the caller should keep showing the current
     * state until that refresh lands. */
    return 0;
}

/* A slow Pair/Connect can keep the worker busy for ~30 s.  Re-tapping the same
 * device row should not pile up another pair+connect chain; report success
 * because the first request is already in progress. */
static int already_queued(CmdType type, const char *address)
{
    int found = 0;
    pthread_mutex_lock(&g_bt_cmd_mu);
    if (g_bt_cmd_pending && g_bt_cmd.type == type &&
        !strcmp(g_bt_cmd.address, address))
        found = 1;
    for (int i = 0; !found && i < g_bt_queue_len; i++)
        if (g_bt_queue[i].type == type &&
            !strcmp(g_bt_queue[i].address, address))
            found = 1;
    pthread_mutex_unlock(&g_bt_cmd_mu);
    return found;
}

int bt_backend_request_pair(const char *address)
{
    Cmd c = { .type = CMD_PAIR };
    snprintf(c.address, sizeof(c.address), "%s", address ? address : "");
    if (!c.address[0]) return -1;
    if (already_queued(CMD_PAIR, c.address)) return 0;
    snap_clear_error();
    int paired = 0;
    pthread_mutex_lock(&g_bt_snap_mu);
    for (int i = 0; i < g_bt_snap.device_count; i++)
        if (!strcmp(g_bt_snap.devices[i].address, c.address) &&
            g_bt_snap.devices[i].paired) {
            paired = 1;
            break;
        }
    pthread_mutex_unlock(&g_bt_snap_mu);
    int rc = submit_async(&c);
    if (rc == 0) snap_state(paired ? BT_STATE_CONNECTING : BT_STATE_PAIRING);
    return rc;
}

int bt_backend_request_connect(const char *address)
{
    Cmd c = { .type = CMD_CONNECT };
    snprintf(c.address, sizeof(c.address), "%s", address ? address : "");
    if (!c.address[0]) return -1;
    if (already_queued(CMD_CONNECT, c.address)) return 0;
    snap_clear_error();
    int rc = submit_async(&c);
    if (rc == 0) snap_state(BT_STATE_CONNECTING);
    return rc;
}

int bt_backend_set_powered(int on)
{
    Cmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_POWER;
    cmd.value = on ? 1 : 0;
    return submit_async(&cmd);
}

int bt_backend_set_discoverable(int on)
{
    Cmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_DISCOVERABLE;
    cmd.value = on ? 1 : 0;
    return submit_async(&cmd);
}

int bt_backend_forget(const char *address)
{
    if (!address || !address[0]) return -1;
    Cmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CMD_FORGET;
    snprintf(cmd.address, sizeof(cmd.address), "%s", address);
    return submit_async(&cmd);
}

int bt_backend_request_disconnect_addr(const char *address)
{
    Cmd c = { .type = CMD_DISCONNECT };
    if (address && address[0])
        snprintf(c.address, sizeof(c.address), "%s", address);
    int rc = submit_async(&c);
    /* With an explicit address another peer (a source headphone) may still be
     * connected; only the unnamed form can claim READY here.  The worker
     * updates the snapshot for the explicit form once it matches `current`. */
    if (rc == 0 && (!address || !address[0])) snap_state(BT_STATE_READY);
    return rc;
}

int bt_backend_request_disconnect(void)
{
    return bt_backend_request_disconnect_addr(NULL);
}
