#ifndef PLAYER_LIBRARY_H
#define PLAYER_LIBRARY_H

#include <stddef.h>
#include <stdint.h>

#include "daemon/media/media.h"

/* Upper bound for the in-memory snapshot (internal + SD). The SQLite
 * database itself is not limited by this. */
#define LIBRARY_MAX_TRACKS 4096
#define LIBRARY_DB_PATH "/opt3/musicOS/data/library.db"

/* Language-neutral fallback keys for missing tags.  Sorting places missing
 * tags stably at the end regardless of active locale; frontends localize them
 * via i18n_localize() only at display time. */
#define LIBRARY_UNKNOWN_ALBUM "@i18n:UNKNOWN_ALBUM"
#define LIBRARY_UNKNOWN_ARTIST "@i18n:UNKNOWN_ARTIST"

typedef struct {
    int id;
    char uid[24];                 /* stable media identity, see library_uid() */
    char path[512];
    char cover[512];
    char title[128];
    char album[128];
    char artist[128];                 /* display credit, never split */
    char album_artist[128];
    char codec[16];
    char format[64];
    int duration;
    long long file_size;              /* bytes, from the last scan */
    int sample_rate;                  /* Hz */
    int channels;
    int bit_depth;                    /* 0 when the container does not expose it */
    int track_no;
    int disc_no;
    int ignored;                      /* derived from .musicos_rc */
    int artist_count;                 /* role 0 names from ARTISTS */
    char artists[MEDIA_MAX_ARTISTS][MEDIA_ARTIST_LEN];
    int artist_ids[MEDIA_MAX_ARTISTS]; /* DB artist id; 0 when only a fallback name */
} LibraryTrack;

/* One m3u playlist indexed by the scanner.  `track_count` counts entries that
 * currently resolve to a library track. */
typedef struct {
    int id;
    char path[512];
    char name[128];
    int track_count;
} LibraryPlaylist;

/* Open/create the database and load the cached snapshot. Returns the number
 * of complete tracks loaded, or -1 on a fatal database error. */
int library_init(const char *db_path);

/* 1 when the last library_init() upgraded the schema and a scan is needed to
 * rebuild derived data (pre-v2 artist rows, or the v3 m3u index). */
int library_needs_reprobe(void);

/* Start a background scan. Safe to call from the UI thread. Returns 0 when a
 * scan was started, -1 when a scan is already running or the module is not
 * initialised. Settings/mount code can call this again after mounting or
 * unmounting a root. */
int library_rescan(void);

/* wasm: run the same scan inline on the calling thread.  The SD card is a JS
 * filesystem mounted on the main thread, and a pthread does not see it, so the
 * browser build scans synchronously instead of spawning scanner_thread. */
#ifdef __EMSCRIPTEN__
int library_rescan_sync(void);
#endif
int library_scanning(void);
/* 1 once after a completed scan; the daemon consumes it to publish the new
 * snapshot even when the scan finished between two polls. */
int library_take_scan_finished(void);

/* Progress counters for settings UI; either pointer may be NULL. */
void library_scan_progress(int *done, int *total);

int library_count(void);
/* Tracks visible in the library views and random playback (ignored=0). */
int library_visible_count(void);
const LibraryTrack *library_get(int idx);
int library_find_path(const char *path);
/* Effective .musicos_rc ignore for a directory. */
int library_dir_ignored(const char *dir);
/* Write dir/.musicos_rc and refresh the derived tracks.ignored cache.
 * Returns 0 on success, -1 when the library is scanning or the write failed. */
int library_set_dir_ignored(const char *dir, int on);
/* Snapshot index for a DB track id; -1 when the track is not in the current
 * snapshot (e.g. a missing/unmounted root). */
int library_find_id(int id);
int library_find_uid(const char *uid);
void library_uid(const char *path, unsigned long long dev,
                 unsigned long long ino, unsigned long long size,
                 unsigned long long mtime_ns, char *out, size_t n);
/* Monotonic library generation: changes on scan/reload/drop-root.  Clients
 * echo it with index-based requests so a stale replica is rejected. */
unsigned library_generation(void);

/* m3u playlists are indexed during the library scan and stored in SQLite.
 * The browser reads this index instead of walking the filesystem on entry. */
int library_playlist_count(void);
int library_playlist_get(int idx, LibraryPlaylist *out);
/* Fills resolved track ids in playlist order.  Returns the count, or -1 when
 * the playlist is not indexed (new/edited file that needs a refresh). */
int library_playlist_track_ids(const char *path, int *out, int cap);
/* Re-parse one m3u and replace its SQLite rows (edit/append). */
int library_playlist_refresh(const char *path);
/* Drop one m3u from the SQLite index (delete/rename). */
int library_playlist_forget(const char *path);

/* Artist helpers for the browser.  The list falls back to the credit string
 * when ARTISTS is absent (one artist, never heuristically split).  The index
 * is rebuilt lazily after load/scan/sort and counts tracks per role-0 name. */
int library_track_artists(const LibraryTrack *t, const char **out, int max);
const char *library_track_album_artist(const LibraryTrack *t);

/* Display order for library track lists and the queues they spawn: album
 * artist, album, disc number, track number, title, path.  Album artist and
 * album fall back to the same strings as the album view, so each exact album
 * identity stays contiguous.  Folders do not use this; they sort by filename.
 * Case-insensitive for ASCII with a case-sensitive tie-break; Chinese still
 * follows UTF-8 byte order (UI-04). */
int library_track_order_cmp(const LibraryTrack *a, const LibraryTrack *b);

int library_artist_count(void);
const char *library_artist_name(int idx);
int library_artist_id(int idx);
int library_artist_track_count(int idx);
/* 1 when `name` appears in the role-0 artist index (i.e. the browser's
 * 艺术家 page will have rows).  Album artist-only names such as the
 * "Various Artists" of a compilation are not in this index. */
int library_has_track_artist(const char *name);
/* Identity-aware check: same display name with different MBIDs is two
 * artists. */
int library_track_has_artist_id(const LibraryTrack *t, int artist_id);

/* Rebuild the in-memory snapshot from SQLite (UI thread, no scan running).
 * Useful after an external mount/unmount updated roots.present. */
int library_reload(void);
/* Split shell: publish the new replica only when its generation matches. */
int library_reload_expect(unsigned want_gen);

/* Explicit unmount: remove the root's tracks and hide them from the snapshot.
 * The settings UI should call this after unmounting; a later mount + rescan
 * will discover and probe the files again. */
int library_drop_root(const char *root_path);

/* Delete the SQLite database and recreate it from an empty schema, then start
 * a fresh background scan.  Destructive: all cached metadata is discarded.
 * Returns 1 when reset+scan started, 0 when a scan is already running, and
 * -1 on error. */
int library_rebuild(void);

/* Called from the UI thread once library_scanning() goes 0. Sorts the
 * append-only snapshot into its final order. */
void library_finalize_scan(void);

void library_shutdown(void);

#endif
