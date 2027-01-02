/* ui_sortname.h - how names sort, and which A-Z section they belong to.
 *
 * Every library list sorts through ui_name_cmp(), and the letter index asks
 * ui_name_section() for the same names, so a section is always one contiguous
 * run of rows.  A leading "The " is skipped, Latin letters lose their accents,
 * fullwidth ASCII folds to ASCII, and CJK text expands into lowercase ASCII
 * reading keys (Mandarin Pinyin, Japanese romaji for kana and Japanese kanji,
 * and Korean Revised Romanization).  Everything that then starts with neither
 * goes to '#', before A.
 *
 * Pure string functions: no state, any thread.
 */
#ifndef PLAYER_UI_SORTNAME_H
#define PLAYER_UI_SORTNAME_H

#include <stddef.h>
#include <stdint.h>

/* Default reading preference for Han characters when a name has no kana or
 * script-specific hint. */
typedef enum {
    UI_SORT_CJK_ZH = 0,   /* default: Mandarin Pinyin, with Japanese heuristics */
    UI_SORT_CJK_JA = 1,   /* Japanese romaji first (e.g. ja_JP locale) */
} UiSortCjkPref;

/* Set/get the default CJK reading preference (thread-safe). */
void          ui_name_set_cjk_pref(UiSortCjkPref pref);
UiSortCjkPref ui_name_cjk_pref(void);

/* Derive and apply the default CJK preference from a POSIX/BCP-47 locale code
 * (e.g. "ja_JP", "ja-JP", "ja" -> UI_SORT_CJK_JA; others -> UI_SORT_CJK_ZH). */
void ui_name_set_locale(const char *locale);

/* Folded form of `name`: no leading blanks or "The ", lower-case, no accents,
 * CJK expanded to ASCII readings.  Always terminated; cut off at `cap`. */
void ui_name_key(const char *name, char *out, size_t cap);

/* 'A'..'Z' or '#'. */
char ui_name_section(const char *name);

/* Section, then folded text, then the exact text: 0 only for equal strings, so
 * names that merely look alike still form separate runs. */
int ui_name_cmp(const char *a, const char *b);

/* The section and first letters packed so that unequal prefixes compare like
 * ui_name_cmp(); equal prefixes need the full comparison. */
uint64_t ui_name_prefix(const char *name);

#endif /* PLAYER_UI_SORTNAME_H */
