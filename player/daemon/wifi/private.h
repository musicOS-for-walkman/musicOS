#ifndef PLAYER_WIFI_PRIVATE_H
#define PLAYER_WIFI_PRIVATE_H

#include "daemon/wifi/backend.h"

#include <stddef.h>
#include <sys/types.h>

typedef struct {
    int enabled;     /* default 0 */
    int keep_awake;  /* default 0 */
    int ssh_enabled; /* default 0 */
} WifiPrefs;

/* prefs.c: config persistence and pure helpers */
void wifi_prefs_path(char *out, size_t cap);
void wifi_wpa_conf_path(char *out, size_t cap);
void wifi_prefs_load(WifiPrefs *out);
int  wifi_prefs_save(const WifiPrefs *prefs);
int  wifi_ensure_wpa_conf(void);
int  wifi_ssid_valid(const char *ssid);

/* wpa_ctrl.c: lightweight AF_UNIX SOCK_DGRAM client for wpa_supplicant */
typedef struct WifiWpaCtrl WifiWpaCtrl;

WifiWpaCtrl *wifi_wpa_ctrl_open(const char *ctrl_path);
void         wifi_wpa_ctrl_close(WifiWpaCtrl *ctrl);
int          wifi_wpa_ctrl_fd(const WifiWpaCtrl *ctrl);
int          wifi_wpa_ctrl_request(WifiWpaCtrl *ctrl, const char *cmd,
                                   char *reply, size_t *reply_len,
                                   int timeout_ms);
int          wifi_wpa_ctrl_attach(WifiWpaCtrl *ctrl);
int          wifi_wpa_ctrl_recv(WifiWpaCtrl *ctrl, char *buf, size_t cap);

typedef struct {
    int completed;
    int connecting;
    char ssid[WIFI_SSID_LEN];
    char bssid[WIFI_BSSID_LEN];
    int freq_mhz;
    int rssi;
    int link_speed_mbps;
} WifiWpaStatus;

int  wifi_wpa_list_networks(WifiWpaCtrl *ctrl, WifiSavedNetwork *out, int cap);
int  wifi_wpa_scan_results(WifiWpaCtrl *ctrl, const WifiSavedNetwork *saved,
                           int saved_count, const char *conn_ssid,
                           WifiNetwork *out, int cap);
int  wifi_wpa_query_status(WifiWpaCtrl *ctrl, WifiWpaStatus *out);
int  wifi_wpa_connect_network(WifiWpaCtrl *ctrl, const char *ssid,
                              const char *psk_hex_or_empty);
int  wifi_wpa_forget_network(WifiWpaCtrl *ctrl, const char *ssid);
void wifi_wpa_cmd_ok(WifiWpaCtrl *ctrl, const char *cmd);

/* ops.c: radio power, child daemons (wpa_supplicant, udhcpc, musicos-ssh),
 * netdev queries */
int  wifi_ops_available(void);
int  wifi_ops_radio_on(void);
void wifi_ops_radio_off(void);
int  wifi_ops_start_wpa(const char *conf_path);
void wifi_ops_stop_wpa(WifiWpaCtrl *ctrl);
int  wifi_ops_start_dhcp(void);
void wifi_ops_stop_dhcp(void);
int  wifi_ops_dhcp_running(void);
int  wifi_ops_renew_dhcp(void);
int  wifi_ops_read_ipv4(const char *ifname, char *out, size_t cap);
int  wifi_ops_read_mac(const char *ifname, char *out, size_t cap);
int  wifi_ops_ssh_has_keys(void);
int  wifi_ops_ssh_running(void);
int  wifi_ops_ssh_apply(int want_on, int wifi_powered, char *err, size_t err_cap);

#endif /* PLAYER_WIFI_PRIVATE_H */
