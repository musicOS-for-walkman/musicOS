/* settings.h - full-screen, hierarchical musicOS settings overlay.
 *
 * The settings UI is deliberately independent from the media-library
 * implementation.  It renders a stack of pages and asks the host for live
 * status through SettingsHooks; the destructive/background actions are hooks
 * too.  Until the scanner work lands, ui.c leaves the action hooks NULL and
 * the rows explain that the backend is not wired yet.
 *
 * Page names accepted by settings_ui_open():
 *   root, about, storage, ignored, stats, region, usb, usb-dac,
 *   bluetooth, rebuild, device-info, advanced
 */
#ifndef PLAYER_SETTINGS_H
#define PLAYER_SETTINGS_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/page/home_tiles.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "shared/power.h"
#include "shared/display_config.h"
#include "musicos_frontend/mf_dsp.h"

typedef struct SettingsUI SettingsUI;


/* Snapshot supplied by the host once per second while settings is visible. */
#define SETTINGS_BT_MAX 64
#define SETTINGS_BT_ADDR 18
#define SETTINGS_BT_NAME 64

typedef struct {
    char address[SETTINGS_BT_ADDR];
    char name[SETTINGS_BT_NAME];
    int paired;
    int connected;
    int a2dp_sink;
    int a2dp_source;
    int rssi;
} SettingsBtDevice;

typedef struct {
    int available;
    int initializing;
    int powered;
    int scanning;
    int pairing;
    int connecting;
    int connected;
    char current[SETTINGS_BT_ADDR];
    char current_name[SETTINGS_BT_NAME];
    int sink_connected;
    char sink_addr[SETTINGS_BT_ADDR];
    char codec[16];
    char available_codecs[64];
    char preferred_codec[16];
    char ldac_quality[16];
    int sample_rate;
    int delay_ms;
    int device_count;
    SettingsBtDevice devices[SETTINGS_BT_MAX];
    int auto_off_s;
    char error[128];
} SettingsBtStatus;

#define SETTINGS_WIFI_MAX   16
#define SETTINGS_WIFI_SSID  64

typedef struct {
    char ssid[SETTINGS_WIFI_SSID];
    int rssi;
    char security[16];
    int supported;
    int saved;
    int connected;
} SettingsWifiNetwork;

typedef struct {
    int available;
    char state[24];
    int powered;
    int scanning;
    int connected;
    int keep_awake;
    int ssh_enabled;
    int ssh_running;
    int ssh_has_keys;
    char ssid[SETTINGS_WIFI_SSID];
    char ip[46];
    char mac[18];
    int freq_mhz;
    int rssi;
    int link_speed_mbps;
    int network_count;
    SettingsWifiNetwork networks[SETTINGS_WIFI_MAX];
    char error[128];
} SettingsWifiStatus;

#define SETTINGS_AIRPLAY_MAX   16
#define SETTINGS_AIRPLAY_ID    32
#define SETTINGS_AIRPLAY_NAME  64

typedef struct {
    char id[SETTINGS_AIRPLAY_ID];
    char name[SETTINGS_AIRPLAY_NAME];
    char ip[46];
    int port;
    char model[48];
    int acl;
    int requires_pw;
    int is_airplay2;
    int connected;
} SettingsAirplayDevice;

typedef struct {
    int available;
    char state[24];
    int enabled;
    int scanning;
    int connecting;
    int connected;
    int streaming;
    char current_id[SETTINGS_AIRPLAY_ID];
    char current_name[SETTINGS_AIRPLAY_NAME];
    char current_ip[46];
    int current_port;
    char codec[16];
    int sample_rate;
    int volume;
    int device_count;
    SettingsAirplayDevice devices[SETTINGS_AIRPLAY_MAX];
    char error[128];
} SettingsAirplayStatus;

typedef struct {
    int available;
    char mode[16];          /* "off" | "lan" | "tunnel" */
    int running;
    int high_security;
    int port;
    char lan_ip[46];
    char hostname[64];
    char url[128];
    char mdns_url[128];
    int pair_active;
    char pair_code[16];
    char pair_url[160];
    int pair_remaining_s;
    int lease_active;
    int lease_remaining_s;
    int quiescing;
    char error[128];
} SettingsWebStatus;

