/* settings_internal.h - the settings page stack, shared by its split modules.
 *
 * settings.c was 2362 lines with nine pages in it.  It is now:
 *
 *   settings_ui.c          shell, row builders, page stack, dispatch, lifecycle
 *   settings_page_system.c display / power / playback-mode pages
 *   settings_page_bt.c     Bluetooth page
 *   settings_page_info.c   root, about, advanced
 *   settings_page_storage.c storage / USB / database rebuild / stats
 *   settings_status.c      release information and the 1 Hz live refresh
 *
 * Everything here is internal to the settings module: page files must not be
 * included by anyone else (ADR-0027).
 */
#ifndef PLAYER_SETTINGS_INTERNAL_H
#define PLAYER_SETTINGS_INTERNAL_H

#include "frontends/lvgl/settings/settings.h"
#include "shared/i18n.h"
#include "shared/pathcfg.h"
#include "shared/platform.h"
#include "shared/power.h"
#include "frontends/lvgl/ui/ui_volume_types.h"
#include "frontends/lvgl/ui/ui_cards.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_dialog.h"
#include "frontends/lvgl/ui/ui_rows.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/ui/ui_input.h"

#include <stdint.h>

#define STACK_MAX 6

/* Loudness-normalization routes shown on the Sound page (ADR-0087): local
 * playback (3.5 / 4.4 / BT source), USB DAC, A2DP sink. */
#define SETTINGS_LOUDNESS_ROUTES 3

typedef enum {
    PAGE_ROOT = 0,
    PAGE_ABOUT,
    PAGE_CONNECTIVITY,
    PAGE_LICENSES,
    PAGE_DEVICE_INFO,
    PAGE_STORAGE,
    PAGE_IGNORED,
    PAGE_STATS,
    PAGE_REGION,
    PAGE_REGION_LANG,
    PAGE_REGION_TZ,
    PAGE_REGION_TIME,
    PAGE_DISPLAY,
    PAGE_GPU,
    PAGE_ACCENT,
    PAGE_ACCENT_CUSTOM,
    PAGE_HOME_TILES,
    PAGE_POWER,
    PAGE_PLAYBACK,
    PAGE_SOUND,
    PAGE_DSP,
    PAGE_SOUND_BALANCE,
    PAGE_LOUDNESS_TARGET,
    PAGE_CAL,
    PAGE_USB,
    PAGE_USB_DAC,
    PAGE_BLUETOOTH,
    PAGE_WIFI,
    PAGE_AIRPLAY,
    PAGE_WEB,
    PAGE_BT_PAIR,
    PAGE_BT_SOURCE,
    PAGE_BT_SINK,
    PAGE_BT_CODEC,
    PAGE_BT_AUTO_OFF,
    PAGE_REBUILD,
    PAGE_ADVANCED,
    PAGE_LOGS,
    PAGE_OPT_STORAGE,
    PAGE_TOUCH_TEST,
    PAGE_LOG_VIEW,
    PAGE_OPTION
} SettingsPage;

typedef struct TouchTest TouchTest;

typedef UiRow SettingsRow;

/* In-device volume-step calibration state.  The page plays a synthetic tone
 * and matches DAC steps by ear while the exact PCM trim is the ruler.  Four
 * 20-step anchors cover master-volume steps 40..120; steps below 40 are
 * extrapolated in volume_cal_build(). */
typedef struct {
    int route;                 /* VolumeCalRoute */
    int active;                /* test tone running */
    int b_active;              /* B is the side last applied */
    int anchor;                /* 0..VOLUME_CAL_ANCHOR_COUNT */
    int complete;              /* all anchors recorded, curve built */
    int saved;                 /* curve written to disk */
    double trim_db;            /* requested B attenuation, positive = quieter */
    double deltas[VOLUME_CAL_ANCHOR_COUNT];
    VolumeCalCurve curve;

    lv_obj_t *hint;
    lv_obj_t *status;
    SettingsRow route_rows[VOLUME_CAL_ROUTE_COUNT];
    SettingsRow start_row;
    SettingsRow a_row;
    SettingsRow b_row;
    SettingsRow trim_row;
    SettingsRow match_row;
    SettingsRow save_row;
} SettingsCal;


