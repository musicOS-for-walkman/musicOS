/* ui_library.h - the frontend's library projection (ADR-0100 Phase 3c).
 *
 * Pages used to call the daemon's library_* store API directly; in the split
 * shell those names were shadowed by compat_shim/library_proxy.c.  The same
 * pages now call ui_lib_*, which the shell answers from the SDK replica
 * (MfTrackInfo) and the in-process/wasm builds answer from their local store
 * until those frontends are removed (Phase 4).
 *
 * Rows are borrowed pointers valid until the next mf_tick() commit; never
 * store one across a frame.
 */
#ifndef PLAYER_UI_LIBRARY_H
#define PLAYER_UI_LIBRARY_H

#include <stdbool.h>

#include "musicos_frontend/mf_client.h"
#include "musicos_frontend/mf_library.h"

#define UI_LIB_MAX_TRACKS 50000
#define UI_LIB_UNKNOWN_ALBUM "@i18n:UNKNOWN_ALBUM"
#define UI_LIB_UNKNOWN_ARTIST "@i18n:UNKNOWN_ARTIST"

/* Shell build: bind the one SDK client.  Legacy build: no-op. */
void ui_lib_bind(MfClient *mf);

int ui_lib_count(void);
int ui_lib_visible_count(void);
int ui_lib_scanning(void);
unsigned ui_lib_generation(void);

/* Borrowed row (NULL out of range). */
const MfTrackInfo *ui_lib_borrow(int index);
int ui_lib_find_path(const char *path);
int ui_lib_find_id(int id);
/* Order of two artist names: by sort name, unknown last. */
int ui_lib_artist_cmp(const char *a, const char *b);
/* The title a track row shows: the tag, or the file name. */
const char *ui_lib_title(const MfTrackInfo *t);
/* Album-artist/album/disc/track/title/path order; names compare like
 * ui_name_cmp() (ui_sortname.h). */
int ui_lib_index_cmp(int a, int b);
/* Every row index in that order; sorted once per library generation. */
const int *ui_lib_order(int *count);
/* Every row index by track title, sorted once per library generation. */
const int *ui_lib_title_order(int *count);

bool ui_lib_dir_ignored(const char *dir);
int ui_lib_set_dir_ignored(const char *dir, int on);
int ui_lib_rescan(void);
int ui_lib_rebuild(void);
int ui_lib_drop_root(const char *root);
void ui_lib_scan_progress(int *done, int *total);

int ui_lib_playlist_count(void);
bool ui_lib_playlist_at(int idx, MfPlaylistInfo *out);
int ui_lib_playlist_track_ids(const char *path, int *out, int cap);
int ui_lib_playlist_refresh(const char *path);
int ui_lib_playlist_forget(const char *path);

int ui_lib_artist_count(void);
bool ui_lib_artist_at(int idx, MfArtistInfo *out);
/* Synthetic id (idx + 1): stable within a generation, used only for filtering
 * and as the browser page key. */
int ui_lib_artist_id(int idx);
bool ui_lib_track_has_artist_id(const MfTrackInfo *t, int artist_id);
bool ui_lib_has_track_artist(const char *name);

int ui_lib_init(const char *db_path);
int ui_lib_reload(void);
void ui_lib_finalize_scan(void);
int ui_lib_needs_reprobe(void);
void ui_lib_shutdown(void);

#endif /* PLAYER_UI_LIBRARY_H */
