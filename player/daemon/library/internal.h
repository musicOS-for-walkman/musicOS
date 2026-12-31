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
#include "shared/wire/strpool.h"

#include <pthread.h>
#include <sqlite3.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/stat.h>

/* A row being built from tags or a database record, before it is stored. */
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
} LibraryRow;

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
    LibraryTrack *tracks;          /* LIBRARY_MAX_TRACKS rows, in .bss */
    StrPool *pool;                 /* the strings of those rows */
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
    int root_returned;            /* absent last time, present at init */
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
void track_from_row(sqlite3_stmt *st, LibraryRow *t);
void track_store(LibraryTrack *t, const LibraryRow *row);
void clear_tracks(void);
void snapshot_lock(void);
void snapshot_unlock(void);
void publish_track(const LibraryRow *t);
int track_cmp_path(const void *a, const void *b);
void library_finalize_scan(void);

/* ---- a root that was away (returning.c) ----------------------------- */
/* Remember that root_id has rows but was absent until now. */
void library_note_returned(sqlite3 *db, int root_id);
/* The cover beside the last file asked for: one lookup per folder. */
typedef struct {
    char dir[512];
    char cover[512];
} FolderCover;
void folder_cover_bind(sqlite3_stmt *st, int col, const char *path, FolderCover *fc);

typedef struct {
    char *path;          /* malloc'd: 50000 fixed buffers would be 26 MB */
    int root;
    int ignored;
} ScanItem;

typedef struct {
    ScanItem *items;
    int n;
    int cap;
    int errors;          /* opendir/stat/realloc failures: snapshot incomplete */
} ScanList;

/* ---- scanner (library_scan.c) --------------------------------------- */
void scan_list_free(ScanList *l);
void scan_dir(const char *dir, int root, int inherited_ignored,
              ScanList *list, ScanList *m3u);
/* Remember a directory whose own dotfile ignores it (ignored.c). */
void library_note_ignored(const char *dir);
void *scanner_thread(void *arg);
void library_scan_start(void);
int library_scan_join(void);

#endif /* PLAYER_LIBRARY_INTERNAL_H */