/* One row of the page registry (settings/registry.c).  Adding a page used to
 * mean editing four parallel switches - title/subtitle, builder dispatch, the
 * direct-entry stack and the "is this a text page / BT page" predicates - and
 * the refresh dispatcher.  The table keeps those facts in one place so a new
 * page is one entry plus its builder. */
typedef struct {
    SettingsPage page;
    UiStrId title_id;       /* STR_NONE: computed by settings_build_page() */
    UiStrId subtitle_id;    /* STR_NONE: computed by settings_build_page() */
    void (*build)(SettingsUI *s);
    void (*refresh)(SettingsUI *s);   /* NULL: no live update */
    unsigned flags;
    SettingsPage parents[4];          /* direct --settings entry stack */
    unsigned parent_count;
} SettingsPageDef;

#define SETTINGS_PAGE_TEXT    0x1u   /* owns a full-content canvas/text page */
#define SETTINGS_PAGE_BT      0x2u   /* reads the Bluetooth snapshot */
#define SETTINGS_PAGE_WIFI    0x4u   /* reads the Wi-Fi snapshot */
#define SETTINGS_PAGE_AIRPLAY 0x8u   /* reads the AirPlay snapshot */
#define SETTINGS_PAGE_WEB     0x10u  /* reads the Web/MCP snapshot */

extern const SettingsPageDef SETTINGS_PAGE_DEFS[];
extern const unsigned SETTINGS_PAGE_DEF_COUNT;

const SettingsPageDef *settings_page_def(SettingsPage page);
int settings_bt_equal(const SettingsBtStatus *a, const SettingsBtStatus *b);

#ifdef MUSICOS_HOST
/* Host-only native preview states.  The device backend is wired separately;
 * this keeps the visual work testable without BlueZ/MTK hardware. */
enum {
    BT_VIEW_OFF = 0,
    BT_VIEW_READY,
    BT_VIEW_SCANNING,
    BT_VIEW_PAIRING,
    BT_VIEW_CONNECTED,
    BT_VIEW_DETAILS,
    BT_VIEW_ERROR,
};

enum {
    BT_DEV_BUDS = 0,
    BT_DEV_SONY,
    BT_DEV_SOUNDCORE,
};
#endif



/* Read-only snapshot of the Sony NVP partition (p22).  The player treats it
 * as diagnostic data: the running serial still comes from /proc/cmdline, and
 * keys are never displayed (kas_profile is only a model label). */
typedef struct {
    int available;
    char serial[32];
    char model_id[16];
    char model_name[32];
    char product[64];
    char pcd[32];
    char region[48];
    char color[32];
    char pwb[32];
    char pdm[32];
    char mfg_date[32];
    char kas_profile[32];
    char bt_mac[24];
} SettingsNvpInfo;

typedef struct {
    char version[48];
    char version_sub[160];
    char model[64];
    char model_sub[64];
    char serial[48];
    char serial_source[32];
    char kernel[64];
    char kernel_sub[80];
    char bt_codecs[32];
    char bt_codecs_sub[96];
    char region[48];
} SettingsAbout;

/* ---- per-page widget handles (REF-12) -------------------------------
 *
 * These used to be ~85 flat pointers on SettingsUI, cleared by a 120-line
 * clear_page_refs() that had to remember every field.  Forgetting one
 * (display_font_switch) left a stale pointer that a later toggle wrote through
 * after the widget was deleted (UI-01).  Each page now owns a struct, they all
 * alias one union, and leaving a page is a single memset: a new field cannot
 * be forgotten because nobody enumerates fields anymore.
 *
 * Only plain row/switch handles live here.  Modal overlays, the calibration
 * state and the Bluetooth snapshot stay outside: they outlive a single page or
 * are read while another page is active, and aliasing them would be a bug.
 */
typedef struct {              /* PAGE_ROOT */
    SettingsRow sound;
    SettingsRow connections;
    SettingsRow storage;
    SettingsRow region;
} SettingsRootRefs;

typedef struct {              /* PAGE_CONNECTIVITY */
    SettingsRow wifi;
    SettingsRow bt;
    SettingsRow usb;
} SettingsConnectivityRefs;

