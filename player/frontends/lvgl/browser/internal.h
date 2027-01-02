/* browser_internal.h - the file browser's shared types and page builders.
 *
 * browser.c was 967 lines holding three browsers in one file: m3u
 * playlists, the media library (tracks/albums/artists) and the directory
 * tree.  Each now has its own builder file; browser.c keeps the shell, the
 * row pool, page dispatch and the click handling.
 *
 * Private to the module.
 */
#ifndef PLAYER_BROWSER_INTERNAL_H
#define PLAYER_BROWSER_INTERNAL_H

#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/ui/ui_library.h"
#include "shared/i18n.h"
#include "shared/pathcfg.h"
#include "frontends/lvgl/ui/cover_thumbs.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_list.h"
#include "frontends/lvgl/ui/ui_list_row.h"
#include "frontends/lvgl/ui/ui_nfo.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <ctype.h>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define B_POOL 14
/* Room for the letters at the right edge. */
#define B_RAIL_W 48
#define B_STACK_MAX 12
/* Rows a page can fill in advance.  The All Tracks pages are not bound by it:
 * their rows are made on demand (browser_item()). */
#define B_MAX_ITEMS 8000
/* On-demand rows kept; more than the pool and the GPU atlas show at once. */
#define B_LAZY_CACHE 32
#define B_MAX_M3U 64
#define B_MAX_DIR 400

typedef struct UiTextPad UiTextPad;

typedef enum {
    BP_M3U = 0,
    BP_M3U_TRACKS,
    BP_LIB_ROOT,
    BP_LIB_TRACKS,
    BP_LIB_ALBUMS,
    BP_LIB_ARTISTS,
    BP_LIB_ALBUM,
    BP_LIB_ARTIST,
    BP_LIB_HIRES,
    BP_LIB_HIRES_TRACKS,
    BP_LIB_HIRES_ALBUMS,
    BP_LIB_HIRES_ARTISTS,
    BP_LIB_HIRES_ALBUM,
    BP_LIB_HIRES_ARTIST,
    /* Flat track list of one artist, one level below the artist's albums. */
    BP_LIB_ARTIST_TRACKS,
    BP_LIB_HIRES_ARTIST_TRACKS,
    BP_FILES_ROOT,
    BP_FILES_DIR
} BrowserPageType;

typedef enum {
    IT_NONE = 0,
    IT_PLAY_INDEX,
    IT_PLAY_PATH,
    IT_ALBUM,
    IT_ARTIST,
    IT_ARTIST_TRACKS,   /* "All Tracks" row on an artist's album page */
    IT_DIR,
    IT_M3U
} BrowserItemType;

typedef struct {
    int type;
    int index;
    char path[512];
    char arg[128];
    char arg2[128];
    char icon[8];
    char title[128];
    char sub[160];
    char value[48];
    int chevron;
} BrowserItem;

typedef struct {
    int type;
    char arg[512];
    char arg2[128];
    int scroll_y;   /* saved when the page is pushed, restored on back */
    /* Artist lists and artist pages: grouped by album artist instead of by the
     * artists credited on each track.  Pages opened from one keep it. */
    int album_artists;
    /* Album pages: show only the tracks that credit this artist; "" = all. */
    char credit[128];
} BrowserPage;

typedef struct {
    char path[512];
    char name[128];
    int count;
} M3UEntry;

/* The rows of a page with their places (rows.c). */
typedef struct {
    int *ref;                   /* an item, or -1 - value of a heading */
    int *y;                     /* design pixels; one more than rows */
    uint8_t *kind;              /* UiListRowKind */
    int *heads;                 /* rows that stay at the top */
    int count, head_count, cap;
} BrowserRows;

/* The letters at the edge, the large letter and the letter page (letters.c). */
#define B_LETTERS 27            /* '#', then A-Z */
typedef struct {
    int on;                     /* this page has letters */
    int first[B_LETTERS];       /* first row of each letter, -1 = none */
    lv_obj_t *rail;
    lv_obj_t *step[B_LETTERS];  /* a letter or a dot; the first is '#' */
    lv_obj_t *mark;             /* circle with the current letter */
    lv_obj_t *mark_label;
    int current;                /* letter in the circle */
    int dragged;                /* letter under the finger */
    uint32_t mark_ms;
    int mark_late;
    lv_obj_t *bubble;           /* large letter beside the finger */
    lv_obj_t *bubble_label;
    lv_obj_t *scrim;            /* fades the rows */
    lv_timer_t *timer;          /* ends both after the last touch */
    lv_obj_t *grid;
    lv_obj_t *cells[B_LETTERS];
    int open;                   /* the letter page covers the list */
} LetterIndex;

