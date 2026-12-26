/* shared/i18n.h - bilingual (zh_CN / en_US) localization for musicOS.
 *
 * Headless and dependency-free: compiles identically into libmusicos_core.a,
 * musicos-shell (LVGL), musicos-ui-classic, host debug targets and WASM.
 *
 * Usage:
 *   - Static UI strings: TR(STR_FOO) -> returns the active language string.
 *   - Compile-time tables: store `UiStrId` fields and pass them to TR().
 *   - Daemon-originated tokens: daemon emits "@i18n:KEY" or "@i18n:KEY|a|b";
 *     frontends expand them through i18n_localize(raw, buf, sizeof(buf)).
 */
#ifndef PLAYER_SHARED_I18N_H
#define PLAYER_SHARED_I18N_H

#include <stddef.h>
#include "shared/i18n_ids.h"

#define I18N_TOKEN_PREFIX "@i18n:"

typedef enum {
    I18N_LANG_ZH_CN = 0,
    I18N_LANG_EN_US = 1,
    I18N_LANG_COUNT
} I18nLang;

/* Active language accessors. */
I18nLang    i18n_lang(void);
void        i18n_set_lang(I18nLang lang);

/* Parse "zh_CN", "zh-CN", "zh", "en_US", "en-US", "en" (case-insensitive).
 * Returns 0 on match (and stores into *out if non-NULL), -1 if unknown. */
int         i18n_parse_lang(const char *name, I18nLang *out);
int         i18n_lang_valid(const char *name);
int         i18n_set_lang_name(const char *name);

/* Canonical persisted code ("zh_CN" / "en_US") and native display label
 * ("简体中文" / "English"). */
const char *i18n_lang_code(I18nLang lang);
const char *i18n_lang_native_name(I18nLang lang);

/* Initialize active language with priority:
 *   cli_lang > getenv("MUSICOS_LANG") > cfg_locale > default (zh_CN).
 * Sets i18n_has_override() when cli_lang or MUSICOS_LANG is explicitly given. */
void        i18n_init_from_env(const char *cli_lang, const char *cfg_locale);
int         i18n_has_override(void);

/* Look up a catalog string in the active language (never returns NULL). */
const char *i18n_str(UiStrId id);
const char *i18n_str_for(I18nLang lang, UiStrId id);

#define TR(id) i18n_str(id)

/* Lightweight inline bilingual helper when a catalog ID is unnecessary. */
static inline const char *i18n_tr(const char *zh, const char *en) {
    return i18n_lang() == I18N_LANG_EN_US ? (en ? en : "") : (zh ? zh : "");
}

/* Expand a daemon token ("@i18n:KEY" or "@i18n:KEY|arg0|arg1") into the active
 * language.  Non-token strings pass through unchanged.  Returns a pointer to
 * either `buf` or a static string (or `raw` for pass-through), never NULL. */
const char *i18n_localize(const char *raw, char *buf, size_t cap);

/* Helper for daemon code to format a parameterized token into `out`. */
void        i18n_fmt_token1(char *out, size_t cap, const char *key,
                            const char *a0);
void        i18n_fmt_token2(char *out, size_t cap, const char *key,
                            const char *a0, const char *a1);

#endif /* PLAYER_SHARED_I18N_H */
