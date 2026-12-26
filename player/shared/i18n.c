/* shared/i18n.c - bilingual string table and @i18n: token localizer. */
#include "shared/i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    const char *zh;
    const char *en;
} I18nPair;

typedef struct {
    const char *key;
    UiStrId id;
} I18nTokenMap;

static const I18nPair k_strings[STR_COUNT] = {
    [STR_NONE] = { "", "" },
#define I18N_ENTRY(id, zh, en) [id] = { zh, en },
#define I18N_TOKEN(id, key, zh, en) [id] = { zh, en },
#include "shared/i18n/str_common.h"
#include "shared/i18n/str_home.h"
#include "shared/i18n/str_browser.h"
#include "shared/i18n/str_audio.h"
#include "shared/i18n/str_settings.h"
#include "shared/i18n/str_connectivity.h"
#include "shared/i18n/str_classic.h"
#include "shared/i18n/str_daemon.h"
#undef I18N_TOKEN
#undef I18N_ENTRY
};

static const I18nTokenMap k_tokens[] = {
#define I18N_TOKEN(id, key, zh, en) { key, id },
#include "shared/i18n/str_daemon.h"
#undef I18N_TOKEN
};

static volatile int g_lang = I18N_LANG_EN_US;
static int g_has_override = 0;

I18nLang i18n_lang(void) {
    int v = g_lang;
    return (v >= 0 && v < I18N_LANG_COUNT) ? (I18nLang)v : I18N_LANG_EN_US;
}

void i18n_set_lang(I18nLang lang) {
    if ((int)lang >= 0 && (int)lang < I18N_LANG_COUNT)
        g_lang = (int)lang;
}

int i18n_parse_lang(const char *name, I18nLang *out) {
    if (!name || !name[0]) return -1;
    if (!strcasecmp(name, "zh_CN") || !strcasecmp(name, "zh-CN") ||
        !strcasecmp(name, "zh") || !strcasecmp(name, "cn") ||
        !strncasecmp(name, "zh_", 3) || !strncasecmp(name, "zh-", 3)) {
        if (out) *out = I18N_LANG_ZH_CN;
        return 0;
    }
    if (!strcasecmp(name, "en_US") || !strcasecmp(name, "en-US") ||
        !strcasecmp(name, "en") ||
        !strncasecmp(name, "en_", 3) || !strncasecmp(name, "en-", 3)) {
        if (out) *out = I18N_LANG_EN_US;
        return 0;
    }
    return -1;
}

int i18n_lang_valid(const char *name) {
    return i18n_parse_lang(name, NULL) == 0 ? 1 : 0;
}

int i18n_set_lang_name(const char *name) {
    I18nLang lang = I18N_LANG_ZH_CN;
    if (i18n_parse_lang(name, &lang) != 0) return -1;
    i18n_set_lang(lang);
    return 0;
}

const char *i18n_lang_code(I18nLang lang) {
    return lang == I18N_LANG_EN_US ? "en_US" : "zh_CN";
}

const char *i18n_lang_native_name(I18nLang lang) {
    return lang == I18N_LANG_EN_US ? "English" : "简体中文";
}

void i18n_init_from_env(const char *cli_lang, const char *cfg_locale) {
    I18nLang parsed = I18N_LANG_ZH_CN;
    g_has_override = 0;
    if (cli_lang && cli_lang[0] && i18n_parse_lang(cli_lang, &parsed) == 0) {
        g_has_override = 1;
        i18n_set_lang(parsed);
        return;
    }
    const char *env = getenv("MUSICOS_LANG");
    if (env && env[0] && i18n_parse_lang(env, &parsed) == 0) {
        g_has_override = 1;
        i18n_set_lang(parsed);
        return;
    }
    if (cfg_locale && cfg_locale[0] && i18n_parse_lang(cfg_locale, &parsed) == 0) {
        i18n_set_lang(parsed);
        return;
    }
    i18n_set_lang(I18N_LANG_EN_US);
}

int i18n_has_override(void) {
    return g_has_override;
}