/* What stands around the rows (page_top.c). */
typedef struct {
    lv_obj_t *shuffle;          /* header buttons */
    lv_obj_t *letters;
    lv_obj_t *views;            /* By album | A to Z */
    UiSegmented view;
    lv_obj_t *bottom;
    lv_obj_t *collection;       /* cover, facts, Play, Shuffle */
    lv_obj_t *meta;
    CoverThumb cover;
    lv_obj_t *art;              /* the sharp cover, above the thumbnail */
    uint8_t *art_data;
    lv_image_dsc_t art_dsc;
    unsigned art_number;        /* request on its way, 0 = none */
    int height;                 /* of the collection: the rows start below */
} PageTop;

/* The text about the album or artist (about.c). */
typedef struct {
    UiNfo nfo;                  /* of this page */
    lv_obj_t *preview;          /* its first lines, below the cover */
    lv_obj_t *first;
    lv_obj_t *arrow;
    lv_obj_t *line;
    UiShell page;               /* exists while `open` */
    int open;
} About;

struct BrowserUI {
    const UiFonts *fonts;
    BrowserHooks hooks;

    lv_obj_t *overlay;
    lv_obj_t *header;
    lv_obj_t *title;
    lv_obj_t *subtitle;
    lv_obj_t *back_btn;
    lv_obj_t *host;
    UiList list;                 /* windowed row pool (ui_list.c) */
    UiListRowView pool[B_POOL + 1];  /* the last one is the pinned heading */
    BrowserRows rows;
    int row_w;
    PageTop top;
    About about;
    /* All Tracks is sorted by title; 0 = by album. */
    int tracks_by_title;
    char playing_path[512];

    int visible;
    BrowserPage page;
    BrowserPage stack[B_STACK_MAX];
    int depth;

    BrowserItem items[B_MAX_ITEMS];
    int item_count;
    /* All Tracks pages: the last `lazy_rows` rows of the page are library
     * indices in sort_buf; browser_item() turns them into BrowserItems. */
    int lazy_rows;
    BrowserItem lazy[B_LAZY_CACHE];
    int lazy_owner[B_LAZY_CACHE];
    LetterIndex letters;
    /* Scratch for the display order (library indices) and for the queue
     * snapshot handed to the player.  Both live here so page builds and row
     * taps do not put large arrays on the UI thread's stack. */
    int sort_buf[UI_LIB_MAX_TRACKS];
    int queue_buf[UI_LIB_MAX_TRACKS];
    char section_text[96];
    char empty_text[96];

    M3UEntry m3u[B_MAX_M3U];
    int m3u_count;

    unsigned lib_gen;            /* generation the current page was built from */
    unsigned cover_version;      /* last thumbnail completion seen */
    int gpu;                     /* render rows with GPU textures */
    int gpu_active;
    int modal;                   /* external LVGL sheet (song info) */
    int drawer_open;             /* m3u long-press action sheet */
    int folder_open;             /* directory action/stats sheet */
    uint32_t suppress_click;     /* long-press must not also activate a row */
    lv_obj_t *drawer_scrim;
    int drawer_gpu;
    char drawer_path[512];
    char drawer_name[128];
    lv_obj_t *folder_scrim;
    lv_obj_t *folder_body;
    lv_obj_t *folder_confirm;
    lv_obj_t *folder_picker;
    int folder_gpu;
    char folder_path[512];
    char folder_name[128];
    int folder_item;
    int folder_tracks;
    int folder_ignored;
    int folder_own_ignored;
    char folder_playlist_paths[32][512];
    char folder_playlist_names[32][128];
    int folder_playlist_count;
    UiTextPad *textpad;          /* rename m3u playlist */
};

/* ---- rows and helpers (items.c) ------------------------------------- */
void ui_trim(char *s);
const char *ui_base_name(const char *path);
void ui_path_dirname(const char *path, char *out, size_t n);
int ui_has_suffix(const char *name, const char *suffix);
int ui_is_audio(const char *name);
void ui_human_size(long long bytes, char *out, size_t n);
void set_section(BrowserUI *b, const char *text);
void set_empty(BrowserUI *b, const char *text);
void item_add(BrowserUI *b, int type, int index, const char *path,
              const char *arg, const char *icon, const char *title,
              const char *sub, const char *value, int chevron);
void add_track_item(BrowserUI *b, int idx, const char *sub_override);
/* `fmt` has one %d; the number gets separators: "24,929 tracks".  These texts
 * are valid until the fourth next call. */
