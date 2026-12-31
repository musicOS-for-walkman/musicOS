/* mf_library.h - read-only library and queue row projection (ADR-0100 D4).
 *
 * The replica is the SDK's paginated copy of library.list.  It is built in the
 * shadow buffer during a resync and published atomically with the view, so a
 * frontend never observes a half-scanned index space.  Callers hold an
 * MfTrackRef produced by mf_lib_make_ref()/mf_queue_make_ref() and hand it
 * back to mf_cmd_*; no raw library index or SQLite id crosses this boundary.
 *
 * Reads are pure memory and O(1) and never touch the socket.
 *
 * Frozen: ADR-0100 Phase 2b (2026-12-13).  Phase 2a/2b exercised this
 * header from a headless CLI and a non-LVGL reference frontend; no
 * signature change was needed.  Changing it now requires a new ADR.
 *
 * Phase 3 addendum (2026-12-14): mf_lib_row_at() is additive only (no
 * existing signature changed); recorded in ADR-0100 Phase 3c/3e.
 */
#ifndef MUSICOS_FRONTEND_MF_LIBRARY_H
#define MUSICOS_FRONTEND_MF_LIBRARY_H

#include <stdbool.h>
#include <stdint.h>

#include "musicos_frontend/mf_types.h"

#define MF_MAX_PLAYLISTS 64
#define MF_MAX_IGNORED_DIRS 64
#define MF_MAX_ARTISTS 256
#define MF_MAX_TRACK_ARTISTS 8

/* Snapshot counters: always available, O(1). */
int64_t mf_lib_track_count(const MfClient *mf);
int64_t mf_lib_visible_count(const MfClient *mf);
bool mf_lib_scanning(const MfClient *mf);
/* Library generation the replica was built for. */
uint32_t mf_lib_generation(const MfClient *mf);

/* One projected row.  `duration_ms` is milliseconds, not seconds.
 *
 * The strings are never NULL and belong to the replica: like a borrowed row
 * they are valid until the next view commit (mf_tick/mf_close), also in a copy
 * made by mf_lib_track_at().  Equal artist/album/cover strings of one replica
 * share a pointer.  (They were fixed arrays, ~2 KiB a row, which does not fit
 * a 50000-track library in the player's memory.) */
typedef struct MfTrackInfo {
    int32_t id;                    /* daemon row id (stable per database) */
    const char *uid;
    const char *path;
    const char *cover;
    const char *title;
    const char *artist;
    const char *album;
    const char *album_artist;
    const char *codec;
    const char *format;
    int64_t duration_ms;
    int64_t file_size;
    int32_t track_no;
    int32_t disc_no;
    int32_t sample_rate;
    int32_t channels;
    int32_t bit_depth;
    int32_t artist_count;
    const char *const *artists;    /* artist_count entries */
    bool ignored;
} MfTrackInfo;

/* Number of rows currently materialised (0 while the first replica loads). */
int mf_lib_page_count(const MfClient *mf);
/* Copy row `index` of the replica; false when the index is not materialised. */
bool mf_lib_track_at(const MfClient *mf, int index, MfTrackInfo *out);

/* Borrowed row pointer (ADR-0100 Phase 3c): NULL when out of range.  The
 * pointer stays valid until the next view commit (mf_tick/mf_close); pages
 * render, sort and compare rows through it without copying.
 * Never store it across an mf_tick() boundary. */
const MfTrackInfo *mf_lib_row_at(const MfClient *mf, int index);
/* Build an identity for a library row.  `queue_row` is -1: a library row is
 * not a queue row.  Use mf_queue_make_ref() to play a rendered queue row. */
bool mf_lib_make_ref(const MfClient *mf, int index, MfTrackRef *out);

/* Build the identity for queue row `row` (duplicates resolve to that row). */
bool mf_queue_make_ref(const MfClient *mf, int row, MfTrackRef *out);

typedef struct MfArtistInfo {
    char name[MF_MAX_ARTIST];
    int32_t track_count;
} MfArtistInfo;

int mf_lib_artist_count(const MfClient *mf);
bool mf_lib_artist_at(const MfClient *mf, int index, MfArtistInfo *out);

typedef struct MfPlaylistInfo {
    int32_t id;
    char path[MF_MAX_PATH];
    char name[MF_MAX_LABEL];
    int32_t track_count;
} MfPlaylistInfo;

int mf_lib_playlist_count(const MfClient *mf);
bool mf_lib_playlist_at(const MfClient *mf, int index, MfPlaylistInfo *out);

/* Lazily requested m3u track ids.  `request` is non-blocking: the ids become
 * readable after a later mf_tick() has delivered library.playlist_tracks. */
MfError mf_lib_playlist_tracks_request(MfClient *mf, const char *path);
int mf_lib_playlist_track_count(const MfClient *mf, const char *path);
bool mf_lib_playlist_track_at(const MfClient *mf, const char *path, int index,
                              int32_t *library_index);
int mf_lib_ignored_dir_count(const MfClient *mf);
bool mf_lib_ignored_dir_at(const MfClient *mf, int index, char *out,
                           size_t cap);
/* True when `dir` or one of its parents is ignored (same rule as the daemon:
 * an ignored directory covers its whole subtree). */
bool mf_lib_dir_ignored(const MfClient *mf, const char *dir);

/* Queue row projection.  The summary count is available from mf_view(). */
int mf_queue_row_count(const MfClient *mf);
typedef struct MfQueueRow {
    int32_t row;
    char track_uid[MF_MAX_TRACK_UID];
    char path[MF_MAX_PATH];
    char title[MF_MAX_TITLE];
    char artist[MF_MAX_ARTIST];
} MfQueueRow;
bool mf_queue_row_at(const MfClient *mf, int row, MfQueueRow *out);

#endif /* MUSICOS_FRONTEND_MF_LIBRARY_H */
