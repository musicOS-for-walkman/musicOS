/* mf_view.h - the committed, read-only state projection (ADR-0100 D4).
 *
 * `mf_view()` returns a pointer to the currently committed view.  It is 100%
 * in-memory and O(1): no socket I/O, no allocation, no lock.  The pointer
 * stays valid until mf_close(); its contents change only inside mf_tick() or
 * during the resync commit, and the SDK updates it in place.
 *
 * During MF_SYNC_RESYNCING the previous complete view stays readable (no
 * cleared library, no song = -1) and view->sync_state flips so the UI can
 * freeze media writes and show a recovery hint (ADR-0100 D3).
 *
 * Peripherals (route / storage / BT / BT sink / USB DAC / EQ / display /
 * settings) are refreshed by the SDK with throttled non-blocking reads, so a
 * rendering loop never has to poll those methods itself.
 *
 * Frozen: ADR-0100 Phase 2b (2026-12-13).  Phase 2a/2b exercised this
 * header from a headless CLI and a non-LVGL reference frontend; no
 * signature change was needed.  Changing it now requires a new ADR.
 *
 * Phase 3 addendum (2026-12-14): MfRouteView gained the read-only
 * mix_active/mix_bits/mix_rate fields; documented in ADR-0100 Phase 3d.
 * MfStorageView also gained internal_used_bytes/internal_total_bytes for the
 * separate internal volume reported by storage.get ("internal" object; older
 * daemons omit it and both fields stay zero).
 */
#ifndef MUSICOS_FRONTEND_MF_VIEW_H
#define MUSICOS_FRONTEND_MF_VIEW_H

#include <stdbool.h>
#include <stdint.h>

#include "musicos_frontend/mf_types.h"

#define MF_MAX_PCM_DEVICE 64
#define MF_MAX_BT_ADDR 18
#define MF_MAX_BT_NAME 64
#define MF_MAX_EXT_STATE 24
#define MF_MAX_EXT_ERROR 160
#define MF_MAX_BT_DEVICES 64
#define MF_MAX_BTSINK_PEERS 8
#define MF_MAX_SETTINGS 64
#define MF_MAX_SETTING_GROUP 32
#define MF_MAX_SETTING_KEY 64
#define MF_MAX_SETTING_TITLE 64
#define MF_MAX_SETTING_LABEL 32
#define MF_MAX_SETTING_VALUES 8
#define MF_EQ_BANDS 5

/* Playback mode names are the wire names; the SDK parses them into this
 * enum and never leaks strings into hot rendering code. */
typedef enum MfPlayMode {
    MF_MODE_PAUSE = 0,
    MF_MODE_SEQ = 1,
    MF_MODE_SHUFFLE = 2,
    MF_MODE_ONE = 3
} MfPlayMode;

typedef struct MfPlaybackView {
    int32_t song;                  /* library index of the current track, -1 when idle */
    char title[MF_MAX_TITLE];
    char artist[MF_MAX_ARTIST];
    char album[MF_MAX_ALBUM];
    char path[MF_MAX_PATH];
    MfPlayMode mode;
    bool playing;
    bool seeking;
    int64_t position_ms;
    int64_t duration_ms;
} MfPlaybackView;

/* Queue summary.  The row list is projected through mf_library.h; the SDK
 * keeps the row order private so callers cannot do raw library-index math. */
typedef struct MfQueueView {
    int32_t count;
    int32_t pos;
    int32_t custom;
    uint32_t generation;
    uint64_t epoch;
    bool shuffled;
    char label[MF_MAX_LABEL];
    MfQueueOrigin origin;          /* page it was started from; kind 0 = none */
} MfQueueView;

typedef struct MfVolumeView {
    int32_t value;                 /* 0..120 hardware volume axis */
    bool loudness;
    bool mix_active;
} MfVolumeView;

