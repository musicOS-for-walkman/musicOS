/* settings/registry.c - the settings page table.
 *
 * Every page contributes one row: its title/subtitle, builder, optional live
 * refresh, the flags used by the GPU panel ("is this a text page", "does it
 * read the BT snapshot"), and the stack that --settings/--dump should leave
 * behind when entering it directly.
 *
 * PAGE_OPTION and PAGE_LOG_VIEW derive their title from runtime state, so
 * their title/subtitle stay NULL and settings_build_page() fills them in.
 */
#include "frontends/lvgl/settings/internal.h"

#include <string.h>

const SettingsPageDef SETTINGS_PAGE_DEFS[] = {
    { PAGE_ROOT, STR_SET_PAGE_ROOT, STR_NONE, build_root, refresh_root, 0, {0}, 0 },
    { PAGE_ABOUT, STR_SET_PAGE_ABOUT, STR_NONE, build_about, refresh_about, 0,
      { PAGE_ROOT }, 1 },
    { PAGE_CONNECTIVITY, STR_SET_PAGE_CONNECTIVITY, STR_NONE,
      build_connectivity, refresh_connectivity, SETTINGS_PAGE_WIFI,
      { PAGE_ROOT }, 1 },
    { PAGE_LICENSES, STR_SET_PAGE_LICENSES, STR_NONE, build_licenses, NULL,
      SETTINGS_PAGE_TEXT, { PAGE_ROOT, PAGE_ABOUT }, 2 },
    { PAGE_DEVICE_INFO, STR_SET_PAGE_DEVICE_INFO, STR_NONE, build_device_info, NULL, 0,
      { PAGE_ROOT }, 1 },
    { PAGE_STORAGE, STR_SET_PAGE_STORAGE, STR_NONE, build_storage,
      refresh_storage, 0, { PAGE_ROOT }, 1 },
    { PAGE_IGNORED, STR_SET_PAGE_IGNORED, STR_NONE, build_ignored,
      NULL, 0, { PAGE_ROOT, PAGE_STORAGE }, 2 },
    { PAGE_STATS, STR_SET_PAGE_STATS, STR_NONE, build_stats, refresh_stats, 0,
      { PAGE_ROOT, PAGE_STORAGE }, 2 },
    { PAGE_REGION, STR_SET_PAGE_REGION, STR_NONE, build_region, refresh_region,
      0, { PAGE_ROOT }, 1 },
    { PAGE_REGION_LANG, STR_SET_PAGE_REGION_LANG, STR_NONE, build_region_lang, NULL, 0,
      { PAGE_ROOT, PAGE_REGION }, 2 },
    { PAGE_REGION_TZ, STR_SET_PAGE_REGION_TZ, STR_NONE, build_region_tz, NULL, 0,
      { PAGE_ROOT, PAGE_REGION }, 2 },
    { PAGE_REGION_TIME, STR_SET_PAGE_REGION_TIME, STR_NONE, build_region_time,
      NULL, 0, { PAGE_ROOT, PAGE_REGION }, 2 },
    { PAGE_DISPLAY, STR_SET_PAGE_DISPLAY, STR_NONE, build_display,
      refresh_display, 0, { PAGE_ROOT }, 1 },
    { PAGE_GPU, STR_SET_PAGE_GPU, STR_NONE, build_gpu, NULL, 0,
      { PAGE_ROOT, PAGE_DISPLAY }, 2 },
    { PAGE_ACCENT, STR_SET_PAGE_ACCENT, STR_NONE, build_accent, NULL, 0,
      { PAGE_ROOT, PAGE_DISPLAY }, 2 },
    { PAGE_ACCENT_CUSTOM, STR_SET_PAGE_ACCENT_CUSTOM, STR_NONE,
      build_accent_custom, NULL, 0, { PAGE_ROOT, PAGE_DISPLAY, PAGE_ACCENT }, 3 },
    { PAGE_POWER, STR_SET_PAGE_POWER, STR_NONE, build_power, refresh_power,
      0, { PAGE_ROOT }, 1 },
    { PAGE_PLAYBACK, STR_SET_PAGE_PLAYBACK, STR_NONE, build_playback, refresh_playback, 0,
      { PAGE_ROOT }, 1 },
    { PAGE_SOUND, STR_SET_PAGE_SOUND, STR_NONE, build_sound, refresh_sound, 0,
      { PAGE_ROOT }, 1 },
    { PAGE_DSP, STR_DSP_TITLE, STR_NONE, build_dsp, refresh_dsp, 0,
      { PAGE_ROOT, PAGE_SOUND }, 2 },
    { PAGE_SOUND_BALANCE, STR_SET_PAGE_SOUND_BALANCE, STR_NONE,
      build_sound_balance, NULL, 0, { PAGE_ROOT, PAGE_SOUND }, 2 },
    { PAGE_LOUDNESS_TARGET, STR_SET_PAGE_LOUDNESS_TARGET, STR_NONE,
      build_loudness_target, NULL, 0, { PAGE_ROOT, PAGE_SOUND }, 2 },
    { PAGE_CAL, STR_SET_PAGE_CAL, STR_NONE, build_cal,
      refresh_cal, 0, { PAGE_ROOT, PAGE_ADVANCED }, 2 },
    { PAGE_USB, STR_SET_PAGE_USB, STR_NONE,
      build_usb, refresh_usb, 0, { PAGE_ROOT, PAGE_CONNECTIVITY }, 2 },
    { PAGE_USB_DAC, STR_SET_PAGE_USB_DAC, STR_NONE, build_usb_dac, NULL, 0,
      { PAGE_ROOT, PAGE_CONNECTIVITY, PAGE_USB }, 3 },
    { PAGE_BLUETOOTH, STR_SET_PAGE_BLUETOOTH, STR_NONE, build_bluetooth, NULL,
      SETTINGS_PAGE_BT, { PAGE_ROOT, PAGE_CONNECTIVITY }, 2 },
    { PAGE_WIFI, STR_SET_PAGE_WIFI, STR_NONE, build_wifi, refresh_wifi,
      SETTINGS_PAGE_WIFI, { PAGE_ROOT, PAGE_CONNECTIVITY }, 2 },
    { PAGE_AIRPLAY, STR_SET_PAGE_AIRPLAY, STR_NONE, build_airplay, refresh_airplay,
      SETTINGS_PAGE_AIRPLAY, { PAGE_ROOT }, 1 },
    { PAGE_WEB, STR_SET_PAGE_WEB, STR_NONE, build_web, refresh_web,
      SETTINGS_PAGE_WEB, { PAGE_ROOT }, 1 },
    { PAGE_WEB_SYNC, STR_SET_PAGE_WEB_SYNC, STR_NONE, build_web_sync,
      refresh_web_sync, SETTINGS_PAGE_WEB, { PAGE_ROOT, PAGE_WEB }, 2 },
    { PAGE_BT_PAIR, STR_SET_PAGE_BT_PAIR, STR_NONE, build_bt_pair, NULL,
      SETTINGS_PAGE_BT | SETTINGS_PAGE_TEXT, { PAGE_ROOT }, 1 },
    { PAGE_BT_SOURCE, STR_SET_PAGE_BT_SOURCE, STR_NONE, build_bt_source, NULL,
      SETTINGS_PAGE_BT, { PAGE_ROOT, PAGE_CONNECTIVITY, PAGE_BLUETOOTH }, 3 },
    { PAGE_BT_SINK, STR_SET_PAGE_BT_SINK, STR_NONE, build_bt_sink, NULL,
      SETTINGS_PAGE_BT, { PAGE_ROOT, PAGE_CONNECTIVITY, PAGE_BLUETOOTH }, 3 },
    { PAGE_BT_CODEC, STR_SET_PAGE_BT_CODEC, STR_NONE, build_bt_codec, NULL,
      SETTINGS_PAGE_BT, { PAGE_ROOT, PAGE_CONNECTIVITY, PAGE_BLUETOOTH }, 3 },
    { PAGE_BT_AUTO_OFF, STR_SET_PAGE_BT_AUTO_OFF, STR_NONE, build_bt_auto_off,
      NULL, SETTINGS_PAGE_BT, { PAGE_ROOT, PAGE_CONNECTIVITY, PAGE_BLUETOOTH }, 3 },
    { PAGE_REBUILD, STR_SET_PAGE_REBUILD, STR_NONE, build_rebuild, NULL, 0,
      { PAGE_ROOT, PAGE_STORAGE }, 2 },
    { PAGE_ADVANCED, STR_SET_PAGE_ADVANCED, STR_NONE, build_advanced,
      refresh_advanced, 0,
      { PAGE_ROOT, PAGE_ABOUT }, 2 },
    { PAGE_LOGS, STR_SET_PAGE_LOGS, STR_NONE, build_logs, NULL, 0,
      { PAGE_ROOT, PAGE_ABOUT, PAGE_ADVANCED }, 3 },
    { PAGE_OPT_STORAGE, STR_SET_PAGE_OPT_STORAGE, STR_NONE, build_opt_storage,
      refresh_opt_storage, 0, { PAGE_ROOT, PAGE_ABOUT, PAGE_ADVANCED }, 3 },
    { PAGE_TOUCH_TEST, STR_SET_PAGE_TOUCH_TEST, STR_NONE, build_touch_test, NULL,
      SETTINGS_PAGE_TEXT, { PAGE_ROOT, PAGE_ABOUT, PAGE_ADVANCED }, 3 },
    { PAGE_LOG_VIEW, STR_NONE, STR_NONE, build_log_view, NULL, SETTINGS_PAGE_TEXT,
      { PAGE_ROOT, PAGE_ABOUT, PAGE_ADVANCED, PAGE_LOGS }, 4 },
    /* PAGE_OPTION's title and back-stack depend on s->option_kind; it is
     * resolved by the callers and enumerated here so a lookup never misses. */
    { PAGE_OPTION, STR_NONE, STR_NONE, build_option, NULL, 0, {0}, 0 },
};