typedef struct {              /* PAGE_ABOUT */
    SettingsRow version;
    SettingsRow internal;
    SettingsRow sd;
    SettingsRow region;
} SettingsAboutRefs;

typedef struct {              /* PAGE_STORAGE / PAGE_IGNORED / PAGE_REBUILD */
    SettingsRow stats;
    SettingsRow ignored;
    SettingsRow scan;
    SettingsRow rebuild;
    SettingsRow sd;
    SettingsRow ums;
    SettingsRow internal;
    SettingsRow sd_size;
    lv_obj_t *auto_switch;
    int auto_updating;
} SettingsStorageRefs;

typedef struct {              /* PAGE_STATS */
    lv_obj_t *internal;
    lv_obj_t *sd;
    lv_obj_t *total;
    lv_obj_t *hint;
    lv_obj_t *internal_size;
    lv_obj_t *sd_size;
    lv_obj_t *total_size;
} SettingsStatsRefs;

typedef struct {              /* PAGE_USB / PAGE_USB_DAC */
    lv_obj_t *switch_;
    int updating;
    SettingsRow dac_latency;
    SettingsRow dac_version;
} SettingsUsbRefs;

typedef struct {              /* PAGE_DISPLAY / PAGE_GPU */
    SettingsRow brightness;
    lv_obj_t *bright_slider;
    SettingsRow dim;
    SettingsRow off;
    SettingsRow off_power;
    SettingsRow gpu;
    lv_obj_t *lockscreen;
    lv_obj_t *vis_fps;
    lv_obj_t *vis_awake;
    lv_obj_t *theme;
    lv_obj_t *font;
    lv_obj_t *gpu_master;
    lv_obj_t *gpu_switches[DISPLAY_GPU_FIELD_COUNT];
    int updating;
    int gpu_updating;
} SettingsDisplayRefs;

typedef struct {              /* PAGE_ACCENT_CUSTOM */
    lv_obj_t *field;          /* saturation across, brightness up */
    lv_obj_t *field_mark;
    lv_obj_t *hue;
    lv_obj_t *hue_mark;
    lv_obj_t *swatch;
    lv_obj_t *hex;
    lv_obj_t *note;
    lv_obj_t *bar;
    lv_obj_t *apply;
    int h, sat, val;          /* 0..359, 0..100, 0..100 */
    uint32_t rgb;             /* the picked colour, before readability */
    uint32_t paused_ms;
} SettingsAccentRefs;

typedef struct {              /* PAGE_POWER / PAGE_PLAYBACK */
    SettingsRow idle;
    SettingsRow low_battery;
    lv_obj_t *playback_sw;
    lv_obj_t *autosuspend_sw;
    lv_obj_t *battery_pct_sw;
    int updating;
    lv_obj_t *persist_sw;
    int persist_updating;
} SettingsPowerRefs;

typedef struct {              /* PAGE_SOUND / PAGE_SOUND_BALANCE / PAGE_LOUDNESS_TARGET / PAGE_CAL */
    SettingsRow volume_step;
    SettingsRow dsp_row;
    SettingsRow advanced_cal;
    SettingsRow balance_row;
    lv_obj_t *high_gain;
    lv_obj_t *eq;
    lv_obj_t *mono;
    lv_obj_t *bal_slider;
    lv_obj_t *bal_value;
    SettingsRow loud[SETTINGS_LOUDNESS_ROUTES];
    int gain_updating;
    int loudness_updating;
    int mono_updating;
} SettingsSoundRefs;

typedef struct {              /* PAGE_BLUETOOTH and its sub-pages */
    lv_obj_t *power_switch;
    int power_updating;
    SettingsRow menu_power;
    SettingsRow menu_auto;
    /* --state preview / in-place refresh (page_bt.c). */
    lv_obj_t *pair_body;
    lv_obj_t *adapter_sub;
    lv_obj_t *err_card;
    lv_obj_t *err_text;
    lv_obj_t *conn_card;
    lv_obj_t *conn_name;
    lv_obj_t *conn_line;
    lv_obj_t *dev_section;
    lv_obj_t *dev_empty;
    int card_h;                  /* both cards above are equally high */
    SettingsRow dev[SETTINGS_BT_MAX];
    int dev_count;
    lv_obj_t *scan_btn;
    lv_obj_t *scan_label;
    lv_obj_t *preview_scan;      /* host --state preview body label */
    lv_obj_t *header_scan;
    lv_obj_t *details_rate;
    lv_obj_t *details_delay;
    lv_obj_t *pair_modal_title;
    lv_obj_t *pair_modal_name;
    lv_obj_t *init_label;
} SettingsBtRefs;

