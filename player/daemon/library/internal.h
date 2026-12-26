/* library_internal.h - state shared by the library's scanner and query sides.
 *
 * library.c was 1356 lines: schema creation, row mapping, the snapshot the UI
 * reads, the artist index, and a 590-line background scanner.  The scanner is
 * now library_scan.c; everything else stays here until it earns its own file.
 *
 * One database, one track array, one scan thread: the state is one object and
 * the split is about who reads it, not about separating it.  Private to the
 * module.
 */
#ifndef PLAYER_LIBRARY_INTERNAL_H
#define PLAYER_LIBRARY_INTERNAL_H

#include "daemon/library/library.h"
#include "daemon/media/media.h"

#include <pthread.h>
#include <sqlite3.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/stat.h>

#define ROOT_COUNT 2
#define SCAN_BATCH 16
#define SCAN_SLEEP_US 25000
#define DB_TIMEOUT_MS 2000

#define ARTIST_INDEX_MAX 2048

typedef struct {
    const char *path;
    const char *kind;
    int id;
    int present;
} LibraryRoot;

typedef struct {
    int id;                        /* artists.id; 0 for fallback credit only */
    char name[MEDIA_ARTIST_LEN];
    int tracks;
} ArtistEntry;

/* ---- state owned by library.c --------------------------------------- */
/* One database, one track array, one scan thread: one object (REF-03).
 *
 * Concurrency contract, because it is not obvious from the field list:
 * `count` is append-only while a scan runs and is read without the lock by
 * the UI thread through __atomic_load_n(ACQUIRE) - a reader may see fewer
 * tracks than exist, never a torn entry, and never one being written.  The
 * scanner appends at index `count` and publishes with __atomic_store_n(RELEASE),
 * so anything a reader sees past the old count is fully written.  `sorted`,
 * `scanning`, `scan_done`, `scan_total` and `stop` follow the same
 * publish/release discipline; everything else is worker-only or init-only.
 * Anything that needs a consistent set of rows must go through the lock in
 * library.c (load_snapshot / finalize). */
typedef struct {
    sqlite3 *db;
    int inited;
    LibraryRoot roots[ROOT_COUNT];
    LibraryTrack tracks[LIBRARY_MAX_TRACKS];
    int count;
    volatile int sorted;
    pthread_t thread;
    int thread_started;
    volatile int stop;
    volatile int scanning;
    volatile int scan_done;
    volatile int scan_finished;   /* set once per completed scan, consumed by daemon */
    volatile int scan_total;
    int needs_reprobe;
    ArtistEntry artist_index[ARTIST_INDEX_MAX];
    int artist_count;
    unsigned generation;
    unsigned index_generation;
} Library;

extern Library g_lib;


/* ---- helpers (library.c) -------------------------------------------- */
int64_t realtime_ms(void);
int64_t stat_mtime_ns(const struct stat *st);
void artist_sort_key(const char *artist, char *out, size_t n);
int db_create_schema(sqlite3 *db, int *created);
int db_has_column(sqlite3 *db, const char *table, const char *column);
int db_add_column(sqlite3 *db, const char *table, const char *column,
                  const char *type);
int load_roots(sqlite3 *db);
void load_track_artists(sqlite3 *db, int n);
int load_snapshot(sqlite3 *db);
int has_audio_suffix(const char *name);
void strip_ext(const char *name, char *out, size_t n);
void sibling_cover(const char *file, char *out, size_t n);
void path_relative(const char *root, const char *file, char *out, size_t n);
void mkdir_parent(const char *path);
int db_exec(sqlite3 *db, const char *sql);
/* Playlist index helpers shared by the scanner and the UI edit hooks. */
int playlist_db_replace(sqlite3 *db, const char *path, int root_id);
int playlist_db_forget(sqlite3 *db, const char *path);
int playlist_root_id(const char *path);
int db_open(const char *path, sqlite3 **out);
void track_from_row(sqlite3_stmt *st, LibraryTrack *t);
void publish_track(const LibraryTrack *t);
int track_cmp_path(const void *a, const void *b);
void library_finalize_scan(void);

/* ---- scanner (library_scan.c) --------------------------------------- */
void *scanner_thread(void *arg);
void library_scan_start(void);
int library_scan_join(void);

#endif /* PLAYER_LIBRARY_INTERNAL_H */