typedef struct {
    int internal_tracks;
    int sd_tracks;
    int scanning;
    int scan_done;
    int scan_total;
    int sd_mounted;
    int sd_present;
    int usb_present;
    int ums_supported;
    int ums_active;
    int adbd_running;
    unsigned long long internal_used;
    unsigned long long internal_total;
    unsigned long long sd_used;
    unsigned long long sd_total;
    char db_path[160];
} SettingsStatus;

typedef struct {
    char timezone[48];
    char locale[16];
    int clock_24h;
    int statusbar_clock;
    int ntp_auto;
    int ntp_syncing;
    long long ntp_last_ok;
    char ntp_error[96];
} SettingsRegionStatus;

typedef struct {
    int present;
    int available;
    char root[128];
    unsigned long long total_bytes;
    unsigned long long used_bytes;
    unsigned long long free_bytes;
    unsigned long long firmware_bytes;
    unsigned long long cache_bytes;
    unsigned long long library_bytes;
    unsigned long long addons_bytes;
    unsigned long long settings_bytes;
    unsigned long long system_bytes;
} SettingsOptUsage;

#define SETTINGS_OPT_RESET_CACHE    (1u << 0)
#define SETTINGS_OPT_RESET_LIBRARY  (1u << 1)
#define SETTINGS_OPT_RESET_ADDONS   (1u << 2)
#define SETTINGS_OPT_RESET_SETTINGS (1u << 3)