const char *i18n_str_for(I18nLang lang, UiStrId id) {
    if ((int)id <= STR_NONE || (int)id >= STR_COUNT) return "";
    const I18nPair *p = &k_strings[id];
    const char *s = (lang == I18N_LANG_EN_US) ? p->en : p->zh;
    if (!s || !s[0]) s = p->zh;
    return s ? s : "";
}

const char *i18n_str(UiStrId id) {
    return i18n_str_for(i18n_lang(), id);
}

static UiStrId find_token(const char *key, size_t len) {
    size_t n = sizeof(k_tokens) / sizeof(k_tokens[0]);
    for (size_t i = 0; i < n; i++) {
        if (strlen(k_tokens[i].key) == len &&
            memcmp(k_tokens[i].key, key, len) == 0)
            return k_tokens[i].id;
    }
    return STR_NONE;
}

static const char *localize_depth(const char *raw, char *buf, size_t cap,
                                  int depth) {
    if (!raw) {
        if (buf && cap) buf[0] = '\0';
        return "";
    }
    size_t pfx = sizeof(I18N_TOKEN_PREFIX) - 1;
    if (strncmp(raw, I18N_TOKEN_PREFIX, pfx) != 0) {
        if (buf && cap) snprintf(buf, cap, "%s", raw);
        return (buf && cap) ? buf : raw;
    }

    const char *body = raw + pfx;
    const char *bar = strchr(body, '|');
    size_t klen = bar ? (size_t)(bar - body) : strlen(body);
    UiStrId id = find_token(body, klen);
    if (id == STR_NONE) {
        if (buf && cap) snprintf(buf, cap, "%s", raw);
        return (buf && cap) ? buf : raw;
    }

    const char *tmpl = i18n_str(id);
    if (!bar) {
        if (buf && cap) snprintf(buf, cap, "%s", tmpl);
        return (buf && cap) ? buf : tmpl;
    }
    if (!buf || cap == 0) return tmpl;

    /* Split up to 4 pipe-delimited arguments. */
    char arg_raw[4][128];
    char arg_loc[4][128];
    const char *args[4] = { "", "", "", "" };
    int argc = 0;
    const char *p = bar + 1;
    while (argc < 4) {
        const char *next = strchr(p, '|');
        size_t alen = next ? (size_t)(next - p) : strlen(p);
        if (alen >= sizeof(arg_raw[argc])) alen = sizeof(arg_raw[argc]) - 1;
        memcpy(arg_raw[argc], p, alen);
        arg_raw[argc][alen] = '\0';
        if (depth < 2 && strncmp(arg_raw[argc], I18N_TOKEN_PREFIX, pfx) == 0) {
            args[argc] = localize_depth(arg_raw[argc], arg_loc[argc],
                                        sizeof(arg_loc[argc]), depth + 1);
        } else {
            args[argc] = arg_raw[argc];
        }
        argc++;
        if (!next) break;
        p = next + 1;
    }

    /* Expand {0}..{3} placeholders into buf. */
    size_t o = 0;
    for (const char *s = tmpl; *s && o + 1 < cap; ) {
        if (s[0] == '{' && s[1] >= '0' && s[1] <= '3' && s[2] == '}') {
            int idx = s[1] - '0';
            const char *rep = idx < argc ? args[idx] : "";
            while (*rep && o + 1 < cap) buf[o++] = *rep++;
            s += 3;
        } else {
            buf[o++] = *s++;
        }
    }
    buf[o] = '\0';
    return buf;
}

const char *i18n_localize(const char *raw, char *buf, size_t cap) {
    return localize_depth(raw, buf, cap, 0);
}

void i18n_fmt_token1(char *out, size_t cap, const char *key, const char *a0) {
    if (!out || cap == 0) return;
    snprintf(out, cap, I18N_TOKEN_PREFIX "%s|%s", key ? key : "",
             a0 ? a0 : "");
}

void i18n_fmt_token2(char *out, size_t cap, const char *key, const char *a0,
                     const char *a1) {
    if (!out || cap == 0) return;
    snprintf(out, cap, I18N_TOKEN_PREFIX "%s|%s|%s", key ? key : "",
             a0 ? a0 : "", a1 ? a1 : "");
}
