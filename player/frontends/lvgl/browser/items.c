/* items.c - the rows of a browser page, and the small string helpers the page
 * builders share.
 *
 * Most pages fill BrowserUI.items when they are built.  The All Tracks pages
 * can have tens of thousands of rows, so they only record the library indices
 * (sort_buf) and browser_item() makes each row when it is needed.
 *
 * See internal.h for the state shared with browser.c.
 */
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/app/app_runtime.h"

void ui_trim(char *s) {
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
}

const char *ui_base_name(const char *path) {
    const char *p = strrchr(path, '/');
    return p ? p + 1 : path;
}

void ui_path_dirname(const char *path, char *out, size_t cap) {
    const char *p = strrchr(path, '/');
    if (!p) {
        snprintf(out, cap, ".");
        return;
    }
    size_t n = (size_t)(p - path);
    if (n == 0) n = 1;
    if (n >= cap) n = cap - 1;
    memcpy(out, path, n);
    out[n] = 0;
}

int ui_has_suffix(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && !strcasecmp(s + n - m, suffix);
}

/* One list for the whole player: ui_media_is_audio_path() decides, so the file
 * view can never offer a file the library cannot index (LIB-01). */
int ui_is_audio(const char *name) {
    return ui_media_is_audio_path(name);
}

void ui_human_size(long long bytes, char *out, size_t cap) {
    if (bytes >= 1024LL * 1024) snprintf(out, cap, "%.1f MB", bytes / 1048576.0);
    else if (bytes >= 1024) snprintf(out, cap, "%.0f KB", bytes / 1024.0);
    else snprintf(out, cap, "%lld B", bytes);
}

const char *browser_count_text(const char *fmt, int n) {
    static char bufs[4][64];
    static unsigned turn;
    char *out = bufs[turn++ % 4], digits[16], number[24];
    int len = snprintf(digits, sizeof(digits), "%d", n), k = 0;
    for (int i = 0; i < len; i++) {
        if (i && (len - i) % 3 == 0 && digits[i - 1] != '-') number[k++] = ',';
        number[k++] = digits[i];
    }
    number[k] = 0;
    const char *at = strstr(fmt, "%d");
    int before = at ? (int)(at - fmt) : 0;
    snprintf(out, sizeof(bufs[0]), "%.*s%s%s", before, fmt, number,
             at ? at + 2 : "");
    return out;
}

const char *browser_tracks_text(int n) {
    return n == 1 ? TR(STR_BR_ONE_TRACK)
                  : browser_count_text(TR(STR_BR_COUNT_TRACKS), n);
}

const char *browser_albums_text(int n) {
    return n == 1 ? TR(STR_BR_ONE_ALBUM)
                  : browser_count_text(TR(STR_BR_COUNT_ALBUMS), n);
}

void set_section(BrowserUI *b, const char *text) {
    snprintf(b->section_text, sizeof(b->section_text), "%s", text ? text : "");
}

void set_empty(BrowserUI *b, const char *text) {
    snprintf(b->empty_text, sizeof(b->empty_text), "%s", text ? text : "");
}

static void item_fill(BrowserItem *it, int type, int index,
                      const char *path, const char *arg,
                      const char *icon, const char *title, const char *sub,
                      const char *value, int chevron) {
    memset(it, 0, sizeof(*it));
    it->type = type;
    it->index = index;
    it->chevron = chevron;
    if (path) snprintf(it->path, sizeof(it->path), "%s", path);
    if (arg) snprintf(it->arg, sizeof(it->arg), "%s", arg);
    if (icon) snprintf(it->icon, sizeof(it->icon), "%s", icon);
    if (title) snprintf(it->title, sizeof(it->title), "%s", title);
    if (sub) snprintf(it->sub, sizeof(it->sub), "%s", sub);
    if (value) snprintf(it->value, sizeof(it->value), "%s", value);
}

void item_add(BrowserUI *b, int type, int index, const char *path,
              const char *arg, const char *icon, const char *title,
              const char *sub, const char *value, int chevron) {
    if (b->item_count >= B_MAX_ITEMS) return;
    item_fill(&b->items[b->item_count++], type, index, path, arg, icon, title,
              sub, value, chevron);
}

static void track_fill(BrowserItem *it, int idx, const char *sub_override) {
    const MfTrackInfo *t = ui_lib_borrow(idx);
    if (!t) {   /* the library shrank under a page made on demand */
        item_fill(it, IT_NONE, -1, NULL, NULL, NULL, NULL, NULL, NULL, 0);
        return;
    }
    int duration = (int)(t->duration_ms / 1000);
    char dur[32], sub_buf[160];
    snprintf(dur, sizeof(dur), "%d:%02d", duration / 60, duration % 60);
    const char *raw_sub = sub_override ? sub_override : artist_name(t);
    item_fill(it, IT_PLAY_INDEX, idx, t->path, NULL, LV_SYMBOL_AUDIO,
              ui_lib_title(t),
              i18n_localize(raw_sub, sub_buf, sizeof(sub_buf)), dur, 0);
}

void add_track_item(BrowserUI *b, int idx, const char *sub_override) {
    if (b->item_count >= B_MAX_ITEMS || !ui_lib_borrow(idx)) return;
    track_fill(&b->items[b->item_count++], idx, sub_override);
}

void browser_items_clear(BrowserUI *b) {
    b->item_count = 0;
    b->lazy_rows = 0;
    for (int i = 0; i < B_LAZY_CACHE; i++) b->lazy_owner[i] = -1;
}

void browser_items_lazy(BrowserUI *b, int n) {
    browser_items_clear(b);
    b->lazy_rows = n;
    b->item_count = n;
}

int browser_lazy_track(const BrowserUI *b, int row) {
    int i = row - (b->item_count - b->lazy_rows);
    return b->lazy_rows && i >= 0 && i < b->lazy_rows ? b->sort_buf[i] : -1;
}

BrowserItem *browser_item(BrowserUI *b, int row) {
    int idx = browser_lazy_track(b, row);
    if (idx < 0) return &b->items[row];
    int slot = row % B_LAZY_CACHE;
    if (b->lazy_owner[slot] != row) {
        track_fill(&b->lazy[slot], idx, NULL);
        b->lazy_owner[slot] = row;
    }
    return &b->lazy[slot];
}