typedef struct {
    /* The overlay hides itself first, then calls on_close so the host can drop
     * its page-depth bookkeeping. */
    void (*on_close)(void *ctx);
    void (*on_toast)(void *ctx, const char *text);
    void (*get_status)(void *ctx, SettingsStatus *out);
    void (*get_bt)(void *ctx, SettingsBtStatus *out);
    void (*get_wifi)(void *ctx, SettingsWifiStatus *out);
    void (*get_airplay)(void *ctx, SettingsAirplayStatus *out);
    void (*get_web)(void *ctx, SettingsWebStatus *out);
    void (*get_region)(void *ctx, SettingsRegionStatus *out);

    /* Action hooks.  Return 1 when the action was started, 0 when it was
     * already in progress, and -1 when the backend is unavailable. */
    int (*start_scan)(void *ctx);
    int (*rebuild_db)(void *ctx);
    int (*mount_sd)(void *ctx);
    int (*unmount_sd)(void *ctx);
    int (*get_auto_mount)(void *ctx);
    int (*set_auto_mount)(void *ctx, int on);
    int (*get_persist_playback)(void *ctx);
    int (*set_persist_playback)(void *ctx, int on);
    int (*get_volume_step)(void *ctx);
    int (*set_volume_step)(void *ctx, int step);
    /* Headphone DAC gain table: 0 = normal, 1 = high; applies immediately. */
    int (*get_high_gain)(void *ctx);
    int (*set_high_gain)(void *ctx, int on);
    int (*get_loudness)(void *ctx);
    int (*set_loudness)(void *ctx, int on);
    /* Loudness target per output route (ADR-0087): route 0 = local playback
     * (3.5 / 4.4 / BT source), 1 = USB DAC, 2 = A2DP sink.  Values are
     * -16 / -14 / -12 LUFS, or 0 for off.  set persists and applies. */
    int (*get_loudness_target)(void *ctx, int route);
    int (*set_loudness_target)(void *ctx, int route, int lufs);
    int (*get_balance)(void *ctx);
    int (*set_balance)(void *ctx, int balance);
    int (*get_mono)(void *ctx);
    int (*set_mono)(void *ctx, int on);
    int (*set_adbd)(void *ctx, int on);
    /* USB DAC latency (buffer_ms).  get returns the persisted value; set
     * applies and persists it, returning the applied ms or -1. */
    int (*get_usbdac_latency)(void *ctx);
    int (*set_usbdac_latency)(void *ctx, int ms);
    /* USB mass storage.  start expects the host side (audio/library/SD
     * unmount) to have been released; returns 1 started, 0 busy, -1 error.
     * On 1 it may fill `note` with a non-empty advisory (the internal LUN is
     * exported read-only); the page shows it instead of the plain toast.
     * stop returns 1 stopped/busy, 0 already off, -1 error. */
    int (*ums_start)(void *ctx, char *note, size_t notelen);
    int (*ums_stop)(void *ctx);

    /* Bluetooth.  Actions must be non-blocking; progress is observed through
     * get_bt.  Return 0 when queued, 1 when already done/in progress, -1 when
     * unavailable. */
    int (*bt_scan)(void *ctx);
    /* Stop the scan started by bt_scan.  Returns 0 when a scan was active and
     * is being stopped, -1 when there is nothing to stop. */
    int (*bt_scan_stop)(void *ctx);
    int (*bt_pair)(void *ctx, const char *address);
    int (*bt_connect)(void *ctx, const char *address);
    int (*bt_disconnect)(void *ctx);
    int (*bt_set_powered)(void *ctx, int on);
    int (*bt_forget)(void *ctx, const char *address);
    int (*bt_set_auto_off)(void *ctx, int seconds);
    int (*bt_set_codec)(void *ctx, const char *codec, const char *ldac_quality);
    /* Leave Settings for the main-menu receiver page (mode owner). */
    void (*open_btsink)(void *ctx);

    /* Wi-Fi & wireless SSH (ADR-0101). */
    int (*wifi_set_powered)(void *ctx, int on);
    int (*wifi_scan)(void *ctx);
    int (*wifi_connect)(void *ctx, const char *ssid, const char *psk);
    int (*wifi_disconnect)(void *ctx);
    int (*wifi_forget)(void *ctx, const char *ssid);
    int (*wifi_set_keep_awake)(void *ctx, int on);
    int (*wifi_set_ssh)(void *ctx, int on);

    /* AirPlay 2 Sender (ADR-0102). */
    int (*airplay_set_enabled)(void *ctx, int on);
    int (*airplay_scan)(void *ctx);
    int (*airplay_connect)(void *ctx, const char *id, const char *pin);
    int (*airplay_disconnect)(void *ctx);

    /* Web / MCP HTTP service (ADR-0103). */
    int (*web_set_mode)(void *ctx, const char *mode);
    int (*web_set_high_security)(void *ctx, int on);
    int (*web_pair_start)(void *ctx);
    int (*web_pair_stop)(void *ctx);
    int (*web_revoke_all)(void *ctx);

    /* Region, timezone, locale, clock format and NTP sync (region.*). */
    int (*region_set)(void *ctx, const char *timezone, int clock_24h,
                      int ntp_auto);
    int (*region_set_statusbar_clock)(void *ctx, int on);
    int (*region_set_locale)(void *ctx, const char *locale);
    int (*region_set_time)(void *ctx, long long epoch_s);
    int (*region_ntp_sync)(void *ctx);

    /* Power config (power.conf).  get_power fills the current effective
     * config; set_power clamps, applies, persists and returns 1 when applied,
     * 0 when nothing changed and -1 when it could not be saved. */
    void (*get_power)(void *ctx, PowerConfig *out);
    int (*set_power)(void *ctx, const PowerConfig *cfg);

    /* Hardware-acceleration config (display.conf).  get_display fills the
     * current effective switches; set_display clamps, persists, applies to the
     * running scenes and returns 1 when something changed, 0 when nothing did
     * and -1 when the file could not be saved. */
    void (*get_display)(void *ctx, DisplayConfig *out);
    int (*set_display)(void *ctx, const DisplayConfig *cfg);

    /* Wake lock screen toggle (shell frontend_prefs, default on). */
    int (*get_lockscreen)(void *ctx);
    int (*set_lockscreen)(void *ctx, int on);
    int (*get_battery_pct)(void *ctx);
    int (*set_battery_pct)(void *ctx, int on);

    /* UI theme (theme.conf).  get_theme returns 0 dark / 1 light; set_theme
     * persists the choice and asks the app to restart, because widgets copy
     * their colours at creation time.  Returns 1 when a restart was
     * scheduled, 0 when the mode did not change and -1 when it could not be
     * saved. */
    int (*get_theme)(void *ctx);
    int (*set_theme)(void *ctx, int light);

    /* OEM font family preference (font.conf, ADR-0089).  get_font_oem returns
     * 1 when the stock Sony faces are tried first; set_font_oem persists the
     * flag and asks the app to restart, because the text faces and every
     * label's font pointer are created once at startup.  Returns 1 when a
     * restart was scheduled, 0 when nothing changed and -1 when the file
     * could not be saved. */
    int (*get_font_oem)(void *ctx);
    int (*set_font_oem)(void *ctx, int on);

    /* Switch active frontend via musicos-launcher (ADR-0098 D5).  Returns 0
     * when the request was queued, -1 on failure. */
    int (*switch_frontend)(void *ctx, const char *id);

    /* Main-menu tile order and visibility.  set applies at once and returns
     * -1 when the choice could not be saved. */
    void (*get_home_tiles)(void *ctx, HomeTiles *out);
    int (*set_home_tiles)(void *ctx, const HomeTiles *tiles);

    /* Reboot now (advanced: 60 Hz touch opt-in).  Must be non-blocking; the
     * host saves state and asks power.c to reboot. */
    void (*request_reboot)(void *ctx);

    /* /opt3 storage usage analysis and selective reset (Debug/Advanced). */
    void (*get_opt_usage)(void *ctx, SettingsOptUsage *out);
    int (*refresh_opt_usage)(void *ctx);
    int (*opt_reset)(void *ctx, unsigned mask);

    /* Hand the screen back to LVGL for `ms` milliseconds.  While a GPU scene
     * owns the surface LVGL is not rasterising, so a widget animation (switch
     * knob, toggle fade) is only visible as the scene's 100-500 ms snapshot:
     * the user sees one or two frames and then the final state.  Interactive
     * controls call this before the animation starts so the frames come from
     * LVGL, and the scene resumes on its own afterwards. */
    void (*pause_gpu)(void *ctx, double ms);
    MfClient *mf;
    void *ctx;
} SettingsHooks;

