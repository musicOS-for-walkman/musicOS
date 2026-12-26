/* tests/wifi_test.c - unit tests for Wi-Fi PBKDF2, scan parser, prefs,
 * sim backend, and Power generic mem inhibitor (ADR-0101).
 */
#define _GNU_SOURCE
#include "daemon/wifi/private.h"
#include "shared/power.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_pbkdf2(void) {
    char hex[65];
    /* IEEE 802.11i / RFC 6070 standard WPA2-PSK test vector:
     * ssid="IEEE", passphrase="password" -> f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e */
    assert(wifi_pbkdf2_psk_hex("IEEE", "password", hex) == 0);
    assert(strcmp(hex,
        "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e") == 0);

    /* Reject short (<8) or overly long (>63) passphrase */
    assert(wifi_pbkdf2_psk_hex("IEEE", "short", hex) != 0);
    assert(wifi_pbkdf2_psk_hex("", "password", hex) != 0);

    /* Pass-through valid 64-hex raw PSK (normalized lowercase) */
    const char *raw =
        "F42C6FC52DF0EBEF9EBB4B90B38A5F902E83FE1B135A70E23AED762E9710A12E";
    assert(wifi_pbkdf2_psk_hex("IEEE", raw, hex) == 0);
    assert(strcmp(hex,
        "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e") == 0);
}

static void test_scan_parser(void) {
    const char *raw =
        "bssid / frequency / signal level / flags / ssid\n"
        "9c:05:d6:ce:8a:36\t2412\t-33\t[WPA2-PSK-CCMP][ESS]\tUBNT IoT\n"
        "28:70:4e:86:68:2e\t2412\t-56\t[WPA2-PSK-CCMP][ESS]\tUBNT IoT\n"
        "a2:05:d6:ce:8a:36\t2412\t-33\t[WPA2-EAP-SHA256-CCMP][ESS]\tCorp-EAP\n"
        "aa:05:d6:ce:8a:36\t2412\t-40\t[WPA2-PSK-CCMP][SAE-H2E][ESS]\tHome-WiFi\n"
        "bb:05:d6:ce:8a:36\t2437\t-35\t[WPA2-SAE-CCMP][ESS]\tPure WPA3\n"
        "cc:05:d6:ce:8a:36\t2462\t-50\t[ESS]\tOpen Guest\n"
        "a6:05:d6:ce:8a:36\t2412\t-30\t[WPA2-PSK-CCMP][ESS]\t\n";

    WifiSavedNetwork saved[1] = {
        { .ssid = "Home-WiFi", .security = WIFI_SEC_WPA2_WPA3, .enabled = 1 }
    };
    WifiNetwork out[16];
    int n = wifi_parse_scan_results(raw, saved, 1, "Home-WiFi", out, 16);
    /* Hidden empty SSID dropped; duplicate UBNT IoT collapsed -> 5 entries */
    assert(n == 5);
    /* Connected saved AP sorted first */
    assert(strcmp(out[0].ssid, "Home-WiFi") == 0);
    assert(out[0].connected == 1 && out[0].saved == 1);
    assert(out[0].security == WIFI_SEC_WPA2_WPA3 && out[0].supported == 1);

    int seen_iot = 0, seen_wpa3 = 0, seen_eap = 0, seen_open = 0;
    for (int i = 0; i < n; i++) {
        if (strcmp(out[i].ssid, "UBNT IoT") == 0) {
            seen_iot = 1;
            assert(out[i].rssi == -33); /* kept strongest BSSID */
            assert(out[i].security == WIFI_SEC_WPA2_PSK && out[i].supported == 1);
        } else if (strcmp(out[i].ssid, "Pure WPA3") == 0) {
            seen_wpa3 = 1;
            assert(out[i].security == WIFI_SEC_WPA3_ONLY && out[i].supported == 0);
        } else if (strcmp(out[i].ssid, "Corp-EAP") == 0) {
            seen_eap = 1;
            assert(out[i].security == WIFI_SEC_EAP && out[i].supported == 0);
        } else if (strcmp(out[i].ssid, "Open Guest") == 0) {
            seen_open = 1;
            assert(out[i].security == WIFI_SEC_OPEN && out[i].supported == 1);
        }
    }
    assert(seen_iot && seen_wpa3 && seen_eap && seen_open);
}