typedef struct {              /* PAGE_WIFI */
    lv_obj_t *power_sw;
    lv_obj_t *keep_awake_sw;
    int updating;
} SettingsWifiRefs;

typedef struct {              /* PAGE_AIRPLAY */
    lv_obj_t *enable_sw;
    int updating;
} SettingsAirplayRefs;

typedef struct {              /* PAGE_WEB */
    lv_obj_t *high_sec_sw;
    lv_obj_t *pair_countdown;
    int updating;
} SettingsWebRefs;

typedef struct {              /* PAGE_REGION / LANG / TZ / TIME */
    SettingsRow lang_row;
    SettingsRow clock_row;
    SettingsRow tz_row;
    SettingsRow ntp_row;
    lv_obj_t *clock_24h_sw;
    lv_obj_t *sb_clock_sw;
    lv_obj_t *ntp_auto_sw;
    int updating;
    lv_obj_t *time_preview;
    lv_obj_t *time_vals[5];
} SettingsRegionRefs;

typedef struct {              /* PAGE_OPT_STORAGE */
    lv_obj_t *summary_title;
    lv_obj_t *summary_pct;
    lv_obj_t *summary_sub;
    lv_obj_t *usage_bar;
    SettingsRow row_firmware;
    SettingsRow row_system;
    SettingsRow row_cache;
    SettingsRow row_library;
    SettingsRow row_addons;
    SettingsRow row_settings;
    lv_obj_t *sw_cache;
    lv_obj_t *sw_library;
    lv_obj_t *sw_addons;
    lv_obj_t *sw_settings;
    lv_obj_t *reset_btn;
} SettingsOptRefs;

#define SETTINGS_DSP_MAX_CTRLS 64

typedef struct {
    int effect_idx;
    int param_idx;
    MfDspParamType type;
    lv_obj_t *widget;
    lv_obj_t *val_label;
    double min_val;
    double step_val;
    int max_ticks;
} SettingsDspCtrl;

typedef struct {              /* PAGE_DSP */
    lv_obj_t *master_sw;
    lv_obj_t *master_sub;
    lv_obj_t *err_label;
    lv_obj_t *route_sw[3];
    lv_obj_t *eff_sw[MF_DSP_MAX_EFFECTS];
    lv_obj_t *eff_sub[MF_DSP_MAX_EFFECTS];
    SettingsDspCtrl ctrls[SETTINGS_DSP_MAX_CTRLS];
    int ctrl_count;
    int updating;
    int dragging;
    int pending_refresh;
    uint32_t struct_sig;
    char provider_id[33];
} SettingsDspRefs;

typedef struct {              /* PAGE_ADVANCED / PAGE_TOUCH_TEST */
    lv_obj_t *touch60_switch;
    lv_obj_t *touch60_modal;
    int touch60_updating;
    SettingsRow ssh_row;
    lv_obj_t *ssh_switch;
    int ssh_updating;
} SettingsAdvancedRefs;

typedef struct {              /* PAGE_HOME_TILES; arrays are by tile id */
    lv_obj_t *row[HOME_TILE_COUNT];
    lv_obj_t *sw[HOME_TILE_COUNT];
    HomeTiles tiles;
    int drag_id;              /* tile being dragged */
    int dragging;
    int grab_dy;              /* finger to row top when it was picked up */
} SettingsHomeTilesRefs;

struct SettingsUI {
    const UiFonts *fonts;
    SettingsHooks hooks;

    lv_obj_t *overlay;
    lv_obj_t *header;
    lv_obj_t *title;
    lv_obj_t *subtitle;
    lv_obj_t *back_btn;
    lv_obj_t *host;

