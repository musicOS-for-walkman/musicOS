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
#include "frontends/lvgl/ui/ui_list.h"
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

#define B_LIST_TOP 50
#define B_ROW_H 92
#define B_POOL 14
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
    IT_M3U,
    /* Fixed first row on leaf pages: start random playback of the page's
     * playable rows.  Never appears in a queue. */
    IT_SHUFFLE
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

typedef struct {
    lv_obj_t *row;
    lv_obj_t *lead;   /* 92 px left slot: cover or icon */
    lv_obj_t *icon;
    lv_obj_t *title;
    lv_obj_t *sub;
    lv_obj_t *value;
    lv_obj_t *chevron;
    CoverThumb cover;
} PoolRow;

/* Scroll letter and A-Z grid (letters.c). */
#define B_LETTERS 27            /* '#', then A-Z */
typedef struct {
    lv_obj_t *bubble;           /* large letter, shown while scrolling */
    lv_obj_t *bubble_label;
    lv_timer_t *timer;          /* starts the fade once scrolling stops */
    lv_obj_t *grid;
    lv_obj_t *cells[B_LETTERS];
    int first[B_LETTERS];       /* first row of each section, -1 = none */
    int current;                /* section the bubble shows */
    int open;                   /* the grid covers the list */
} LetterIndex;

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
    PoolRow pool[B_POOL];

    int visible;
    BrowserPage page;
    BrowserPage stack[B_STACK_MAX];
    int depth;

    /* One extra slot: a leaf page may prepend the random-play row after the
     * display cap has already filled B_MAX_ITEMS track rows. */
    BrowserItem items[B_MAX_ITEMS + 1];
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
    lv_obj_t *drawer;            /* m3u long-press action sheet */
    lv_obj_t *drawer_scrim;
    int drawer_gpu;
    char drawer_path[512];
    char drawer_name[128];
    lv_obj_t *folder_sheet;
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
void browser_items_clear(BrowserUI *b);
/* Make the page the first `n` entries of sort_buf, one track row each. */
void browser_items_lazy(BrowserUI *b, int n);
/* Library index of an on-demand row, -1 for any other row. */
int browser_lazy_track(const BrowserUI *b, int row);
/* Row `row` (< item_count).  Valid until B_LAZY_CACHE other rows were asked
 * for or the page is rebuilt. */
BrowserItem *browser_item(BrowserUI *b, int row);

/* ---- scroll letter and A-Z grid (letters.c) ------------------------- */
void letters_create(BrowserUI *b);
void letters_destroy(BrowserUI *b);
/* From the scroll event: shows the letter when a finger moved the list. */
void letters_scrolled(BrowserUI *b);
/* Hide the letter and the grid. */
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
void browser_build_row(UiList *l, int slot, lv_obj_t *row);
void browser_bind_row(UiList *l, int slot, int index);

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
const char *artist_name(const MfTrackInfo *t);
const char *album_artist_name(const MfTrackInfo *t);
const char *album_artist_display(const char *name);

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

/* On the All Tracks pages, fill queue_buf with every track in display order,
 * also those past B_MAX_ITEMS, and set *start to the clicked row (`clicked` < 0
 * for shuffle).  Returns the count, or 0 on any other page. */
int browser_full_track_queue(BrowserUI *b, int clicked, int *start);

/* Prepend the "Shuffle" row to a leaf page (tracks, album/artist detail,
 * m3u tracks, file directory) when it has at least one playable row.  Returns
 * the number of playable rows, or 0 when no row was inserted. */
int browser_page_add_shuffle(BrowserUI *b);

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
