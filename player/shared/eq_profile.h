/* eq_profile.h - small persistent EQ profile (versioned, line-based).
 *
 * Kept deliberately dependency-free: the player has no JSON library and this
 * file is written/read by one thread.  The format is internal, not a public
 * interchange format; validation rejects unknown versions/ranges so a bad file
 * degrades to the built-in flat state instead of an invalid tone table.
 *
 * Besides current.conf (the last applied state), the page keeps named
 * per-headphone profiles under <dir>/profiles/pNNNN.conf.  The profile name is
 * stored inside the file, never used as a path, and active.conf only remembers
 * which profile the header should show.
 */
#ifndef PLAYER_EQ_PROFILE_H
#define PLAYER_EQ_PROFILE_H

#include "shared/wire/eq_math.h"

#include <stddef.h>

#define EQ_PROFILE_NAME_MAX 24
#define EQ_PROFILE_MAX      50

typedef struct {
    char id[16];                 /* p0001 */
    char name[EQ_PROFILE_NAME_MAX + 1];
    int enabled;                 /* number of enabled bands */
} EqProfileInfo;

/* Save atomically (tmp + fsync + rename).  dir is usually <config>/eq.
 * Returns 0 on success. */
int eq_profile_save(const EqState *st, const char *dir, char *err, size_t errn);

/* Returns 0 when loaded, 1 when no file exists, -1 on invalid file/I/O.
 * `st` is only modified on success. */
int eq_profile_load(EqState *st, const char *dir, char *err, size_t errn);

/* ---- named profile store ------------------------------------------ */

/* Fills up to max entries, sorted case-insensitively by name.  A missing
 * profiles directory is an empty list (returns 0).  Invalid files are skipped;
 * *count receives the number of usable entries. */
int eq_profile_store_list(const char *dir, EqProfileInfo *out, int max,
                          int *count, char *err, size_t errn);

/* Creates a new profile from st and selects it (writes active.conf).  Fails
 * when the name is empty/too long or already used case-insensitively. */
int eq_profile_store_save_as(const EqState *st, const char *dir,
                             const char *name, char *id_out, size_t idn,
                             char *err, size_t errn);

/* Overwrites an existing profile with st, keeping its name. */
int eq_profile_store_update(const EqState *st, const char *dir,
                            const char *id, char *err, size_t errn);

/* Renames a profile; updates active.conf when it points at the same id. */
int eq_profile_store_rename(const char *dir, const char *id,
                            const char *name, char *err, size_t errn);

/* Deletes a profile and clears active.conf when it pointed at that id. */
int eq_profile_store_delete(const char *dir, const char *id, char *err,
                            size_t errn);

/* Loads a named profile by id.  Returns 0 loaded, 1 missing, -1 invalid. */
int eq_profile_store_load(EqState *st, const char *dir, const char *id,
                          char *err, size_t errn);

/* active.conf: 0 found (and its profile file still exists), 1 none. */
int eq_profile_store_active_load(const char *dir, char *id_out, size_t idn,
                                 char *name_out, size_t namen);
int eq_profile_store_active_set(const char *dir, const char *id,
                                const char *name, char *err, size_t errn);
void eq_profile_store_active_clear(const char *dir);

/* 1 when the name is 1..EQ_PROFILE_NAME_MAX bytes and has no control chars. */
int eq_profile_name_valid(const char *name, char *err, size_t errn);

#endif /* PLAYER_EQ_PROFILE_H */