    SettingsPage page;
    /* Bumped on every page rebuild; GPU scenes use it to know that the
     * widgets (and the captured top strip) are stale. */
    unsigned page_gen;
    SettingsPage stack[STACK_MAX];
    int scroll_stack[STACK_MAX];   /* scroll of each pushed page */
    int pending_scroll;            /* -1: preserve current, >=0: target */
    int depth;
    int visible;
    int still;                     /* dimmed, off or covered: nothing moves */

    SettingsStatus status;

    char log_paths[16][512];
    int log_count;
    char log_path[512];

    /* Widget handles of the page currently built (see the structs above). */
    union {
        SettingsRootRefs root;
        SettingsConnectivityRefs conn;
        SettingsAboutRefs about;
        SettingsStorageRefs storage;
        SettingsStatsRefs stats;
        SettingsUsbRefs usb;
        SettingsDisplayRefs display;
        SettingsAccentRefs accent;
        SettingsPowerRefs power;
        SettingsSoundRefs sound;
        SettingsDspRefs dsp;
        SettingsBtRefs bt;
        SettingsWifiRefs wifi;
        SettingsAirplayRefs airplay;
        SettingsWebRefs web;
        SettingsRegionRefs region;
        SettingsAdvancedRefs advanced;
        SettingsOptRefs opt;
        SettingsHomeTilesRefs home_tiles;
    } pg;

    /* Overlay modals live under s->overlay, not s->host.  They are not in the
     * union: clear_page_refs() deletes them by name before the memset. */
    lv_obj_t *usb_dac_modal;
    lv_obj_t *ums_modal;
    lv_obj_t *bt_modal;
    lv_obj_t *bt_sheet;
    lv_obj_t *wifi_sheet;
    lv_obj_t *airplay_sheet;
    lv_obj_t *airplay_modal;
    lv_obj_t *web_modal;
    lv_obj_t *touch60_modal;
    lv_obj_t *opt_reset_modal;
    lv_obj_t *dsp_uninstall_modal;
    char dsp_uninstall_id[33];
    UiNumPad *volume_step_numpad;
    UiTextPad *wifi_pwd_pad;
    UiTextPad *airplay_pin_pad;
    TouchTest *touch_test;

    char ignored_paths[64][512];
    int ignored_count;
    uint32_t ums_modal_ms;
    int ums_preview;
    int ums_starting;       /* asked for, not reported by the daemon yet */
    int ums_from_home;      /* opened by the main-menu tile */
    /* In-device volume-step calibration state (rows + running tone). */
    SettingsCal cal;
    PowerConfig power;
    DisplayConfig display;
    int option_kind;
    int loudness_route;

    SettingsBtStatus bt;
    SettingsWifiStatus wifi;
    SettingsWifiStatus wifi_rendered;
    SettingsAirplayStatus airplay;
    SettingsAirplayStatus airplay_rendered;
    SettingsWebStatus web;
    SettingsWebStatus web_rendered;
    SettingsRegionStatus region;
    SettingsOptUsage opt_usage;
    int region_edit_tm[5];  /* year, month (1..12), day (1..31), hour, min */
    char wifi_target_ssid[SETTINGS_WIFI_SSID];
    char airplay_last_id[SETTINGS_AIRPLAY_ID];
    char airplay_target_name[SETTINGS_AIRPLAY_NAME];
    int airplay_details;
    int airplay_modal_dismissed;
    int airplay_error_dismissed;
    int bt_power_pending;   /* ticks left while switching on or off */
    int bt_power_want;      /* state asked for while pending */
    int bt_details;
    int bt_modal_dismissed;
    char bt_pair_name[SETTINGS_BT_NAME];
    char bt_last_addr[SETTINGS_BT_ADDR];
    int bt_error_dismissed;

#ifdef MUSICOS_HOST
    int bt_view;
    int bt_preview;
    lv_timer_t *bt_timer;
    lv_obj_t *bt_scan_label;
    lv_obj_t *bt_header_scan;
#endif

