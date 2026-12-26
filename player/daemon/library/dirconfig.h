/* dirconfig.h - per-directory .musicos_rc metadata.
 *
 * The dotfile is the source of truth; the tracks.ignored column is a derived
 * cache.  Version 1 supports one recursive key:
 *
 *   library.ignore=1
 *
 * A directory inherits its parent's ignore state.  The scanner walks top-down
 * and passes the effective state to its children; the file browser and the
 * settings management page read the same dotfiles directly.
 */
#ifndef PLAYER_LIBRARY_DIRCONFIG_H
#define PLAYER_LIBRARY_DIRCONFIG_H

#define DIRCONFIG_NAME ".musicos_rc"
#define DIRCONFIG_PATH_MAX 512

/* Own setting in dir/.musicos_rc: 1 when library.ignore=1, else 0. */
int dirconfig_own_ignore(const char *dir);

/* Effective state for dir, walking ancestors up to the library root. */
int dirconfig_effective(const char *dir);

/* Add/replace library.ignore=1 (on=1), or remove it (on=0).  Other keys and
 * comments are preserved.  Returns 0 on success, -1 when the directory or
 * dotfile cannot be written. */
int dirconfig_set_ignore(const char *dir, int on);

/* Top-level ignored directories under both library roots, in walk order.
 * Children covered by an ignored parent are not listed separately.  Returns
 * the total count; at most max paths are copied. */
int dirconfig_list_ignored(char (*paths)[DIRCONFIG_PATH_MAX], int max);
int dirconfig_count_ignored(void);

#endif /* PLAYER_LIBRARY_DIRCONFIG_H */