typedef struct MfPowerView {
    bool present;                  /* the daemon exposed a power object */
    char state[24];                /* "active" / "dim" / "off" / "" */
    int32_t backlight;             /* percent */
    int32_t battery_capacity;      /* -1 when unknown */
    int32_t battery_mv;            /* -1 when unknown */
    bool charging;
    bool screen_on;                /* last requested/acknowledged screen state */
    bool suspend_pending;          /* a power.suspend_resume is in flight */
} MfPowerView;

/* Persistent power.conf fields (power.get / power.set_config). */
typedef struct MfPowerConfig {
    int32_t dim_after_s;
    int32_t screen_off_after_s;
    int32_t screen_off_on_power_s;
    int32_t auto_shutdown_s;
    int32_t playback_counts_as_activity;
    int32_t auto_suspend;
    int32_t long_press_ms;
    int32_t perf_mode;
    int32_t backlight_pct;
    int32_t vis_high_fps;
    int32_t vis_keep_awake;
    int32_t low_battery_warn_pct;
    int32_t low_battery_off_pct;
    int32_t low_battery_off_mv;
    int32_t low_battery_off_delay_s;
} MfPowerConfig;

typedef struct MfPowerConfigView {
    bool present;
    MfPowerConfig config;
} MfPowerConfigView;

typedef struct MfLibrarySummaryView {
    int64_t tracks;
    int64_t visible;
    bool scanning;
    int32_t scan_done;
    int32_t scan_total;
} MfLibrarySummaryView;

/* Output routing and the two mixer faders (route.get). */
typedef struct MfRouteView {
    bool present;
    char pcm[MF_MAX_PCM_DEVICE];
    char bt_output[MF_MAX_BT_ADDR];
    bool headphone;
    bool external;
    int32_t sink_mode;
    int32_t mix_local;             /* Q20 gain */
    int32_t mix_external;          /* Q20 gain */
    bool mix_active;               /* audio.set_mix state */
    int32_t mix_bits;              /* externally visible mix format */
    int32_t mix_rate;
} MfRouteView;

/* SD card / USB mass-storage state (storage.get). */
typedef struct MfStorageView {
    bool present;
    bool sd_present;
    bool sd_mounted;
    int32_t auto_mount;
    bool adbd_running;
    bool usb_present;
    bool ums_supported;
    bool ums_active;
    /* `used_bytes`/`total_bytes` are the SD card (storage.get "sd").  The
     * internal volume is a separate filesystem (the device's /contents), so
     * storage.get also carries an "internal" object; older daemons omit it
     * and these stay zero.  Additive fields (ADR-0100 Phase 3 addendum). */
    int64_t used_bytes;
    int64_t total_bytes;
    int64_t internal_used_bytes;
    int64_t internal_total_bytes;
} MfStorageView;

/* On-demand /opt3 (or host state dir) breakdown (system.opt_usage). */
typedef struct MfOptUsageView {
    bool present;
    bool available;
    char root[128];
    int64_t total_bytes;
    int64_t used_bytes;
    int64_t free_bytes;
    int64_t firmware_bytes;
    int64_t cache_bytes;
    int64_t library_bytes;
    int64_t addons_bytes;
    int64_t settings_bytes;
    int64_t system_bytes;
} MfOptUsageView;

typedef struct MfBtDevice {
    char address[MF_MAX_BT_ADDR];
    char name[MF_MAX_BT_NAME];
    bool paired;
    bool connected;
    bool a2dp_sink;
    bool a2dp_source;
    int32_t rssi;
} MfBtDevice;

