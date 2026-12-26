/* region_config.c - see region_config.h. */
#define _GNU_SOURCE
#include "shared/region_config.h"
#include "shared/fsutil.h"
#include "shared/log.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const RegionTzEntry k_tz_list[] = {
    { "Asia/Shanghai",       STR_TZ_SHANGHAI,    "UTC+8" },
    { "Asia/Hong_Kong",      STR_TZ_HONG_KONG,   "UTC+8" },
    { "Asia/Taipei",         STR_TZ_TAIPEI,      "UTC+8" },
    { "Asia/Tokyo",          STR_TZ_TOKYO,       "UTC+9" },
    { "Asia/Seoul",          STR_TZ_SEOUL,       "UTC+9" },
    { "Asia/Singapore",      STR_TZ_SINGAPORE,   "UTC+8" },
    { "Asia/Bangkok",        STR_TZ_BANGKOK,     "UTC+7" },
    { "UTC",                 STR_TZ_UTC,         "UTC+0" },
    { "Europe/London",       STR_TZ_LONDON,      "UTC+0/+1" },
    { "Europe/Berlin",       STR_TZ_BERLIN,      "UTC+1/+2" },
    { "Europe/Paris",        STR_TZ_PARIS,       "UTC+1/+2" },
    { "America/New_York",    STR_TZ_NEW_YORK,    "UTC-5/-4" },
    { "America/Chicago",     STR_TZ_CHICAGO,     "UTC-6/-5" },
    { "America/Los_Angeles", STR_TZ_LOS_ANGELES, "UTC-8/-7" },
    { "Australia/Sydney",    STR_TZ_SYDNEY,      "UTC+10/+11" },
};

const RegionTzEntry *region_tz_list(int *count) {
    if (count) *count = (int)(sizeof(k_tz_list) / sizeof(k_tz_list[0]));
    return k_tz_list;
}

const char *region_tz_entry_label(const RegionTzEntry *entry) {
    if (!entry) return "";
    return TR(entry->label_id);
}

const char *region_tz_label(const char *tz) {
    if (!tz || !tz[0]) return TR(k_tz_list[0].label_id);
    int n = (int)(sizeof(k_tz_list) / sizeof(k_tz_list[0]));
    for (int i = 0; i < n; i++) {
        if (!strcmp(k_tz_list[i].iana, tz)) return TR(k_tz_list[i].label_id);
    }
    return tz;
}

int region_config_tz_valid(const char *tz) {
    if (!tz || !tz[0]) return 0;
    size_t len = strlen(tz);
    if (len >= REGION_TZ_MAX || tz[0] == '/') return 0;
    if (strstr(tz, "..") != NULL) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)tz[i];
        if (!(isalnum(c) || c == '/' || c == '_' || c == '-' || c == '+'))
            return 0;
    }
    return 1;
}

void region_config_defaults(RegionConfig *cfg) {
    if (!cfg) return;
    snprintf(cfg->timezone, sizeof(cfg->timezone), "%s", "Asia/Shanghai");
    snprintf(cfg->locale, sizeof(cfg->locale), "%s", "zh_CN");
    cfg->clock_24h = 1;
    cfg->ntp_auto = 1;
}

void region_config_clamp(RegionConfig *cfg) {
    if (!cfg) return;
    if (!region_config_tz_valid(cfg->timezone))
        snprintf(cfg->timezone, sizeof(cfg->timezone), "%s", "Asia/Shanghai");
    I18nLang lang = I18N_LANG_ZH_CN;
    if (i18n_parse_lang(cfg->locale, &lang) == 0)
        snprintf(cfg->locale, sizeof(cfg->locale), "%s", i18n_lang_code(lang));
    else
        snprintf(cfg->locale, sizeof(cfg->locale), "%s", "zh_CN");
    cfg->clock_24h = cfg->clock_24h ? 1 : 0;
    cfg->ntp_auto = cfg->ntp_auto ? 1 : 0;
}

int region_config_load(const char *path, RegionConfig *cfg) {
    if (!path || !cfg) return -1;
    FILE *f = fopen(path, "re");
    if (!f) return -1;
    char line[192];
    while (fgets(line, sizeof(line), f)) {
        char *key = NULL, *val = NULL;
        if (fsutil_split_kv(line, &key, &val) != 0) continue;
        if (!strcmp(key, "timezone")) {
            if (region_config_tz_valid(val))
                snprintf(cfg->timezone, sizeof(cfg->timezone), "%s", val);
        } else if (!strcmp(key, "locale")) {
            I18nLang lang = I18N_LANG_ZH_CN;
            if (i18n_parse_lang(val, &lang) == 0)
                snprintf(cfg->locale, sizeof(cfg->locale), "%s",
                         i18n_lang_code(lang));
        } else if (!strcmp(key, "clock_24h")) {
            cfg->clock_24h = atoi(val) ? 1 : 0;
        } else if (!strcmp(key, "ntp_auto")) {
            cfg->ntp_auto = atoi(val) ? 1 : 0;
        }
    }
    fclose(f);
    region_config_clamp(cfg);
    return 0;
}

int region_config_save(const char *path, const RegionConfig *cfg) {
    if (!path || !cfg) return -1;
    RegionConfig c = *cfg;
    region_config_clamp(&c);
    int rc = fsutil_write_atomic_fmt(
        path,
        "timezone=%s\n"
        "locale=%s\n"
        "clock_24h=%d\n"
        "ntp_auto=%d\n",
        c.timezone, c.locale, c.clock_24h, c.ntp_auto);
    if (rc != 0) LOG_I("region", "save %s failed\n", path);
    return rc;
}

void region_config_apply_tz(const char *tz) {
    if (!region_config_tz_valid(tz)) return;
    const char *cur = getenv("TZ");
    if (cur && strcmp(cur, tz) == 0) return;
    setenv("TZ", tz, 1);
    tzset();
}

static int g_clock_24h = 1;

void region_config_set_active(const RegionConfig *cfg) {
    if (!cfg) return;
    g_clock_24h = cfg->clock_24h ? 1 : 0;
}

int region_config_clock_24h(void) {
    return g_clock_24h;
}
