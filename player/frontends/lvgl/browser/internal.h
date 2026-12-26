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
#define B_MAX_ITEMS 1200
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
    BP_FILES_ROOT,
    BP_FILES_DIR
} BrowserPageType;

typedef enum {
    IT_NONE = 0,
    IT_PLAY_INDEX,
    IT_PLAY_PATH,
    IT_ALBUM,
    IT_ARTIST,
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
    /* Scratch for the display order (library indices) and for the queue
     * snapshot handed to the player.  Both live here so page builds and row
     * taps do not put 16 KB arrays on the UI thread's stack. */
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

/* ---- helpers (browser.c) -------------------------------------------- */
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
void add_track_item(BrowserUI *b, int idx, const char *sub_override);
void set_last_arg2(BrowserUI *b, const char *arg2);
void browser_build_row(UiList *l, int slot, lv_obj_t *row);
void browser_bind_row(UiList *l, int slot, int index);

void build_lib_root(BrowserUI *b);
void build_lib_tracks(BrowserUI *b);
void build_lib_albums(BrowserUI *b);
void build_lib_artists(BrowserUI *b);
void build_lib_hires_root(BrowserUI *b);
void build_lib_hires_tracks(BrowserUI *b);
void build_lib_hires_albums(BrowserUI *b);
void build_lib_hires_artists(BrowserUI *b);
void build_lib_filter(BrowserUI *b, int by_album, int hires_only);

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
