/* ui_rowmap.c - see ui_rowmap.h. */
#include "frontends/lvgl/ui/ui_rowmap.h"

#include <stddef.h>

int ui_rowmap_y(const UiRowMap *m, int row) {
    if (row < 0) row = 0;
    if (row > m->count) row = m->count;
    return m->y ? m->y[row] : row * m->row_h;
}

int ui_rowmap_at(const UiRowMap *m, int y) {
    if (m->count <= 0) return -1;
    if (y <= 0) return 0;
    if (!m->y) {
        int row = m->row_h > 0 ? y / m->row_h : 0;
        return row < m->count ? row : m->count - 1;
    }
    int lo = 0, hi = m->count - 1;
    while (lo < hi) {
        int mid = lo + (hi - lo + 1) / 2;
        if (m->y[mid] <= y) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

/* Position in `heads` of the last heading at or above `y`, or -1. */
static int head_index(const UiRowMap *m, int y) {
    int lo = 0, hi = m->heads ? m->head_count : 0;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (ui_rowmap_y(m, m->heads[mid]) <= y) lo = mid + 1;
        else hi = mid;
    }
    return lo - 1;
}

int ui_rowmap_head(const UiRowMap *m, int y) {
    int i = head_index(m, y);
    return i < 0 ? -1 : m->heads[i];
}

int ui_rowmap_head_y(const UiRowMap *m, int y, int h) {
    int i = head_index(m, y);
    if (i < 0 || i + 1 >= m->head_count) return 0;
    int room = ui_rowmap_y(m, m->heads[i + 1]) - y;
    return room < h ? room - h : 0;
}
