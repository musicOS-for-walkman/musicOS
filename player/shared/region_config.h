/* region_config.h - persisted timezone, clock format and NTP preferences.
 *
 * Stored in /opt3/musicOS/data/region.conf (via music_config_dir()).
 * The rootfs is mounted read-only on device, so runtime timezone changes
 * persist here and take effect via TZ environment + tzset() in both musicosd
 * and musicos-shell (with S90musicosd/S91musicos-ui exporting TZ at boot).
 */
#ifndef PLAYER_REGION_CONFIG_H
#define PLAYER_REGION_CONFIG_H

#include <stddef.h>
#include "shared/i18n.h"

#define REGION_TZ_MAX 48
#define REGION_LOCALE_MAX 16

typedef struct {
    const char *iana;
    UiStrId label_id;
    const char *offset;
} RegionTzEntry;

typedef struct {
    char timezone[REGION_TZ_MAX];   /* IANA zone name, e.g. "Asia/Shanghai" */
    char locale[REGION_LOCALE_MAX]; /* "zh_CN" or "en_US" */
    int clock_24h;                  /* 1 = 24-hour clock, 0 = 12-hour AM/PM */
    int ntp_auto;                   /* 1 = sync via NTP when Wi-Fi connects */
} RegionConfig;

/* Curated IANA timezone list shown in Settings -> Region & Time. */
const RegionTzEntry *region_tz_list(int *count);

/* Localized label for a RegionTzEntry or an IANA timezone (or `tz` if custom). */
const char *region_tz_entry_label(const RegionTzEntry *entry);
const char *region_tz_label(const char *tz);

/* Validate an IANA timezone string (alphanumeric, '/', '_', '-', '+', '.';
 * no leading '/' and no ".."). */
int region_config_tz_valid(const char *tz);

void region_config_defaults(RegionConfig *cfg);
void region_config_clamp(RegionConfig *cfg);

/* Load/save region.conf. load returns 0 when read, -1 when missing. */
int region_config_load(const char *path, RegionConfig *cfg);
int region_config_save(const char *path, const RegionConfig *cfg);

/* Apply TZ to the current process (`setenv("TZ", tz, 1); tzset()`). */
void region_config_apply_tz(const char *tz);

/* Process-wide snapshot published by the shell so statusbar.c can read 12h/24h
 * formatting without owning a config file or MfClient handle. */
void region_config_set_active(const RegionConfig *cfg);
int region_config_clock_24h(void);

#endif /* PLAYER_REGION_CONFIG_H */