SettingsUI *settings_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                               const SettingsHooks *hooks);
void settings_ui_open(SettingsUI *s, const char *page);
void settings_ui_close(SettingsUI *s);
int settings_ui_is_open(const SettingsUI *s);
/* Incremented whenever the page content is rebuilt (GPU scenes watch it). */
unsigned settings_ui_page_gen(const SettingsUI *s);
/* 1 for pages that are one huge text block (the log viewer).  The GPU
 * row-snapshot scene must not run there: a 16 KiB wrapped label is several
 * thousand pixels tall and snapshotting it allocates tens of megabytes. */
int settings_ui_page_is_text(const SettingsUI *s);
/* Same navigation as the shell back button (page stack or close at root). */
void settings_ui_back(SettingsUI *s);
/* Full-screen UMS modal owns the surface: the settings GPU panel must stop so
 * the modal is not hidden behind its row-texture scene. */
int settings_ui_ums_modal_active(const SettingsUI *s);
/* Main-menu USB Storage tile, right after opening the "usb" page: start a
 * session or show the running one.  Stopping it closes Settings again. */
void settings_ui_ums_from_home(SettingsUI *s);
/* The Bluetooth pairing modal / connection-details sheet are children of
 * s->overlay, not s->host; the GPU panel only draws host children, so it must
 * stop while either is open or the sheet is invisible. */
int settings_ui_overlay_modal_active(const SettingsUI *s);
/* Scroll host, for the GPU row-snapshot scene. */
lv_obj_t *settings_ui_host(const SettingsUI *s);
lv_obj_t *settings_ui_header(const SettingsUI *s);
void settings_ui_tick(SettingsUI *s);
/* The screen is dimmed, off or covered: long values stop scrolling. */
void settings_ui_set_still(SettingsUI *s, int still);
/* New Bluetooth or Wi-Fi status: update the page now, not at the next tick. */
void settings_ui_radio_changed(SettingsUI *s);
void settings_ui_refresh_opt(SettingsUI *s);
void settings_ui_refresh_dsp(SettingsUI *s);
void settings_ui_destroy(SettingsUI *s);

#endif