const unsigned SETTINGS_PAGE_DEF_COUNT =
    (unsigned)(sizeof(SETTINGS_PAGE_DEFS) / sizeof(SETTINGS_PAGE_DEFS[0]));

const SettingsPageDef *settings_page_def(SettingsPage page) {
    for (unsigned i = 0; i < SETTINGS_PAGE_DEF_COUNT; i++)
        if (SETTINGS_PAGE_DEFS[i].page == page) return &SETTINGS_PAGE_DEFS[i];
    return NULL;
}

/* The tick rebuilt the whole page whenever any of nine scalars moved, but
 * ignored the per-device rows: a device that paired/connected without changing
 * device_count kept its old label.  Compare what the page actually renders. */
int settings_bt_equal(const SettingsBtStatus *a, const SettingsBtStatus *b) {
    if (!a || !b) return a == b;
    /* Keep the old set of page-visible scalars: including sample_rate/delay_ms
     * would rebuild the receiver page every second while it is streaming.  The
     * per-device rows below are the part the old check missed. */
    if (a->available != b->available || a->initializing != b->initializing ||
        a->powered != b->powered || a->scanning != b->scanning ||
        a->pairing != b->pairing || a->connecting != b->connecting ||
        a->connected != b->connected ||
        a->sink_connected != b->sink_connected ||
        a->auto_off_s != b->auto_off_s || a->device_count != b->device_count)
        return 0;
    if (strcmp(a->current, b->current) || strcmp(a->sink_addr, b->sink_addr) ||
        strcmp(a->error, b->error) ||
        strcmp(a->codec, b->codec) ||
        strcmp(a->preferred_codec, b->preferred_codec) ||
        strcmp(a->ldac_quality, b->ldac_quality) ||
        strcmp(a->available_codecs, b->available_codecs))
        return 0;
    int n = a->device_count < b->device_count ? a->device_count : b->device_count;
    for (int i = 0; i < n; i++) {
        const SettingsBtDevice *x = &a->devices[i];
        const SettingsBtDevice *y = &b->devices[i];
        if (strcmp(x->address, y->address) || strcmp(x->name, y->name) ||
            x->paired != y->paired || x->connected != y->connected ||
            x->a2dp_sink != y->a2dp_sink || x->a2dp_source != y->a2dp_source)
            return 0;
    }
    return 1;
}
