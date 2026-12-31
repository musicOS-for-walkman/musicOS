/* ui_sortname.h - how names sort, and which A-Z section they belong to.
 *
 * Every library list sorts through ui_name_cmp(), and the letter index asks
 * ui_name_section() for the same names, so a section is always one contiguous
 * run of rows.  A leading "The " is skipped, Latin letters lose their accents,
 * and everything that then starts with neither goes to '#', before A.
 *
 * Pure string functions: no state, any thread.
 */
#ifndef PLAYER_UI_SORTNAME_H
#define PLAYER_UI_SORTNAME_H

#include <stddef.h>
#include <stdint.h>

/* Folded form of `name`: no leading blanks or "The ", lower-case, no accents.
 * Always terminated; cut off at `cap`. */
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
