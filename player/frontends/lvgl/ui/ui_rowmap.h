/* ui_rowmap.h - where the rows of a list are.
 *
 * A list is drawn twice, by LVGL (ui_list.c) and by the GPU (gpu_browser.c).
 * Both ask here, so a row is at the same place in both.  Rows are either all
 * `row_h` tall or have their own position in `y`; rows listed in `heads` stay
 * at the top of the view while the rows of their group pass below.
 *
 * Positions are design pixels from the top of the first row.  No state.
 */
#ifndef PLAYER_UI_ROWMAP_H
#define PLAYER_UI_ROWMAP_H

typedef struct {
    int count;
    int row_h;          /* without `y` */
    const int *y;       /* count + 1 positions, rising; the last is the end */
    const int *heads;   /* rows, rising */
    int head_count;
} UiRowMap;

/* Top of `row`; for `count` the end of the list. */
int ui_rowmap_y(const UiRowMap *m, int row);
/* The last row that starts at or above `y`, 0 above the list, -1 when empty.
 * The space between two rows belongs to the upper one. */
int ui_rowmap_at(const UiRowMap *m, int y);
/* The heading of the group at `y`, or -1. */
int ui_rowmap_head(const UiRowMap *m, int y);
/* Where that heading, `h` tall, is drawn when `y` is the top of the view:
 * 0, or less while the next heading pushes it out. */
int ui_rowmap_head_y(const UiRowMap *m, int y, int h);

#endif /* PLAYER_UI_ROWMAP_H */