/* Bluetooth adapter / A2DP source state (bt.get + bt.changed). */
typedef struct MfBtView {
    bool present;
    char state[MF_MAX_EXT_STATE];      /* off/ready/scanning/connected/... */
    bool powered;
    bool pairable;
    bool discoverable;
    bool discovering;
    char adapter[MF_MAX_BT_ADDR];
    char adapter_name[MF_MAX_BT_NAME];
    char current[MF_MAX_BT_ADDR];      /* connected peer, "" when none */
    char source_addr[MF_MAX_BT_ADDR];  /* peer owning the A2DP source PCM */
    bool source_connected;
    char codec[MF_MAX_CODEC];
    char available_codecs[64];
    char preferred_codec[16];
    char ldac_quality[16];
    int32_t auto_off_s;
    int32_t sample_rate;
    int32_t delay_ms;
    int32_t volume;                    /* BlueALSA PCM level 0..127 */
    bool volume_valid;
    bool sink_connected;
    bool sink_running;
    char sink_addr[MF_MAX_BT_ADDR];
    char sink_codec[MF_MAX_CODEC];
    char addon_pending[16];            /* "none" | "install" | "remove" */
    char addon_file[64];               /* drop-in filename when pending */
    int64_t addon_size;                /* byte size for install drop-in */
    bool addon_busy;                   /* true while apply-install/remove runs */
    char addon_result[16];             /* "none"|"installed"|"removed"|"discarded"|"failed" */
    int32_t addon_result_seq;          /* monotonic counter per decision outcome */
    char addon_error[128];             /* failure/rejection detail */
    int32_t device_count;
    MfBtDevice devices[MF_MAX_BT_DEVICES];
    char error[MF_MAX_EXT_ERROR];
} MfBtView;

#define MF_MAX_WIFI_SSID 64
#define MF_MAX_WIFI_BSSID 18
#define MF_MAX_WIFI_IP 46
#define MF_MAX_WIFI_MAC 18
#define MF_MAX_WIFI_NETWORKS 32
#define MF_MAX_WIFI_SAVED 16

typedef struct MfWifiNetwork {
    char ssid[MF_MAX_WIFI_SSID];
    char bssid[MF_MAX_WIFI_BSSID];
    int32_t freq_mhz;
    int32_t rssi;
    char security[16];          /* open/wep/wpa_psk/wpa2_psk/wpa2_wpa3/wpa3_only/eap */
    bool supported;
    bool saved;
    bool connected;
} MfWifiNetwork;

typedef struct MfWifiSaved {
    char ssid[MF_MAX_WIFI_SSID];
    char security[16];
    bool enabled;
} MfWifiSaved;

/* CONSYS Wi-Fi & wireless SSH state (wifi.get + wifi.changed, ADR-0101). */
typedef struct MfWifiView {
    bool present;
    bool available;
    char state[MF_MAX_EXT_STATE];
    bool powered;
    bool scanning;
    bool connected;
    bool keep_awake;
    bool ssh_enabled;
    bool ssh_running;
    bool ssh_has_keys;
    char ssid[MF_MAX_WIFI_SSID];
    char bssid[MF_MAX_WIFI_BSSID];
    char ip[MF_MAX_WIFI_IP];
    char mac[MF_MAX_WIFI_MAC];
    int32_t freq_mhz;
    int32_t rssi;
    int32_t link_speed_mbps;
    int32_t network_count;
    MfWifiNetwork networks[MF_MAX_WIFI_NETWORKS];
    int32_t saved_count;
    MfWifiSaved saved[MF_MAX_WIFI_SAVED];
    char error[MF_MAX_EXT_ERROR];
} MfWifiView;

#define MF_MAX_AIRPLAY_ID 32
#define MF_MAX_AIRPLAY_NAME 64
#define MF_MAX_AIRPLAY_IP 46
#define MF_MAX_AIRPLAY_MODEL 48
#define MF_MAX_AIRPLAY_DEVICES 16

typedef struct MfAirplayDevice {
    char id[MF_MAX_AIRPLAY_ID];
    char name[MF_MAX_AIRPLAY_NAME];
    char ip[MF_MAX_AIRPLAY_IP];
    int32_t port;
    char model[MF_MAX_AIRPLAY_MODEL];
    int32_t acl;
    bool requires_pw;
    bool is_airplay2;
    bool connected;
} MfAirplayDevice;

