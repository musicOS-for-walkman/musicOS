/* ui_list_row.h - the rows of the library, the playlists, the files and the
 * queue: MediaRow, TrackRow, IconRow, PinnedAlbum, LetterHeading, label.
 *
 * These rows are drawn twice, by LVGL and by the GPU (gpu_row.c).
 * ui_list_row_draw() says what a row looks like, as texts, a cover and a line;
 * both renderers only paint that list, so they cannot drift apart.
 */
#ifndef PLAYER_UI_LIST_ROW_H
#define PLAYER_UI_LIST_ROW_H

#include "frontends/lvgl/ui/cover_thumbs.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_theme.h"

typedef enum {
    UI_LROW_MEDIA = 0,  /* cover and two lines: an album, an artist    */
    UI_LROW_MEDIA_S,    /* the same, smaller: a track in a mixed list  */
    UI_LROW_TRACK,      /* number, title, time: a track of one album   */
    UI_LROW_ICON,       /* icon and title: a page, a folder            */
    UI_LROW_ICON_2,     /* the same with a second line                 */
    UI_LROW_ALBUM,      /* heading: an album with a play button        */
    UI_LROW_LETTER,     /* heading: a letter                           */
    UI_LROW_LABEL,      /* dim label above a group                     */
    UI_LROW_KINDS
} UiListRowKind;

#define UI_LROW_MAX_H  UI_ROW_L
/* The play button of an album heading, from its right edge. */
#define UI_LROW_PLAY_W 84

typedef struct {
    UiListRowKind kind;
    int w;              /* UI_SCREEN_W, or less beside the letters */
    char title[128];
    char sub[256];
    char value[64];
    char icon[8];
    char number[8];
    /* Cover: see cover_thumb_set_track_group(). */
    char cover[512];
    char track[512];
    char group[256];
    int chevron;
    int playing;
    int passed;         /* the queue is past it */
} UiListRow;

typedef struct {
    const char *text;
    const lv_font_t *font;
    UiColorId color;
    int x, y, w;
    lv_text_align_t align;
} UiListRowText;

#define UI_LROW_TEXTS 5

typedef struct {
    int h;
    UiListRowText text[UI_LROW_TEXTS];
    int texts;
    int cover, cover_x, cover_y;    /* size; 0 = none */
    int line_x, line_w;             /* width 0 = none */
    UiColorId line;
} UiListRowDraw;

int  ui_list_row_h(UiListRowKind kind);
/* The texts point into `r`. */
void ui_list_row_draw(UiListRowDraw *d, const UiListRow *r, const UiFonts *f);

/* The LVGL widgets of one row. */
typedef struct {
    CoverThumb cover;
    lv_obj_t *text[UI_LROW_TEXTS];
    lv_obj_t *line;
} UiListRowView;

void ui_list_row_create(UiListRowView *v, lv_obj_t *row, const UiFonts *f);
void ui_list_row_bind(UiListRowView *v, const UiListRow *r, const UiFonts *f);

#endif /* PLAYER_UI_LIST_ROW_H */
