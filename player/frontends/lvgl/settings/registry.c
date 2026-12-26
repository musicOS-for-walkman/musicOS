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
    { PAGE_ROOT, "设置", NULL, build_root, refresh_root, 0, {0}, 0 },
    { PAGE_ABOUT, "关于本机", NULL, build_about, refresh_about, 0,
      { PAGE_ROOT }, 1 },
    { PAGE_DEVICE_INFO, "设备详情", NULL, build_device_info, NULL, 0,
      { PAGE_ROOT }, 1 },
    { PAGE_STORAGE, "存储与音乐库", NULL, build_storage,
      refresh_storage, 0, { PAGE_ROOT }, 1 },
    { PAGE_IGNORED, "已忽略的文件夹", NULL, build_ignored,
      NULL, 0, { PAGE_ROOT, PAGE_STORAGE }, 2 },
    { PAGE_STATS, "统计数据", NULL, build_stats, refresh_stats, 0,
      { PAGE_ROOT, PAGE_STORAGE }, 2 },
    { PAGE_REGION, "区域与时间", NULL, build_region, refresh_region,
      0, { PAGE_ROOT }, 1 },
    { PAGE_REGION_TZ, "选择时区", NULL, build_region_tz, NULL, 0,
      { PAGE_ROOT, PAGE_REGION }, 2 },
    { PAGE_REGION_TIME, "设置日期与时间", NULL, build_region_time,
      NULL, 0, { PAGE_ROOT, PAGE_REGION }, 2 },
    { PAGE_DISPLAY, "显示", NULL, build_display,
      refresh_display, 0, { PAGE_ROOT }, 1 },
    { PAGE_GPU, "硬件加速", NULL, build_gpu, NULL, 0,
      { PAGE_ROOT, PAGE_DISPLAY }, 2 },
    { PAGE_POWER, "电源管理", NULL, build_power, refresh_power,
      0, { PAGE_ROOT }, 1 },
    { PAGE_PLAYBACK, "播放", NULL, build_playback, refresh_playback, 0,
      { PAGE_ROOT }, 1 },
    { PAGE_SOUND, "声音", NULL, build_sound, refresh_sound, 0,
      { PAGE_ROOT }, 1 },
    { PAGE_SOUND_BALANCE, "左右声道平衡", NULL,
      build_sound_balance, NULL, 0, { PAGE_ROOT, PAGE_SOUND }, 2 },
    { PAGE_LOUDNESS_TARGET, "目标响度", NULL,
      build_loudness_target, NULL, 0, { PAGE_ROOT, PAGE_SOUND }, 2 },
    { PAGE_CAL, "音量步进校准", NULL, build_cal,
      refresh_cal, 0, { PAGE_ROOT, PAGE_ADVANCED }, 2 },
    { PAGE_USB, "USB 模式", NULL,
      build_usb, refresh_usb, 0, { PAGE_ROOT }, 1 },
    { PAGE_USB_DAC, "USB DAC", NULL, build_usb_dac, NULL, 0,
      { PAGE_ROOT, PAGE_USB }, 2 },
    { PAGE_BLUETOOTH, "蓝牙", NULL, build_bluetooth, NULL,
      SETTINGS_PAGE_BT, { PAGE_ROOT }, 1 },
    { PAGE_WIFI, "Wi-Fi", NULL, build_wifi, refresh_wifi,
      SETTINGS_PAGE_WIFI, { PAGE_ROOT }, 1 },
    { PAGE_AIRPLAY, "AirPlay", NULL, build_airplay, refresh_airplay,
      SETTINGS_PAGE_AIRPLAY, { PAGE_ROOT }, 1 },
    { PAGE_WEB, "Web 与同步服务", NULL, build_web, refresh_web,
      SETTINGS_PAGE_WEB, { PAGE_ROOT }, 1 },
    { PAGE_BT_PAIR, "蓝牙配对", NULL, build_bt_pair, NULL,
      SETTINGS_PAGE_BT | SETTINGS_PAGE_TEXT, { PAGE_ROOT }, 1 },
    { PAGE_BT_SOURCE, "蓝牙发射", NULL, build_bt_source, NULL,
      SETTINGS_PAGE_BT, { PAGE_ROOT }, 1 },
    { PAGE_BT_SINK, "蓝牙接收", NULL, build_bt_sink, NULL,
      SETTINGS_PAGE_BT, { PAGE_ROOT }, 1 },
    { PAGE_BT_CODEC, "A2DP 编码", NULL, build_bt_codec, NULL,
      SETTINGS_PAGE_BT, { PAGE_ROOT }, 1 },
    { PAGE_BT_AUTO_OFF, "自动关闭蓝牙", NULL, build_bt_auto_off,
      NULL, SETTINGS_PAGE_BT, { PAGE_ROOT }, 1 },
    { PAGE_REBUILD, "重建数据库", NULL, build_rebuild, NULL, 0,
      { PAGE_ROOT, PAGE_STORAGE }, 2 },
    { PAGE_ADVANCED, "高级设置", NULL, build_advanced,
      refresh_advanced, 0,
      { PAGE_ROOT, PAGE_ABOUT }, 2 },
    { PAGE_LOGS, "日志", NULL, build_logs, NULL, 0,
      { PAGE_ROOT, PAGE_ABOUT, PAGE_ADVANCED }, 3 },
    { PAGE_TOUCH_TEST, "触屏测试", NULL, build_touch_test, NULL,
      SETTINGS_PAGE_TEXT, { PAGE_ROOT, PAGE_ABOUT, PAGE_ADVANCED }, 3 },
    { PAGE_LOG_VIEW, NULL, NULL, build_log_view, NULL, SETTINGS_PAGE_TEXT,
      { PAGE_ROOT, PAGE_ABOUT, PAGE_ADVANCED, PAGE_LOGS }, 4 },
    /* PAGE_OPTION's title and back-stack depend on s->option_kind; it is
     * resolved by the callers and enumerated here so a lookup never misses. */
    { PAGE_OPTION, NULL, NULL, build_option, NULL, 0, {0}, 0 },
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
        a->pairing != b->pairing || a->connected != b->connected ||
        a->auto_off_s != b->auto_off_s || a->device_count != b->device_count)
        return 0;
    if (strcmp(a->current, b->current) || strcmp(a->error, b->error) ||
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
            x->paired != y->paired || x->connected != y->connected)
            return 0;
    }
    return 1;
}