/* AirPlay 2 Sender state (airplay.get + airplay.changed, ADR-0102). */
typedef struct MfAirplayView {
    bool present;
    bool available;
    char state[MF_MAX_EXT_STATE];
    bool enabled;
    bool scanning;
    bool connecting;
    bool connected;
    bool streaming;
    char current_id[MF_MAX_AIRPLAY_ID];
    char current_name[MF_MAX_AIRPLAY_NAME];
    char current_ip[MF_MAX_AIRPLAY_IP];
    int32_t current_port;
    char codec[MF_MAX_CODEC];
    int32_t sample_rate;
    int32_t volume;
    int32_t device_count;
    MfAirplayDevice devices[MF_MAX_AIRPLAY_DEVICES];
    char error[MF_MAX_EXT_ERROR];
} MfAirplayView;

/* An app that waits for a sync request from this device (RFC-0008). */
#define MF_MAX_SYNC_HOSTS 8
typedef struct MfSyncHost {
    char id[32];
    char name[64];
    bool ready;                     /* connected and waiting now */
    bool expired;                   /* has to be paired again */
    int64_t last_seen;              /* unix seconds; 0 while connected */
} MfSyncHost;

/* The current or last request.  state: "" (none) | "waiting" | "syncing" |
 * "confirm" (the app asks on the computer) | "done" | "failed".
 * reason, for "failed": "no_answer" | "lost" | "storage" | "cancelled" |
 * "revoked" | "app" (message is the app's own text). */
typedef struct MfSyncRequest {
    char host_id[32];
    char name[64];
    char state[16];
    char reason[16];
    char message[96];
    int32_t done;
    int32_t total;                  /* 0 = not known */
} MfSyncRequest;

/* Web / MCP HTTP service state (web.get + web.changed, ADR-0103). */
typedef struct MfWebView {
    bool present;
    bool available;
    char mode[16];                  /* "off" | "lan" | "tunnel" */
    bool running;
    bool high_security;
    int32_t port;
    char lan_ip[46];
    char hostname[64];
    char url[128];
    char mdns_url[128];
    bool pair_active;
    char pair_code[16];
    char pair_url[160];
    int32_t pair_remaining_s;
    bool confirm_pending;
    char confirm_id[48];
    char confirm_kind[16];          /* "agent" | "manual" */
    char confirm_name[64];
    char confirm_scopes[64];
    char confirm_code[16];
    char confirm_source[64];
    int32_t confirm_remaining_s;
    bool lease_active;
    int32_t lease_remaining_s;
    bool quiescing;
    char error[128];
    int32_t sync_host_count;
    MfSyncHost sync_hosts[MF_MAX_SYNC_HOSTS];
    MfSyncRequest sync_request;
} MfWebView;

typedef struct MfBtSinkPeer {
    char name[MF_MAX_BT_NAME];
    char address[MF_MAX_BT_ADDR];
    bool connected;
} MfBtSinkPeer;

/* A2DP receiver mode (btsink.get). */
typedef struct MfBtSinkView {
    bool present;
    bool available;
    char state[MF_MAX_EXT_STATE];
    char device[MF_MAX_BT_NAME];
    char address[MF_MAX_BT_ADDR];
    char codec[MF_MAX_CODEC];
    char title[96];
    char artist[96];
    char album[96];
    char play_status[16];
    int32_t position_ms;
    int32_t duration_ms;
    int32_t sample_rate;
    int32_t channels;
    int32_t buffer_ms;
    int32_t delay_ms;
    int32_t dropped;
    int32_t xrun;
    int32_t uptime_s;
    int32_t data_mb;
    int32_t level;
    bool playing;
    char error[96];
    char adapter_name[MF_MAX_BT_NAME];
    bool discoverable;
    bool transport_ready;
    bool endpoint_ready;
    bool bluealsa_present;
    int32_t peer_count;
    MfBtSinkPeer peers[MF_MAX_BTSINK_PEERS];
} MfBtSinkView;

/* USB DAC (UAC) mode (usbdac.get). */
typedef struct MfUsbDacView {
    bool present;
    bool available;
    char state[MF_MAX_EXT_STATE];
    char host[MF_MAX_BT_NAME];
    int32_t usb_speed;
    int32_t uptime_s;
    bool charging;
    int32_t rate;
    int32_t bits;
    int32_t channels;
    char format[MF_MAX_CODEC];
    int32_t buffer_ms;
    int32_t latency_ms;
    int32_t level;
    int32_t xrun;
    int32_t data_mb;
    char alt[48];
    char endpoint[64];
    char host_detail[96];
    char error[96];
} MfUsbDacView;