const char *browser_count_text(const char *fmt, int n);
const char *browser_tracks_text(int n);     /* "1 track" */
const char *browser_albums_text(int n);     /* "3 albums" */
void browser_items_clear(BrowserUI *b);
/* Make the page the first `n` entries of sort_buf, one track row each. */
void browser_items_lazy(BrowserUI *b, int n);
/* Library index of an on-demand row, -1 for any other row. */
int browser_lazy_track(const BrowserUI *b, int row);
/* Row `row` (< item_count).  Valid until B_LAZY_CACHE other rows were asked
 * for or the page is rebuilt. */
BrowserItem *browser_item(BrowserUI *b, int row);

/* ---- rows with their places (rows.c) -------------------------------- */
/* After the page builder: headings, kinds and places of the rows. */
void browser_rows_build(BrowserUI *b);
void browser_rows_free(BrowserUI *b);
UiRowMap browser_row_map(const BrowserUI *b);
int browser_row_height(const BrowserUI *b, int row);
/* What the row looks like now. */
void browser_row_fill(BrowserUI *b, int row, UiListRow *out);
/* The item of a row, or -1 for a heading. */
int browser_row_item(const BrowserUI *b, int row);
/* The letter of a letter heading, or -1. */
int browser_row_letter(const BrowserUI *b, int row);
/* First item of the album under a heading and their number, or -1. */
int browser_row_album(const BrowserUI *b, int row, int *count);
/* The cover of a track, or `image` when there is one. */
void browser_row_cover(UiListRow *out, const MfTrackInfo *t, const char *image);
int browser_page_has_letters(const BrowserUI *b);

/* ---- around the rows (page_top.c) ------------------------------------ */
void page_top_create(BrowserUI *b);
void page_top_destroy(BrowserUI *b);
/* After browser_rows_build(): shows what the page has and places the rows. */
void page_top_built(BrowserUI *b);
/* Shows a large cover that was loaded meanwhile. */
void page_top_tick(BrowserUI *b);

/* ---- texts about an album or artist (about.c) ------------------------ */
void about_create(BrowserUI *b, lv_obj_t *parent, int y);
void about_destroy(BrowserUI *b);
/* Reads the text of the page.  Returns the height of its first lines, or 0. */
int about_page_built(BrowserUI *b);
void about_open(BrowserUI *b);
void about_close(BrowserUI *b);

/* ---- finding a letter (letters.c) ------------------------------------ */
void letters_create(BrowserUI *b);
void letters_destroy(BrowserUI *b);
/* After browser_rows_build(). */
void letters_page_built(BrowserUI *b);
/* From the scroll event: the circle follows the rows. */
void letters_scrolled(BrowserUI *b);
void letters_tick(BrowserUI *b);
/* The page with all letters. */
void letters_open(BrowserUI *b);
/* Hide the large letter and the letter page. */
void letters_close(BrowserUI *b);

/* ---- page stack / rows (browser.c) --------------------------------- */
void browser_toast(BrowserUI *b, const char *text);
/* 1 (and refreshes the page) when the library was rescanned since build. */
int browser_lib_stale(BrowserUI *b);
void refresh_list(BrowserUI *b);
void build_page(BrowserUI *b);

/* GPU row surface handoff: the sheets in browser_sheets.c stop the row scene
 * before they draw, so these two cross the file boundary too. */
void browser_gpu_stop(BrowserUI *b);
UiQueueOrigin current_origin(BrowserUI *b, int item);
/* From an album to the artist it is listed under; back leads to the album. */
void browser_open_album_artist(BrowserUI *b);
/* Play what the page holds: its tracks, or those of the pages below it. */
void browser_play_page(BrowserUI *b, int shuffled);
/* The scroll offset of every page above the queue's page, root first (queue.c).
 * apply() runs on the route that browser_ui_open_origin() has rebuilt. */
void browser_trail_save(const BrowserUI *b, char *out, size_t n);
void browser_trail_apply(BrowserUI *b, const char *trail);

/* ---- modal sheets (browser_sheets.c) -------------------------------- */
void m3u_menu_open(BrowserUI *b, const char *path, const char *name);
void m3u_menu_close(BrowserUI *b);
void folder_sheet_open(BrowserUI *b, const char *path, const char *name,
                       int item);
void folder_sheet_close(BrowserUI *b);

/* ---- m3u (browser_m3u.c) -------------------------------------------- */
int m3u_count_entries(const char *path);
void m3u_add(BrowserUI *b, const char *path);
void scan_m3u_dir(BrowserUI *b, const char *dir, int depth);
void m3u_sort(BrowserUI *b);
int m3u_load(BrowserUI *b, const char *path, int *out, int cap);
void build_m3u_tracks(BrowserUI *b);

/* ---- library (browser_library.c) ------------------------------------ */
void set_last_arg2(BrowserUI *b, const char *arg2);