    /* Hidden Advanced entry: seven taps on the About version row, with a
     * short gap resetting the sequence.  No visual hint by design. */
    int version_taps;
    uint32_t version_last_ms;
};
/* ---- playback-mode option table (settings_page_system.c) ----------- */
typedef enum {
    OPT_DIM = 0,
    OPT_SCREEN_OFF_TIME,
    OPT_IDLE_SHUTDOWN,
    OPT_LOW_BATTERY,
    OPT_BRIGHTNESS,
    OPT_SCREEN_OFF_ON_POWER,
    OPT_PERF_MODE,
    OPT_MIX_RATE,
    OPT_MIX_BITS
} PowerOptionKind;

typedef struct {
    UiStrId title_id;
    UiStrId sub_id;
    const int *values;
    const UiStrId *label_ids;
    const char *const *labels;
    int count;
} PowerOptionTable;

extern const PowerOptionTable OPTION_TABLES[9];
const char *option_label(const PowerOptionTable *t, int value);

/* ---- row builders (settings_ui.c) ---------------------------------- */
int add_section(SettingsUI *s, int y, const char *text);
/* Adds the row at *y and moves *y below it; the row knows its own height. */
SettingsRow add_row(SettingsUI *s, int *y, const char *icon, const char *title,
                    const char *sub, const char *value, int chevron,
                    lv_event_cb_t cb, void *user);
void show_toast(SettingsUI *s, const char *text);
/* Main button between the margins.  Returns the y below it. */
int settings_page_button(SettingsUI *s, int y, const char *text,
                         UiButtonKind kind, lv_event_cb_t cb);
lv_obj_t *settings_make_switch(SettingsUI *s, SettingsRow *r, int checked,
                               lv_event_cb_t cb);
void back_cb(lv_event_t *e);
void nav_row_cb(lv_event_t *e);
/* Push a sub-page and remember the current scroll offset. */
void settings_push_current(SettingsUI *s, SettingsPage page);
void option_nav_cb(lv_event_t *e);

/* release/device information (settings_status.c) */
void read_release(SettingsAbout *a);
void nvp_read_info(SettingsNvpInfo *out);
void nvp_read_info_full(SettingsNvpInfo *out);
void format_usage(char *buf, size_t cap, unsigned long long used,
                  unsigned long long total);
void settings_build_page(SettingsUI *s);

/* ---- pages (one builder per module) -------------------------------- */
void build_display(SettingsUI *s);
void build_gpu(SettingsUI *s);
/* Accent picker, and the Display row that opens it; returns the next y. */
void build_accent(SettingsUI *s);
int  accent_add_row(SettingsUI *s, int y);
/* Save the current accent and restart the UI; -1 (with a toast) on failure. */
int  accent_save(SettingsUI *s);
void build_accent_custom(SettingsUI *s);
/* Main-menu tiles, and the Display row that opens it; returns the next y. */
void build_home_tiles(SettingsUI *s);
void refresh_home_tiles(SettingsUI *s);
int  home_tiles_add_row(SettingsUI *s, int y);
void load_display(SettingsUI *s);
void build_power(SettingsUI *s);
void build_playback(SettingsUI *s);
void build_sound(SettingsUI *s);
void build_dsp(SettingsUI *s);
void refresh_dsp(SettingsUI *s);
void settings_dsp_summary(const SettingsUI *s, char *buf, size_t cap);
void dsp_uninstall_open(SettingsUI *s, const char *provider_id, const char *name);
void dsp_uninstall_close_modal(SettingsUI *s);
int  dsp_uninstall_modal_active(const SettingsUI *s);
int  dsp_uninstall_handle_back(SettingsUI *s);
void build_sound_balance(SettingsUI *s);
void build_loudness_target(SettingsUI *s);
void build_region(SettingsUI *s);
void refresh_region(SettingsUI *s);
void build_region_lang(SettingsUI *s);
void build_region_tz(SettingsUI *s);
void build_region_time(SettingsUI *s);
void refresh_advanced(SettingsUI *s);
void build_cal(SettingsUI *s);
void refresh_cal(SettingsUI *s);
/* Stops the calibration tone and clears the page's widget pointers.  Called
 * by clear_page_refs() and settings_ui_close(). */
void cal_page_reset(SettingsUI *s);
void build_option(SettingsUI *s);
void load_power(SettingsUI *s);