typedef enum MfEqBandType {
    MF_EQ_TYPE_LOW_SHELF = 0,
    MF_EQ_TYPE_PEAK = 1,
    MF_EQ_TYPE_HIGH_SHELF = 2,
    MF_EQ_TYPE_NOTCH = 3,
    MF_EQ_TYPE_ALL_PASS = 4
} MfEqBandType;

typedef struct MfEqBand {
    int32_t index;
    MfEqBandType type;
    double fc;                     /* Hz */
    double q;
    double gain_db;
    bool on;
} MfEqBand;

/* Hardware EQ curve (eq.get / eq.changed). */
typedef struct MfEqView {
    bool present;
    bool available;
    int32_t state;                  /* 0=unavailable, 1=ready, 2=applied, 3=error */
    char message[192];
    bool has_stock;
    double applied_comp_db;
    int32_t family;                 /* 0 = 44.1 kHz, 1 = 48 kHz */
    int32_t view;                   /* 0 = simple, 1 = pro */
    bool preamp_auto;
    double preamp_db;
    bool dirty;
    int32_t band_count;
    MfEqBand bands[MF_EQ_BANDS];
} MfEqView;

typedef struct MfDisplayConfig {
    int32_t hw_accel;
    int32_t home;
    int32_t browser;
    int32_t playlist;
    int32_t settings;
    int32_t visualizer;
} MfDisplayConfig;

typedef struct MfDisplayView {
    bool present;
    MfDisplayConfig config;
} MfDisplayView;

typedef struct MfRegionView {
    bool present;
    char timezone[48];
    char locale[16];
    bool clock_24h;
    bool statusbar_clock;
    bool ntp_auto;
    bool ntp_syncing;
    int64_t ntp_last_ok;
    char ntp_error[96];
} MfRegionView;

typedef enum MfSettingType {
    MF_SETTING_BOOL = 0,
    MF_SETTING_INT = 1,
    MF_SETTING_ENUM = 2
} MfSettingType;

typedef struct MfSettingItem {
    char group[MF_MAX_SETTING_GROUP];
    char key[MF_MAX_SETTING_KEY];
    char title[MF_MAX_SETTING_TITLE];
    MfSettingType type;
    int32_t min;
    int32_t max;
    int32_t value;
    int32_t value_count;
    int32_t values[MF_MAX_SETTING_VALUES];
    char labels[MF_MAX_SETTING_VALUES][MF_MAX_SETTING_LABEL];
} MfSettingItem;

/* Data-driven settings page model (settings.schema). */
typedef struct MfSettingsSchema {
    bool present;
    int32_t count;
    MfSettingItem items[MF_MAX_SETTINGS];
} MfSettingsSchema;

typedef struct MfView {
    MfSyncState sync_state;
    MfDirtyFlags dirty;            /* accumulated since the last VIEW_COMMITTED */
    uint64_t seq;                  /* event watermark of this committed view */
    MfCommitPoint commit;
    MfPlaybackView playback;
    MfQueueView queue;
    MfVolumeView volume;
    MfPowerView power;
    MfPowerConfigView power_config;
    MfLibrarySummaryView library;
    MfRouteView route;
    MfStorageView storage;
    MfOptUsageView opt_usage;
    MfBtView bt;
    MfWifiView wifi;
    MfAirplayView airplay;
    MfWebView web;
    MfBtSinkView btsink;
    MfUsbDacView usbdac;
    MfEqView eq;
    MfDisplayView display;
    MfRegionView region;
    MfSettingsSchema settings;
} MfView;


/* Never NULL for a live client.  Read-only; do not cast away const. */
const MfView *mf_view(const MfClient *mf);

#endif /* MUSICOS_FRONTEND_MF_VIEW_H */