void build_lib_root(BrowserUI *b);
void build_lib_tracks(BrowserUI *b);
void build_lib_albums(BrowserUI *b);
void build_lib_hires_root(BrowserUI *b);
void build_lib_hires_tracks(BrowserUI *b);
void build_lib_hires_albums(BrowserUI *b);
void build_lib_filter(BrowserUI *b, int by_album, int hires_only);
void build_lib_artist_albums(BrowserUI *b, int hires_only);

/* Fill b->sort_buf with the visible tracks in display order. */
int browser_lib_order(BrowserUI *b, int hires_only);
/* Albums in a run of library indices that is in display order. */
int browser_count_albums(const int *idx, int n);
int browser_same_album(int index_a, int index_b);
int browser_page_is_all_tracks(const BrowserUI *b);
int browser_page_is_artist(const BrowserUI *b);
/* The tracks below an artist or the library menu, in display order. */
int browser_tracks_below(BrowserUI *b, int *out, int cap);
int browser_menu_has_tracks(const BrowserUI *b);
const char *album_name(const MfTrackInfo *t);
const char *artist_name(const MfTrackInfo *t);
const char *album_artist_name(const MfTrackInfo *t);
const char *album_artist_display(const char *name);

/* ---- album, artist, playlist (collection.c) ------------------------- */
/* Tracks and playing time of the first `n` tracks in sort_buf. */
void browser_set_facts(BrowserUI *b, int n);
/* Cover of the page. */
void browser_collection_cover(BrowserUI *b, UiListRow *out);

/* ---- artist lists (artists.c) ---------------------------------------- */
/* Grouped as b->page.album_artists says. */
void build_lib_artists(BrowserUI *b, int hires_only);
/* Artists among the first `n` tracks of b->sort_buf. */
int browser_count_artists(const BrowserUI *b, int n, int album_artists);

/* ---- where a queue was started (origin.c) ---------------------------- */
/* A queue started below an artist keeps the whole way there: the origin is the
 * artist, with the page (and the album) packed into its two strings.  An
 * artist origin without that opens the artist's album page. */
void browser_origin_pack_artist(const BrowserUI *b, UiQueueOrigin *o);
/* Open the page of an artist origin; its parents are pushed on b->stack. */
void browser_origin_open_artist(BrowserUI *b, const UiQueueOrigin *o);

/* Library index whose cover represents the row: the track itself, an album's
 * first track, or one of an artist's own tracks.  -1 when the row has none. */
int browser_item_track(BrowserItem *it);

/* ---- artist images (artist_image.c) ---------------------------------- */
/* Image file for an IT_ARTIST row, or "" when there is none.  The lookup runs
 * on first display and is remembered in the row, so a long artist list only
 * touches the disk for the rows on screen.  Search order:
 *   1. <music root>/.artist-images/<name>.{jpg,jpeg,png} (internal, then SD),
 *      with / \ : * ? " < > | in the name written as _
 *   2. artist.{jpg,jpeg,png} in an album's folder or up to two levels above
 *   3. folder.{jpg,jpeg,png} in such a folder when it is named after the
 *      artist
 * Only albums credited to the artist are searched: the folder of an album they
 * are a guest on holds somebody else's picture. */
const char *browser_artist_image(BrowserItem *it);
/* Calls `look` for the folders of the artist's own albums and up to two levels
 * above each, until it returns 1.  Returns 0 when it never did. */
typedef int (*BrowserLook)(const char *dir, const char *artist, void *out);
int browser_artist_dirs(const char *artist, BrowserLook look, void *out);

/* On the All Tracks pages, fill queue_buf with every track in display order,
 * also those past B_MAX_ITEMS.  Returns the count, or 0 on any other page. */
int browser_full_track_queue(BrowserUI *b);

/* ---- queue snapshot (browser_queue.c) ------------------------------- */
/* Copy the playable rows of the current page into `out` in display order.
 * from_paths selects IT_PLAY_PATH (file folder) instead of IT_PLAY_INDEX
 * (library pages); paths missing from the library are skipped.  Returns the
 * number of entries and stores the row of `clicked` in *start_out, or 0 when
 * the clicked row is not playable. */
int browser_queue_from_items(const BrowserItem *items, int count, int clicked,
                             int from_paths, int *out, int cap,
                             int *start_out);

/* Copy every playable row on the page (the random-play row's scope).  Returns
 * the number of entries. */
int browser_queue_all_from_items(const BrowserItem *items, int count,
                                 int from_paths, int *out, int cap);

/* ---- files (browser_files.c) ---------------------------------------- */
typedef struct {
    char name[256];
    int is_dir;
    long long size;
} DirEntry;

int dir_entry_cmp(const void *a, const void *b);
void build_files_root(BrowserUI *b);
void build_files_dir(BrowserUI *b);

#endif /* PLAYER_BROWSER_INTERNAL_H */
