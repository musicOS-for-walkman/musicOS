#include "daemon/bt/prefs.h"

#include "shared/fsutil.h"
#include "shared/pathcfg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_auto_off_s;
static char g_codec[16] = "auto";
static char g_ldac_quality[16] = "abr";
static int g_loaded;
static uint32_t g_idle_since_ms;

static int valid_auto_off(int seconds) {
    switch (seconds) {
    case 0: case 600: case 1800: case 3600: case 21600: case 43200:
        return 1;
    default:
        return 0;
    }
}

static int valid_codec(const char *c) {
    return c && (!strcmp(c, "auto") || !strcmp(c, "LDAC") ||
                 !strcmp(c, "AAC") || !strcmp(c, "SBC"));
}

static int valid_ldac_quality(const char *q) {
    return q && (!strcmp(q, "abr") || !strcmp(q, "hq") ||
                 !strcmp(q, "sq") || !strcmp(q, "mq"));
}

static int save_all(void) {
    char path[320];
    snprintf(path, sizeof(path), "%s/bt.conf", music_config_dir());
    return fsutil_write_atomic_fmt(
        path,
        "auto_off_s=%d\n"
        "codec=%s\n"
        "ldac_quality=%s\n",
        g_auto_off_s, g_codec, g_ldac_quality);
}

int bt_prefs_load(void) {
    g_auto_off_s = 0;
    snprintf(g_codec, sizeof(g_codec), "auto");
    snprintf(g_ldac_quality, sizeof(g_ldac_quality), "abr");
    g_idle_since_ms = 0;
    g_loaded = 1;
    char path[320];
    snprintf(path, sizeof(path), "%s/bt.conf", music_config_dir());
    FILE *f = fopen(path, "re");
    if (!f) return 0;
    char line[160];
    while (fgets(line, sizeof(line), f)) {
        char *key = NULL, *value = NULL;
        if (fsutil_split_kv(line, &key, &value) != 0) continue;
        if (!strcmp(key, "auto_off_s")) {
            int v = atoi(value);
            if (valid_auto_off(v)) g_auto_off_s = v;
        } else if (!strcmp(key, "codec")) {
            if (valid_codec(value))
                snprintf(g_codec, sizeof(g_codec), "%s", value);
        } else if (!strcmp(key, "ldac_quality")) {
            if (valid_ldac_quality(value))
                snprintf(g_ldac_quality, sizeof(g_ldac_quality), "%s", value);
        }
    }
    fclose(f);
    return 0;
}

int bt_prefs_auto_off(void) {
    if (!g_loaded) bt_prefs_load();
    return g_auto_off_s;
}

int bt_prefs_set_auto_off(int seconds) {
    if (!valid_auto_off(seconds)) return -1;
    if (!g_loaded) bt_prefs_load();
    g_auto_off_s = seconds;
    g_idle_since_ms = 0;
    return save_all();
}

const char *bt_prefs_codec(void) {
    if (!g_loaded) bt_prefs_load();
    return g_codec;
}

int bt_prefs_set_codec(const char *codec) {
    if (!valid_codec(codec)) return -1;
    if (!g_loaded) bt_prefs_load();
    snprintf(g_codec, sizeof(g_codec), "%s", codec);
    return save_all();
}

const char *bt_prefs_ldac_quality(void) {
    if (!g_loaded) bt_prefs_load();
    return g_ldac_quality;
}

int bt_prefs_set_ldac_quality(const char *quality) {
    if (!valid_ldac_quality(quality)) return -1;
    if (!g_loaded) bt_prefs_load();
    snprintf(g_ldac_quality, sizeof(g_ldac_quality), "%s", quality);
    return save_all();
}

void bt_prefs_auto_off_reset(void) {
    g_idle_since_ms = 0;
}

int bt_prefs_auto_off_tick(int powered, int active, uint32_t now_ms) {
    int limit_s = bt_prefs_auto_off();
    if (!powered || active || limit_s <= 0) {
        g_idle_since_ms = 0;
        return 0;
    }
    if (g_idle_since_ms == 0) {
        g_idle_since_ms = now_ms ? now_ms : 1u;
        return 0;
    }
    uint32_t elapsed_ms = now_ms - g_idle_since_ms;
    if (elapsed_ms >= (uint32_t)limit_s * 1000u) {
        g_idle_since_ms = 0;
        return 1;
    }
    return 0;
}
