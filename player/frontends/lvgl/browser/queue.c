/* browser_queue.c - turn the rows of the current browser page into a queue.
 *
 * The queue is the visible list: album detail becomes the album, artist detail
 * the artist's tracks, a folder the audio files in that folder, and "all
 * tracks" the displayed album-ordered library.  Using the page rows instead of
 * re-querying the library keeps the playlist identical to what the user saw
 * (including any display cap) and gives folders a filename order for free.
 *
 * See browser_internal.h and ADR-0039.
 */
#include "frontends/lvgl/browser/internal.h"

/* `clicked` < 0 collects every playable row and skips start_out. */
static int queue_collect(const BrowserItem *items, int count, int clicked,
                         int from_paths, int *out, int cap, int *start_out) {
    if (!items || !out || count <= 0 || cap <= 0) return 0;
    if (clicked >= count) return 0;

    int n = 0;
    int start = -1;
    int library_n = ui_lib_count();
    for (int i = 0; i < count && n < cap; i++) {
        const BrowserItem *it = &items[i];
        int idx;
        if (from_paths) {
            if (it->type != IT_PLAY_PATH) continue;
            idx = ui_lib_find_path(it->path);
            if (idx < 0) continue;
        } else {
            if (it->type != IT_PLAY_INDEX) continue;
            /* The row carries the path recorded when the page was built:
             * resolving it now binds the click to what the user saw even if
             * the library order changed in between (final review P0). */
            idx = it->path[0] ? ui_lib_find_path(it->path) : it->index;
            if (idx < 0 || idx >= library_n) continue;
        }
        if (i == clicked) start = n;
        out[n++] = idx;
    }
    if (clicked >= 0) {
        if (start < 0 || n <= 0) return 0;
        *start_out = start;
    }
    return n;
}

int browser_queue_from_items(const BrowserItem *items, int count, int clicked,
                             int from_paths, int *out, int cap,
                             int *start_out) {
    if (!start_out) return 0;
    return queue_collect(items, count, clicked, from_paths, out, cap, start_out);
}

int browser_queue_all_from_items(const BrowserItem *items, int count,
                                 int from_paths, int *out, int cap) {
    return queue_collect(items, count, -1, from_paths, out, cap, NULL);
}

void browser_trail_save(const BrowserUI *b, char *out, size_t n) {
    size_t used = 0;
    out[0] = 0;
    for (int i = 0; i < b->depth; i++) {
        int k = snprintf(out + used, n - used, "%s%d", i ? "," : "",
                         b->stack[i].scroll_y);
        if (k < 0 || (size_t)k >= n - used) {
            out[used] = 0;
            return;
        }
        used += (size_t)k;
    }
}

void browser_trail_apply(BrowserUI *b, const char *trail) {
    for (int i = 0; i < b->depth && *trail; i++) {
        b->stack[i].scroll_y = atoi(trail);
        trail += strcspn(trail, ",");
        if (*trail) trail++;
    }
}