static void test_prefs_and_sim(void) {
    char tmpdir[] = "/tmp/musicos-wifi-test-XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);
    char dbpath[256];
    snprintf(dbpath, sizeof(dbpath), "%s/music.db", tmpdir);
    setenv("MUSICOS_DB_PATH", dbpath, 1);

    WifiPrefs p = { .enabled = 0, .keep_awake = 1, .ssh_enabled = 1 };
    assert(wifi_prefs_save(&p) == 0);
    WifiPrefs loaded;
    wifi_prefs_load(&loaded);
    assert(loaded.enabled == 0 && loaded.keep_awake == 1 && loaded.ssh_enabled == 1);

    assert(wifi_backend_start() == 0);
    WifiSnapshot s;
    wifi_backend_snapshot(&s);
    assert(s.available == 1 && s.powered == 0 && s.keep_awake == 1);
    assert(wifi_backend_keep_awake_active() == 0);

    assert(wifi_backend_set_powered(1) == 0);
    assert(wifi_backend_keep_awake_active() == 1);
    /* Reject unsupported WPA3-only */
    assert(wifi_backend_request_connect("Office-WPA3", "password123") != 0);
    /* Connect to WPA2/WPA3 mixed */
    assert(wifi_backend_request_connect("Studio-2.4G", "password123") == 0);
    usleep(500 * 1000);
    wifi_backend_snapshot(&s);
    assert(s.connected == 1 && strcmp(s.ssid, "Studio-2.4G") == 0);
    assert(strcmp(s.ip, "192.168.1.42") == 0);
    assert(s.ssh_running == 1);

    /* Suspend & resume */
    wifi_backend_suspend();
    wifi_backend_snapshot(&s);
    assert(s.powered == 0 && s.connected == 0);
    wifi_backend_resume();
    wifi_backend_snapshot(&s);
    assert(s.powered == 1);
    wifi_backend_shutdown();
}

static int g_autosleep_calls = 0;
static int fake_autosleep_set(int on) { g_autosleep_calls += on ? 1 : 0; return 0; }
static int fake_wake_lock(const char *n) { (void)n; return 0; }
static int fake_wake_unlock(const char *n) { (void)n; return 0; }
static int fake_alarm_arm(int64_t e) { (void)e; return 0; }
static int fake_alarm_cancel(void) { return 0; }
static int fake_batt(PowerBattery *b) {
    b->present = 1; b->capacity = 80; b->voltage_uv = 4000000;
    b->charging = 0; b->external_power = 0;
    return 0;
}

static void test_power_mem_inhibitor(void) {
    PowerConfig cfg;
    power_config_defaults(&cfg);
    cfg.auto_suspend = 1;
    cfg.dim_after_s = 10;
    cfg.screen_off_after_s = 15;
    PowerHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    PowerPlatform plat;
    memset(&plat, 0, sizeof(plat));
    plat.autosleep_set = fake_autosleep_set;
    plat.wake_lock = fake_wake_lock;
    plat.wake_unlock = fake_wake_unlock;
    plat.alarm_arm = fake_alarm_arm;
    plat.alarm_cancel = fake_alarm_cancel;
    plat.battery_read = fake_batt;
    plat.name = "test";

    Power *p = power_create(&cfg, &hooks, &plat);
    assert(p != NULL);
    assert(power_mem_inhibited(p) == 0);
    assert(power_inhibit_mem(p, "wifi_keep_awake") == 0);
    assert(power_inhibit_mem(p, "wifi_keep_awake") == 0); /* refcount = 2 */
    assert(power_mem_inhibited(p) == 1);

    /* Advance well past screen_off (15s) + 10s grace: autosleep must NOT arm */
    g_autosleep_calls = 0;
    for (uint64_t t = 0; t <= 45000; t += 1000) power_tick(p, t);
    assert(power_state(p) == POWER_SCREEN_OFF);
    assert(g_autosleep_calls == 0);

    /* Release once -> still inhibited (refcount = 1) */
    assert(power_uninhibit_mem(p, "wifi_keep_awake") == 0);
    assert(power_mem_inhibited(p) == 1);
    /* Release twice -> uninhibited, autosleep arms after 10s grace */
    assert(power_uninhibit_mem(p, "wifi_keep_awake") == 0);
    assert(power_mem_inhibited(p) == 0);
    for (uint64_t t = 46000; t <= 65000; t += 1000) power_tick(p, t);
    assert(g_autosleep_calls > 0);
    power_destroy(p);
}

int main(void) {
    test_pbkdf2();
    test_scan_parser();
    test_prefs_and_sim();
    test_power_mem_inhibitor();
    printf("wifi_test: OK (pbkdf2/scan_parser/prefs_sim/power_mem_inhibitor)\n");
    return 0;
}