void build_bluetooth(SettingsUI *s);
void build_wifi(SettingsUI *s);
void refresh_wifi(SettingsUI *s);
/* Wi-Fi switch and network link for pages that need a connection (PAGE_WEB). */
int  wifi_add_quick_rows(SettingsUI *s, int y);
int  wifi_quick_changed(const SettingsUI *s);
/* A finger is down: a rebuild now would drop the tap or the scroll. */
int  settings_touch_down(void);
void wifi_close_modals(SettingsUI *s);
int  wifi_modal_active(const SettingsUI *s);
int  wifi_handle_back(SettingsUI *s);
void build_airplay(SettingsUI *s);
void refresh_airplay(SettingsUI *s);
void airplay_close_modals(SettingsUI *s);
int  airplay_modal_active(const SettingsUI *s);
int  airplay_handle_back(SettingsUI *s);
void build_web(SettingsUI *s);
void refresh_web(SettingsUI *s);
void web_close_modals(SettingsUI *s);
int  web_modal_active(const SettingsUI *s);
int  web_handle_back(SettingsUI *s);
/* 1 Hz in-place update of the Bluetooth page/rows (REF-12). */
void bt_live_sink_cb(lv_event_t *e);
const char *bt_auto_off_label(int seconds);
int bt_power_display_on(const SettingsUI *s);
void bt_power_switch_cb(lv_event_t *e);
/* The whole row works as the switch, not just the small knob at its end. */
void settings_switch_whole_row(SettingsRow *r, lv_obj_t *sw);
const char *bt_power_display_text(const SettingsUI *s);
void refresh_bt(SettingsUI *s);
void build_bt_pair(SettingsUI *s);
void build_bt_source(SettingsUI *s);
void build_bt_sink(SettingsUI *s);
void build_bt_codec(SettingsUI *s);
void build_bt_auto_off(SettingsUI *s);
#ifdef MUSICOS_HOST
int bt_view_from_name(const char *name);
void bt_preview_status(SettingsUI *s, SettingsBtStatus *out);
#endif

void build_root(SettingsUI *s);
void build_connectivity(SettingsUI *s);
void refresh_connectivity(SettingsUI *s);
void build_about(SettingsUI *s);
void build_licenses(SettingsUI *s);
void build_device_info(SettingsUI *s);
void build_advanced(SettingsUI *s);
void build_touch_test(SettingsUI *s);
void build_logs(SettingsUI *s);
void build_log_view(SettingsUI *s);
void build_opt_storage(SettingsUI *s);
void refresh_opt_storage(SettingsUI *s);
void opt_reset_close_modal(SettingsUI *s);
int  opt_reset_modal_active(const SettingsUI *s);
int  opt_reset_handle_back(SettingsUI *s);

void build_storage(SettingsUI *s);
void build_ignored(SettingsUI *s);
void settings_ums_show_modal(SettingsUI *s);
void settings_ums_close_modal(SettingsUI *s);
int  settings_ums_modal_active(const SettingsUI *s);
int  settings_ums_back(SettingsUI *s);
void build_usb(SettingsUI *s);
void build_usb_dac(SettingsUI *s);
void build_rebuild(SettingsUI *s);
void build_stats(SettingsUI *s);

/* ---- status (settings_status.c) ------------------------------------ */
typedef struct {
    int has_aac;
    int has_aptx;
    int has_aptx_hd;
    int has_ldac_enc;
    int has_ldac_dec;
} SettingsBtAddonCaps;

void read_bt_addon_caps(SettingsBtAddonCaps *caps);
void load_status(SettingsUI *s);
/* True for the pages whose widgets read SettingsUI.bt. */
int page_shows_bt(SettingsPage page);
void refresh_status(SettingsUI *s);

/* Per-page tick refreshers: each page owns its own widgets. */
void refresh_root(SettingsUI *s);
void refresh_about(SettingsUI *s);
void refresh_storage(SettingsUI *s);
void refresh_stats(SettingsUI *s);
void refresh_usb(SettingsUI *s);
void refresh_display(SettingsUI *s);
void refresh_power(SettingsUI *s);
void refresh_playback(SettingsUI *s);
void refresh_sound(SettingsUI *s);

#endif /* PLAYER_SETTINGS_INTERNAL_H */
