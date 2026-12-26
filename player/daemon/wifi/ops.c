/* wifi/ops.c - device hardware & child-process operations (ADR-0101).
 *
 * Uses fsutil_write_text() for /dev/wmtWifi and proc_spawn()/proc_run() for
 * wpa_supplicant, udhcpc, ip, and musicos-ssh (A7 compliant: zero bare
 * system()/fork()).
 */
#define _GNU_SOURCE
#include "daemon/wifi/private.h"

#include "shared/fsutil.h"
#include "shared/log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define WMT_WIFI_DEV   "/dev/wmtWifi"
#define WIFI_IFNAME    "wlan0"
#define UDHCPC_PIDFILE "/run/udhcpc-wlan0.pid"
#define WPA_CTRL_DIR   "/run/wpa_supplicant"
#define WPA_CTRL_SOCK  "/run/wpa_supplicant/wlan0"
#define SSH_AUTH_KEYS  "/opt3/musicOS/data/ssh/authorized_keys"
#define SSH_PIDFILE    "/run/dropbear.pid"

int wifi_ops_available(void) {
    struct stat st;
    return stat(WMT_WIFI_DEV, &st) == 0 ? 1 : 0;
}

static int netdev_exists(const char *ifname) {
    char p[128];
    snprintf(p, sizeof(p), "/sys/class/net/%s", ifname);
    struct stat st;
    return stat(p, &st) == 0 ? 1 : 0;
}

int wifi_ops_radio_on(void) {
    if (!wifi_ops_available()) return -1;
    if (!netdev_exists(WIFI_IFNAME)) {
        if (fsutil_write_text(WMT_WIFI_DEV, "1") != 0) {
            LOG_W("wifi", "write 1 to %s failed\n", WMT_WIFI_DEV);
            return -1;
        }
        for (int i = 0; i < 40; i++) {
            if (netdev_exists(WIFI_IFNAME)) break;
            usleep(100 * 1000);
        }
    }
    if (!netdev_exists(WIFI_IFNAME)) {
        LOG_W("wifi", "%s did not appear after wmtWifi on\n", WIFI_IFNAME);
        return -1;
    }
    char *const argv[] = { (char *)"ip", (char *)"link", (char *)"set",
                           (char *)WIFI_IFNAME, (char *)"up", NULL };
    (void)proc_run("/sbin/ip", argv, PROC_SPAWN_QUIET);
    return 0;
}

void wifi_ops_radio_off(void) {
    if (netdev_exists(WIFI_IFNAME)) {
        char *const fl[] = { (char *)"ip", (char *)"addr", (char *)"flush",
                             (char *)"dev", (char *)WIFI_IFNAME, NULL };
        (void)proc_run("/sbin/ip", fl, PROC_SPAWN_QUIET);
        char *const dn[] = { (char *)"ip", (char *)"link", (char *)"set",
                             (char *)WIFI_IFNAME, (char *)"down", NULL };
        (void)proc_run("/sbin/ip", dn, PROC_SPAWN_QUIET);
        (void)fsutil_write_text(WMT_WIFI_DEV, "0");
        for (int i = 0; i < 20 && netdev_exists(WIFI_IFNAME); i++)
            usleep(50 * 1000);
    }
}

int wifi_ops_start_wpa(const char *conf_path) {
    fsutil_mkdir_p(WPA_CTRL_DIR);
    struct stat st;
    if (stat(WPA_CTRL_SOCK, &st) == 0) return 0;

    const char *bin = "/usr/sbin/wpa_supplicant";
    if (access(bin, X_OK) != 0) bin = "/sbin/wpa_supplicant";
    if (access(bin, X_OK) != 0) {
        LOG_W("wifi", "wpa_supplicant binary not found\n");
        return -1;
    }
    char *const argv[] = {
        (char *)"wpa_supplicant", (char *)"-B",
        (char *)"-i", (char *)WIFI_IFNAME,
        (char *)"-D", (char *)"nl80211",
        (char *)"-c", (char *)conf_path,
        NULL
    };
    if (proc_run(bin, argv, PROC_SPAWN_QUIET) != 0) {
        LOG_W("wifi", "wpa_supplicant failed to start\n");
        return -1;
    }
    for (int i = 0; i < 30; i++) {
        if (stat(WPA_CTRL_SOCK, &st) == 0) return 0;
        usleep(100 * 1000);
    }
    LOG_W("wifi", "wpa_supplicant control socket did not appear\n");
    return -1;
}

void wifi_ops_stop_wpa(WifiWpaCtrl *ctrl) {
    if (ctrl) {
        char rep[32];
        size_t len = sizeof(rep);
        (void)wifi_wpa_ctrl_request(ctrl, "TERMINATE", rep, &len, 1000);
    }
    for (int i = 0; i < 20; i++) {
        struct stat st;
        if (stat(WPA_CTRL_SOCK, &st) != 0) break;
        usleep(50 * 1000);
    }
    unlink(WPA_CTRL_SOCK);
}

