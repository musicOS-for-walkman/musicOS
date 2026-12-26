#ifndef PLAYER_WIFI_BACKEND_H
#define PLAYER_WIFI_BACKEND_H

/* Daemon-side CONSYS Wi-Fi + wireless SSH control backend (ADR-0101).
 *
 * The backend owns /dev/wmtWifi radio power, wpa_supplicant (nl80211 over
 * AF_UNIX wpa_ctrl), BusyBox udhcpc, persistent preferences/saved networks
 * under /opt3/musicOS/data/wifi/, and the key-only Dropbear SSH toggle.
 * Frontends observe state through wifi_backend_snapshot() / rpc_wifi.c and
 * never touch sockets or child processes directly.
 */

#include <stddef.h>

#define WIFI_SSID_LEN     64
#define WIFI_BSSID_LEN    18
#define WIFI_IP_LEN       46
#define WIFI_MAC_LEN      18
#define WIFI_MAX_NETWORKS 32
#define WIFI_MAX_SAVED    16

typedef enum {
    WIFI_STATE_OFF = 0,
    WIFI_STATE_STARTING,
    WIFI_STATE_DISCONNECTED,
    WIFI_STATE_SCANNING,
    WIFI_STATE_CONNECTING,
    WIFI_STATE_OBTAINING_IP,
    WIFI_STATE_CONNECTED,
    WIFI_STATE_ERROR,
} WifiState;

typedef enum {
    WIFI_SEC_OPEN = 0,
    WIFI_SEC_WEP,
    WIFI_SEC_WPA_PSK,
    WIFI_SEC_WPA2_PSK,
    WIFI_SEC_WPA2_WPA3,  /* mixed mode: supported via WPA-PSK + ieee80211w=0 */
    WIFI_SEC_WPA3_ONLY,  /* unsupported on stock 3.10 MT8590 driver */
    WIFI_SEC_EAP,        /* unsupported in V1 (no WPA-Enterprise) */
} WifiSecurity;

typedef struct {
    char ssid[WIFI_SSID_LEN];
    char bssid[WIFI_BSSID_LEN];
    int freq_mhz;
    int rssi;            /* dBm */
    WifiSecurity security;
    int supported;       /* 1 if connectable in V1 */
    int saved;           /* 1 if SSID exists in saved list */
    int connected;       /* 1 if currently associated */
} WifiNetwork;

typedef struct {
    char ssid[WIFI_SSID_LEN];
    WifiSecurity security;
    int enabled;
} WifiSavedNetwork;

typedef struct {
    int available;       /* 1 if /dev/wmtWifi (or sim) is present */
    WifiState state;
    int powered;         /* desired/active radio power (0/1) */
    int scanning;
    int connected;
    int keep_awake;      /* 1 = inhibit mem suspend while Wi-Fi is on */
    int ssh_enabled;     /* 1 = wireless Dropbear SSH desired */
    int ssh_running;     /* 1 = Dropbear currently active */
    int ssh_has_keys;    /* 1 = authorized_keys present and non-empty */
    char ssid[WIFI_SSID_LEN];
    char bssid[WIFI_BSSID_LEN];
    char ip[WIFI_IP_LEN];
    char mac[WIFI_MAC_LEN];
    int freq_mhz;
    int rssi;
    int link_speed_mbps;
    int network_count;
    WifiNetwork networks[WIFI_MAX_NETWORKS];
    int saved_count;
    WifiSavedNetwork saved[WIFI_MAX_SAVED];
    char error[160];
} WifiSnapshot;

const char *wifi_state_name(WifiState state);
const char *wifi_security_name(WifiSecurity sec);

/* Start worker thread and load persisted prefs (default off). */
int  wifi_backend_start(void);
void wifi_backend_shutdown(void);

/* Thread-safe copy of the latest snapshot. */
void wifi_backend_snapshot(WifiSnapshot *out);

/* Non-blocking commands queued to the worker thread.  Return 0 on accept,
 * -1 on invalid input or backend unavailable.  Plaintext `psk` is never
 * logged or echoed in snapshots. */
int  wifi_backend_set_powered(int on);
int  wifi_backend_set_keep_awake(int on);
int  wifi_backend_set_ssh(int on);
int  wifi_backend_request_scan(void);
int  wifi_backend_request_connect(const char *ssid, const char *psk);
int  wifi_backend_request_disconnect(void);
int  wifi_backend_forget(const char *ssid);

/* Power integration (ADR-0101):
 * - keep_awake_active() is 1 when Wi-Fi is powered and keep_awake is enabled;
 * - suspend() cleanly stops SSH/udhcpc/wpa_supplicant and powers down
 *   /dev/wmtWifi synchronously before mem without altering persisted prefs;
 * - resume() asynchronously powers back on and reconnects after mem resume. */
int  wifi_backend_keep_awake_active(void);
void wifi_backend_suspend(void);
void wifi_backend_resume(void);

/* Pure helpers exposed for unit tests. */
int  wifi_parse_scan_results(const char *raw, const WifiSavedNetwork *saved,
                             int saved_count, const char *connected_ssid,
                             WifiNetwork *out, int cap);
int  wifi_pbkdf2_psk_hex(const char *ssid, const char *passphrase,
                         char out_hex[65]);

#endif /* PLAYER_WIFI_BACKEND_H */
