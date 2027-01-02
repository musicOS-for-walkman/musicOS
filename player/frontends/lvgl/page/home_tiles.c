/* home_tiles.c - see home_tiles.h. */
#include "frontends/lvgl/page/home_tiles.h"

#include <stdio.h>
#include <string.h>

/* Stored names by tile id; never rename one, saved menus refer to them. */
static const char *const k_names[HOME_TILE_COUNT] = {
    "playlists", "library", "files", "bluetooth", "visualizer", "settings",
    "usbdac", "btsink", "power", "eq", "airplay", "apimcp",
    "back", "usbstorage",
};

void home_tiles_default(HomeTiles *t) {
    memset(t, 0, sizeof(*t));
    t->order[0] = QUICK_TILE_BACK;
    for (int i = 1; i <= QUICK_TILE_BACK; i++) t->order[i] = (unsigned char)(i - 1);
    t->order[QUICK_TILE_UMS] = QUICK_TILE_UMS;
}

int home_tiles_equal(const HomeTiles *a, const HomeTiles *b) {
    return memcmp(a, b, sizeof(*a)) == 0;
}

int home_tiles_hidden_count(const HomeTiles *t) {
    int n = 0;
    for (int i = 0; i < HOME_TILE_COUNT; i++) n += t->hidden[i] ? 1 : 0;
    return n;
}

void home_tiles_move(HomeTiles *t, int from, int to) {
    if (from < 0 || to < 0 || from >= HOME_TILE_COUNT || to >= HOME_TILE_COUNT)
        return;
    unsigned char id = t->order[from];
    for (; from < to; from++) t->order[from] = t->order[from + 1];
    for (; from > to; from--) t->order[from] = t->order[from - 1];
    t->order[to] = id;
}

void home_tiles_format(const HomeTiles *t, char *buf, size_t cap) {
    size_t len = 0;
    if (!cap) return;
    buf[0] = 0;
    for (int i = 0; i < HOME_TILE_COUNT && len < cap; i++) {
        int id = t->order[i];
        int n = snprintf(buf + len, cap - len, "%s%s%s", i ? "," : "",
                         t->hidden[id] ? "-" : "", k_names[id]);
        if (n < 0) return;
        len += (size_t)n;
    }
}

static int id_of(const char *name, size_t len) {
    for (int i = 0; i < HOME_TILE_COUNT; i++)
        if (strlen(k_names[i]) == len && !memcmp(k_names[i], name, len)) return i;
    return -1;
}

void home_tiles_parse(HomeTiles *t, const char *text) {
    HomeTiles def;
    unsigned char seen[HOME_TILE_COUNT] = {0};
    int n = 0;
    home_tiles_default(&def);
    memset(t, 0, sizeof(*t));
    for (const char *p = text ? text : ""; *p;) {
        size_t len = strcspn(p, ",");
        int hide = *p == '-';
        int id = id_of(p + hide, len - (size_t)hide);
        if (id >= 0 && !seen[id]) {
            seen[id] = 1;
            t->hidden[id] = (unsigned char)hide;
            t->order[n++] = (unsigned char)id;
        }
        p += len;
        if (*p) p++;
    }
    for (int i = 0; i < HOME_TILE_COUNT; i++)
        if (!seen[def.order[i]]) t->order[n++] = def.order[i];
}

static int collect(const HomeTiles *t, int hidden, unsigned char *out) {
    int n = 0;
    for (int i = 0; i < HOME_TILE_COUNT; i++)
        if (!t->hidden[t->order[i]] == !hidden) out[n++] = t->order[i];
    return n;
}

int home_tiles_main(const HomeTiles *t, unsigned char out[QUICK_TILE_SLOTS]) {
    int n = collect(t, 0, out);
    if (home_tiles_hidden_count(t) == 1) n += collect(t, 1, out + n);
    else if (home_tiles_hidden_count(t) > 1) out[n++] = QUICK_TILE_MORE;
    return n;
}

int home_tiles_more(const HomeTiles *t, unsigned char out[QUICK_TILE_SLOTS]) {
    if (home_tiles_hidden_count(t) < 2) return 0;
    out[0] = QUICK_TILE_MAIN;
    return 1 + collect(t, 1, out + 1);
}