int wifi_ops_start_dhcp(void) {
    wifi_ops_stop_dhcp();
    const char *bin = "/sbin/udhcpc";
    if (access(bin, X_OK) != 0) bin = "/usr/sbin/udhcpc";
    if (access(bin, X_OK) != 0) return -1;
    /* -b: background if lease not immediately obtained;
     * -p: write pidfile so stop_dhcp/renew_dhcp can signal it.
     * Deliberately omit -R so stopping udhcpc does not release our lease. */
    char *const argv[] = {
        (char *)"udhcpc",
        (char *)"-i", (char *)WIFI_IFNAME,
        (char *)"-b",
        (char *)"-p", (char *)UDHCPC_PIDFILE,
        (char *)"-s", (char *)"/usr/share/udhcpc/default.script",
        NULL
    };
    return proc_spawn(bin, argv, PROC_SPAWN_DETACH | PROC_SPAWN_QUIET);
}

int wifi_ops_dhcp_running(void) {
    char buf[32];
    if (fsutil_read_text(UDHCPC_PIDFILE, buf, sizeof(buf)) <= 0) return 0;
    pid_t pid = (pid_t)atoi(buf);
    return (pid > 1 && kill(pid, 0) == 0) ? 1 : 0;
}

int wifi_ops_renew_dhcp(void) {
    char buf[32];
    if (fsutil_read_text(UDHCPC_PIDFILE, buf, sizeof(buf)) <= 0) return -1;
    pid_t pid = (pid_t)atoi(buf);
    if (pid <= 1) return -1;
    /* BusyBox udhcpc SIGUSR1 renews the lease in-place without calling
     * default.script deconfig (ifconfig wlan0 0.0.0.0). */
    return kill(pid, SIGUSR1) == 0 ? 0 : -1;
}

void wifi_ops_stop_dhcp(void) {
    char buf[32];
    if (fsutil_read_text(UDHCPC_PIDFILE, buf, sizeof(buf)) > 0) {
        pid_t pid = (pid_t)atoi(buf);
        if (pid > 1) {
            kill(pid, SIGTERM);
            for (int i = 0; i < 10 && kill(pid, 0) == 0; i++)
                usleep(50 * 1000);
            if (kill(pid, 0) == 0) kill(pid, SIGKILL);
        }
    }
    unlink(UDHCPC_PIDFILE);
}

int wifi_ops_read_ipv4(const char *ifname, char *out, size_t cap) {
    if (!ifname || !out || cap < 16) return -1;
    out[0] = '\0';
    struct ifaddrs *ifas = NULL;
    if (getifaddrs(&ifas) != 0) return -1;
    int found = -1;
    for (struct ifaddrs *ifa = ifas; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_name || !ifa->ifa_addr) continue;
        if (ifa->ifa_addr->sa_family != AF_INET) continue;
        if (strcmp(ifa->ifa_name, ifname) != 0) continue;
        struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
        if (inet_ntop(AF_INET, &sin->sin_addr, out, (socklen_t)cap)) {
            found = 0;
            break;
        }
    }
    freeifaddrs(ifas);
    return found;
}

int wifi_ops_read_mac(const char *ifname, char *out, size_t cap) {
    char path[128];
    snprintf(path, sizeof(path), "/sys/class/net/%s/address", ifname);
    if (fsutil_read_text(path, out, cap) > 0) return 0;
    out[0] = '\0';
    return -1;
}

int wifi_ops_ssh_has_keys(void) {
    struct stat st;
    return (stat(SSH_AUTH_KEYS, &st) == 0 && st.st_size > 0) ? 1 : 0;
}

int wifi_ops_ssh_running(void) {
    char buf[32];
    if (fsutil_read_text(SSH_PIDFILE, buf, sizeof(buf)) <= 0) return 0;
    pid_t pid = (pid_t)atoi(buf);
    return (pid > 1 && kill(pid, 0) == 0) ? 1 : 0;
}

int wifi_ops_ssh_apply(int want_on, int wifi_powered, char *err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    if (access("/usr/bin/musicos-ssh", X_OK) != 0) return 0;
    if (want_on && wifi_powered) {
        if (!wifi_ops_ssh_has_keys()) {
            if (err && err_cap)
                snprintf(err, err_cap, "@i18n:SSH_NO_KEYS|%s", SSH_AUTH_KEYS);
            return -1;
        }
        char *const argv[] = { (char *)"musicos-ssh", (char *)"start", NULL };
        int rc = proc_run("/usr/bin/musicos-ssh", argv, PROC_SPAWN_QUIET);
        if (rc != 0 && err && err_cap)
            snprintf(err, err_cap, "@i18n:SSH_START_ERR|%d", rc);
        return rc == 0 ? 0 : -1;
    }
    char *const argv[] = { (char *)"musicos-ssh", (char *)"stop", NULL };
    (void)proc_run("/usr/bin/musicos-ssh", argv, PROC_SPAWN_QUIET);
    return 0;
}
