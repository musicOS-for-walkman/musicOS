// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_i18n.h - self-contained zh_CN / en_US localization for
 * musicos-ui-classic (no -I., no shared/i18n.h dependency).
 *
 * Define CLASSIC_I18N_IMPL in exactly one translation unit (classic_main.c)
 * to emit the shared state and helper definitions.
 */
#ifndef MUSICOS_CLASSIC_I18N_H
#define MUSICOS_CLASSIC_I18N_H

#include <stdbool.h>
#include <stddef.h>

typedef enum ClassicLang {
    CLASSIC_LANG_ZH_CN = 0,
    CLASSIC_LANG_EN_US = 1
} ClassicLang;

ClassicLang classic_i18n_lang(void);
void        classic_i18n_set_lang(ClassicLang lang);
int         classic_i18n_parse(const char *name, ClassicLang *out);
int         classic_i18n_set_name(const char *name);
bool        classic_i18n_has_override(void);
void        classic_i18n_init(const char *cli_lang, const char *cfg_locale);
const char *classic_i18n_code(ClassicLang lang);
const char *classic_i18n_native_name(ClassicLang lang);

static inline const char *classic_tr(const char *zh, const char *en) {
    return classic_i18n_lang() == CLASSIC_LANG_EN_US
               ? (en ? en : "")
               : (zh ? zh : "");
}

/* Localize "@i18n:UNKNOWN_ALBUM", "@i18n:UNKNOWN_ARTIST", and common daemon
 * "@i18n:*" tokens into the active language; pass other strings through. */
const char *classic_localize_unknown(const char *s);

#ifdef CLASSIC_I18N_IMPL
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static ClassicLang g_classic_lang = CLASSIC_LANG_ZH_CN;
static bool        g_classic_lang_override = false;

ClassicLang classic_i18n_lang(void) {
    return g_classic_lang == CLASSIC_LANG_EN_US ? CLASSIC_LANG_EN_US
                                                : CLASSIC_LANG_ZH_CN;
}

void classic_i18n_set_lang(ClassicLang lang) {
    g_classic_lang = (lang == CLASSIC_LANG_EN_US) ? CLASSIC_LANG_EN_US
                                                  : CLASSIC_LANG_ZH_CN;
}

int classic_i18n_parse(const char *name, ClassicLang *out) {
    if (!name || !name[0]) return -1;
    if (!strcasecmp(name, "zh_CN") || !strcasecmp(name, "zh-CN") ||
        !strcasecmp(name, "zh") || !strcasecmp(name, "cn") ||
        !strncasecmp(name, "zh_", 3) || !strncasecmp(name, "zh-", 3)) {
        if (out) *out = CLASSIC_LANG_ZH_CN;
        return 0;
    }
    if (!strcasecmp(name, "en_US") || !strcasecmp(name, "en-US") ||
        !strcasecmp(name, "en") ||
        !strncasecmp(name, "en_", 3) || !strncasecmp(name, "en-", 3)) {
        if (out) *out = CLASSIC_LANG_EN_US;
        return 0;
    }
    return -1;
}

int classic_i18n_set_name(const char *name) {
    ClassicLang parsed = CLASSIC_LANG_ZH_CN;
    if (classic_i18n_parse(name, &parsed) != 0) return -1;
    classic_i18n_set_lang(parsed);
    return 0;
}

bool classic_i18n_has_override(void) {
    return g_classic_lang_override;
}

void classic_i18n_init(const char *cli_lang, const char *cfg_locale) {
    ClassicLang parsed = CLASSIC_LANG_ZH_CN;
    g_classic_lang_override = false;
    if (cli_lang && cli_lang[0] && classic_i18n_parse(cli_lang, &parsed) == 0) {
        g_classic_lang_override = true;
        classic_i18n_set_lang(parsed);
        return;
    }
    const char *env = getenv("MUSICOS_LANG");
    if (env && env[0] && classic_i18n_parse(env, &parsed) == 0) {
        g_classic_lang_override = true;
        classic_i18n_set_lang(parsed);
        return;
    }
    if (cfg_locale && cfg_locale[0] &&
        classic_i18n_parse(cfg_locale, &parsed) == 0) {
        classic_i18n_set_lang(parsed);
        return;
    }
    classic_i18n_set_lang(CLASSIC_LANG_ZH_CN);
}

const char *classic_i18n_code(ClassicLang lang) {
    return lang == CLASSIC_LANG_EN_US ? "en_US" : "zh_CN";
}

const char *classic_i18n_native_name(ClassicLang lang) {
    return lang == CLASSIC_LANG_EN_US ? "English" : "简体中文";
}

const char *classic_localize_unknown(const char *s) {
    if (!s) return "";
    if (strncmp(s, "@i18n:", 6) != 0) return s;
    const char *key = s + 6;
    static const struct {
        const char *key;
        const char *zh;
        const char *en;
    } k_tokens[] = {
        { "UNKNOWN_ALBUM",           "未知专辑",                 "Unknown Album" },
        { "UNKNOWN_ARTIST",          "未知艺术家",               "Unknown Artist" },
        { "PLAY_EXT_BUSY",           "外部音频模式占用输出",     "Output busy (USB DAC or BT receiver)" },
        { "PLAY_START_ERR",          "音频启动失败",             "Failed to start audio" },
        { "PLAY_OUT_INTERRUPTED",    "音频输出中断，已暂停",     "Audio interrupted, paused" },
        { "MODE_PAUSE",              "播完暂停",                 "Stop After Track" },
        { "MODE_SEQ",                "顺序播放",                 "Sequential" },
        { "MODE_SHUFFLE",            "随机播放",                 "Shuffle" },
        { "MODE_ONE",                "单曲循环",                 "Repeat One" },
        { "ROUTE_JACK_UNPLUG",       "耳机已断开，已暂停",       "Headphones unplugged, paused" },
        { "ROUTE_SWITCH_ERR",        "音频输出切换失败",         "Failed to switch audio output" },
        { "ROUTE_BT_FALLBACK",       "蓝牙输出失败，已切回本机", "Bluetooth failed; fell back to local" },
        { "ROUTE_LOCAL_RESTORE_ERR", "本机输出恢复失败",         "Failed to restore local output" },
        { "ROUTE_BT_LOST",           "蓝牙连接中断，已暂停",     "Bluetooth link lost, paused" },
        { "ROUTE_BT_DISC",           "蓝牙已断开，已暂停",       "Bluetooth disconnected, paused" },
        { "ROUTE_AP_SWITCH_ERR",     "AirPlay 输出切换失败",     "Failed to switch to AirPlay" },
        { "ROUTE_AP_FALLBACK",       "AirPlay 输出失败，已切回本机", "AirPlay failed; fell back to local" },
        { "ROUTE_AP_LOST",           "AirPlay 连接中断，已暂停", "AirPlay link lost, paused" },
        { "ROUTE_AP_DISC",           "AirPlay 已断开，已暂停",   "AirPlay disconnected, paused" }
    };
    size_t n = sizeof(k_tokens) / sizeof(k_tokens[0]);
    for (size_t i = 0; i < n; i++) {
        if (strcmp(key, k_tokens[i].key) == 0)
            return classic_tr(k_tokens[i].zh, k_tokens[i].en);
    }
    return s;
}
#endif /* CLASSIC_I18N_IMPL */

#endif /* MUSICOS_CLASSIC_I18N_H */
