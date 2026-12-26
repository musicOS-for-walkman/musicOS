/* browser_library.c - the media-library pages: tracks, albums, artists, and the per-album
 * or per-artist filtered list.
 *
 * Every track list is sorted by album identity (album artist + album), then
 * disc and track number (ui_lib_index_cmp).  The same order is what the
 * queue builder copies, so the temporary playlist matches the rows on screen.
 *
 * See browser_internal.h for the state shared with browser.c.
 */
#include "frontends/lvgl/browser/internal.h"

const char *album_name(const MfTrackInfo *t) {
    return t && t->album[0] ? t->album : UI_LIB_UNKNOWN_ALBUM;
}

const char *artist_name(const MfTrackInfo *t) {
    return t && t->artist[0] ? t->artist : UI_LIB_UNKNOWN_ARTIST;
}

/* Hi-Res definition used by the library category: above CD (16 bit / 44.1 kHz)
 * or DSD, whose sample_rate/bit_depth fields are not PCM-style.  48 kHz/16 bit
 * is deliberately not promoted: it is a CD-rate family, not hi-res. */
static int track_is_hires(const MfTrackInfo *t) {
    if (!t) return 0;
    if (t->codec[0] && strstr(t->codec, "DSD")) return 1;
    if (t->bit_depth > 16) return 1;
    if (t->sample_rate > 48000) return 1;
    return 0;
}

/* Album grouping uses the album artist, not each track's credit.  Compilations
 * therefore collapse under Various Artists instead of being attached to the
 * first featured artist (ADR-0019). */
const char *album_artist_name(const MfTrackInfo *t) {
    /* Same fallback as the store helper: an untagged album artist groups under
     * the track artist, not under "unknown". */
    if (!t) return UI_LIB_UNKNOWN_ARTIST;
    if (t->album_artist[0]) return t->album_artist;
    if (t->artist[0]) return t->artist;
    return UI_LIB_UNKNOWN_ARTIST;
}

const char *album_artist_display(const char *name) {
    if (name && !strcasecmp(name, "Various Artists")) return "多位艺术家";
    return name;
}

int track_has_artist(const MfTrackInfo *t, const char *name) {
    if (!t || !name) return 0;
    int n = t->artist_count;
    if (n > MF_MAX_TRACK_ARTISTS) n = MF_MAX_TRACK_ARTISTS;
    for (int i = 0; i < n; i++)
        if (!strcmp(t->artists[i], name)) return 1;
    /* Files without an ARTISTS tag fall back to the display credit, exactly
     * like the store's library_track_artists(). */
    return n == 0 && !strcmp(t->artist, name);
}

int album_matches(const MfTrackInfo *t, const char *album,
                         const char *album_artist) {
    return t && !strcmp(album_name(t), album) &&
           !strcmp(album_artist_name(t), album_artist);
}

enum {
    LIST_ALL = 0,
    LIST_ALBUM,
    LIST_ARTIST,
    LIST_ARTIST_ID,   /* filter by artists.id, name holds the decimal id */
};

static int track_index_cmp(const void *pa, const void *pb) {
    return ui_lib_index_cmp(*(const int *)pa, *(const int *)pb);
}

/* Collect matching library indices in display order.  `cap` bounds the
 * destination; callers pass UI_LIB_MAX_TRACKS so sorting sees the whole
 * match set before they decide how many rows to render. */
static int collect_order(int *out, int cap, int mode,
                         const char *name, const char *album_artist,
                         int hires_only) {
    int n = 0;
    int total = ui_lib_count();
    for (int i = 0; i < total && n < cap; i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (!t || t->ignored) continue;
        int match = 1;
        if (mode == LIST_ALBUM)
            match = album_matches(t, name, album_artist);
        else if (mode == LIST_ARTIST)
            match = track_has_artist(t, name);
        else if (mode == LIST_ARTIST_ID)
            match = ui_lib_track_has_artist_id(t, atoi(name));
        if (hires_only && !track_is_hires(t)) match = 0;
        if (match) out[n++] = i;
    }
    if (n > 1) qsort(out, (size_t)n, sizeof(out[0]), track_index_cmp);
    return n;
}

/* End of the album run starting at `i` in a sorted index array. */
static int album_run_end(const int *idx, int n, int i) {
    const MfTrackInfo *t = ui_lib_borrow(idx[i]);
    if (!t) return i + 1;
    const char *album = album_name(t);
    const char *album_artist = album_artist_name(t);
    int j = i + 1;
    while (j < n) {
        const MfTrackInfo *u = ui_lib_borrow(idx[j]);
        if (!u || !album_matches(u, album, album_artist)) break;
        j++;
    }
    return j;
}

static int count_albums_in_order(const int *idx, int n) {
    int albums = 0;
    for (int i = 0; i < n; ) {
        i = album_run_end(idx, n, i);
        albums++;
    }
    return albums;
}

void add_track_item(BrowserUI *b, int idx, const char *sub_override) {
    const MfTrackInfo *t = ui_lib_borrow(idx);
    if (!t) return;
    int duration = (int)(t->duration_ms / 1000);
    char dur[32];
    snprintf(dur, sizeof(dur), "%d:%02d", duration / 60, duration % 60);
    item_add(b, IT_PLAY_INDEX, idx, t->path, NULL, LV_SYMBOL_AUDIO, t->title,
             sub_override ? sub_override : artist_name(t), dur, 0);
}

void set_last_arg2(BrowserUI *b, const char *arg2) {
    if (b->item_count > 0)
        snprintf(b->items[b->item_count - 1].arg2,
                 sizeof(b->items[b->item_count - 1].arg2), "%s",
                 arg2 ? arg2 : "");
}

/* Leaf pages list tracks (or files) and are the only pages where "play all
 * of this scope randomly" is meaningful.  The root/index pages (资料库,
 * 专辑/艺术家列表, m3u 列表, 文件根) stay unchanged. */
static int page_is_leaf(int type) {
    switch (type) {
    case BP_M3U_TRACKS:
    case BP_LIB_TRACKS:
    case BP_LIB_ALBUM:
    case BP_LIB_ARTIST:
    case BP_LIB_HIRES_TRACKS:
    case BP_LIB_HIRES_ALBUM:
    case BP_LIB_HIRES_ARTIST:
    case BP_FILES_DIR:
        return 1;
    default:
        return 0;
    }
}

int browser_page_add_shuffle(BrowserUI *b) {
    if (!b || !page_is_leaf(b->page.type) || b->item_count <= 0) return 0;
    if (b->item_count >= (int)(sizeof(b->items) / sizeof(b->items[0])))
        return 0;

    int tracks = 0;
    for (int i = 0; i < b->item_count; i++) {
        int t = b->items[i].type;
        if (t == IT_PLAY_INDEX || t == IT_PLAY_PATH) tracks++;
    }
    if (tracks <= 0) return 0;

    memmove(&b->items[1], &b->items[0],
            (size_t)b->item_count * sizeof(b->items[0]));
    BrowserItem *it = &b->items[0];
    memset(it, 0, sizeof(*it));
    it->type = IT_SHUFFLE;
    it->index = -1;
    snprintf(it->icon, sizeof(it->icon), "%s", LV_SYMBOL_SHUFFLE);
    snprintf(it->title, sizeof(it->title), "随机播放");
    it->sub[0] = 0;
    snprintf(it->value, sizeof(it->value), "%d 首", tracks);
    b->item_count++;
    return tracks;
}

void build_lib_root(BrowserUI *b) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL, 0);
    int albums = count_albums_in_order(b->sort_buf, n);
    int hires = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL, 1);
    char val[32];
    set_section(b, "浏览");

    snprintf(val, sizeof(val), "%d 首", n);
    item_add(b, IT_DIR, 0, NULL, NULL, LV_SYMBOL_AUDIO, "全部曲目",
             NULL, val, 1);

    snprintf(val, sizeof(val), "%d 张", albums);
    item_add(b, IT_DIR, 1, NULL, NULL, LV_SYMBOL_DIRECTORY, "专辑",
             NULL, val, 1);

    snprintf(val, sizeof(val), "%d 位", ui_lib_artist_count());
    item_add(b, IT_DIR, 2, NULL, NULL, LV_SYMBOL_DIRECTORY, "艺术家",
             NULL, val, 1);

    snprintf(val, sizeof(val), "%d 首", hires);
    item_add(b, IT_DIR, 3, NULL, NULL, LV_SYMBOL_AUDIO, "Hi-Res",
             NULL, val, 1);

    if (n == 0) set_empty(b, "音乐库未扫描");
}

void build_lib_tracks(BrowserUI *b) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL, 0);
    char sub[64];
    snprintf(sub, sizeof(sub), "%d 首", n);
    set_section(b, sub);
    if (n == 0) {
        set_empty(b, "音乐库未扫描");
        return;
    }
    int limit = n < B_MAX_ITEMS ? n : B_MAX_ITEMS;
    for (int i = 0; i < limit; i++) add_track_item(b, b->sort_buf[i], NULL);
    if (limit < n) set_empty(b, "仅显示前 1200 首");
}

void build_lib_albums(BrowserUI *b) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL, 0);
    char sub[64], val[32];
    snprintf(sub, sizeof(sub), "%d 张专辑", count_albums_in_order(b->sort_buf, n));
    set_section(b, sub);
    for (int i = 0; i < n && b->item_count < B_MAX_ITEMS; ) {
        const MfTrackInfo *t = ui_lib_borrow(b->sort_buf[i]);
        if (!t) {
            i++;
            continue;
        }
        const char *album = album_name(t);
        const char *album_artist = album_artist_name(t);
        int end = album_run_end(b->sort_buf, n, i);
        snprintf(val, sizeof(val), "%d 首", end - i);
        item_add(b, IT_ALBUM, b->sort_buf[i], NULL, album, LV_SYMBOL_DIRECTORY,
                 album, album_artist_display(album_artist), val, 1);
        set_last_arg2(b, album_artist);
        i = end;
    }
    if (b->item_count == 0) set_empty(b, "音乐库未扫描");
}

void build_lib_artists(BrowserUI *b) {
    int n = ui_lib_artist_count();
    char sub[64], val[32];
    snprintf(sub, sizeof(sub), "%d 位艺术家", n);
    set_section(b, sub);
    for (int i = 0; i < n; i++) {
        MfArtistInfo a;
        if (!ui_lib_artist_at(i, &a) || !a.name[0]) continue;
        snprintf(val, sizeof(val), "%d 首", a.track_count);
        /* "艺术家" under every artist row is noise; the count and the icon
         * already say what the row is. */
        char idbuf[16];
        snprintf(idbuf, sizeof(idbuf), "%d", ui_lib_artist_id(i));
        item_add(b, IT_ARTIST, 0, NULL, a.name, LV_SYMBOL_DIRECTORY,
                 a.name, NULL, val, 1);
        set_last_arg2(b, idbuf);
    }
    if (b->item_count == 0) set_empty(b, "音乐库未扫描");
}

static int count_hires_artists(void) {
    int count = 0;
    int artists = ui_lib_artist_count();
    for (int i = 0; i < artists; i++) {
        MfArtistInfo a;
        if (!ui_lib_artist_at(i, &a) || !a.name[0]) continue;
        int aid = ui_lib_artist_id(i);
        int total = ui_lib_count();
        for (int j = 0; j < total; j++) {
            const MfTrackInfo *t = ui_lib_borrow(j);
            if (track_is_hires(t) &&
                (aid > 0 ? ui_lib_track_has_artist_id(t, aid)
                         : track_has_artist(t, a.name))) {
                count++;
                break;
            }
        }
    }
    return count;
}

void build_lib_hires_root(BrowserUI *b) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL, 1);
    int albums = count_albums_in_order(b->sort_buf, n);
    int artists = count_hires_artists();
    char val[32];
    set_section(b, "浏览");

    snprintf(val, sizeof(val), "%d 首", n);
    item_add(b, IT_DIR, 0, NULL, NULL, LV_SYMBOL_AUDIO, "全部曲目",
             NULL, val, 1);
    snprintf(val, sizeof(val), "%d 张", albums);
    item_add(b, IT_DIR, 1, NULL, NULL, LV_SYMBOL_DIRECTORY, "专辑",
             NULL, val, 1);
    snprintf(val, sizeof(val), "%d 位", artists);
    item_add(b, IT_DIR, 2, NULL, NULL, LV_SYMBOL_DIRECTORY, "艺术家",
             NULL, val, 1);
    if (n == 0) set_empty(b, "没有 Hi-Res 曲目");
}

void build_lib_hires_tracks(BrowserUI *b) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL, 1);
    char sub[64];
    snprintf(sub, sizeof(sub), "%d 首 Hi-Res", n);
    set_section(b, sub);
    if (n == 0) {
        set_empty(b, "没有 Hi-Res 曲目");
        return;
    }
    int limit = n < B_MAX_ITEMS ? n : B_MAX_ITEMS;
    for (int i = 0; i < limit; i++) add_track_item(b, b->sort_buf[i], NULL);
    if (limit < n) set_empty(b, "仅显示前 1200 首");
}

void build_lib_hires_albums(BrowserUI *b) {
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, LIST_ALL, NULL, NULL, 1);
    char sub[64], val[32];
    snprintf(sub, sizeof(sub), "%d 张 Hi-Res 专辑", count_albums_in_order(b->sort_buf, n));
    set_section(b, sub);
    for (int i = 0; i < n && b->item_count < B_MAX_ITEMS; ) {
        const MfTrackInfo *t = ui_lib_borrow(b->sort_buf[i]);
        if (!t) { i++; continue; }
        const char *album = album_name(t);
        const char *album_artist = album_artist_name(t);
        int end = album_run_end(b->sort_buf, n, i);
        snprintf(val, sizeof(val), "%d 首", end - i);
        item_add(b, IT_ALBUM, b->sort_buf[i], NULL, album, LV_SYMBOL_DIRECTORY,
                 album, album_artist_display(album_artist), val, 1);
        set_last_arg2(b, album_artist);
        i = end;
    }
    if (b->item_count == 0) set_empty(b, "没有 Hi-Res 专辑");
}

void build_lib_hires_artists(BrowserUI *b) {
    int n = ui_lib_artist_count();
    char sub[64], val[32];
    snprintf(sub, sizeof(sub), "%d 位 Hi-Res 艺术家", count_hires_artists());
    set_section(b, sub);
    for (int i = 0; i < n; i++) {
        MfArtistInfo a;
        if (!ui_lib_artist_at(i, &a) || !a.name[0]) continue;
        int total = ui_lib_count(), hits = 0;
        int aid = ui_lib_artist_id(i);
        for (int j = 0; j < total; j++) {
            const MfTrackInfo *t = ui_lib_borrow(j);
            if (track_is_hires(t) &&
                (aid > 0 ? ui_lib_track_has_artist_id(t, aid)
                         : track_has_artist(t, a.name))) hits++;
        }
        if (hits <= 0) continue;
        snprintf(val, sizeof(val), "%d 首", hits);
        char idbuf[16];
        snprintf(idbuf, sizeof(idbuf), "%d", ui_lib_artist_id(i));
        item_add(b, IT_ARTIST, 0, NULL, a.name, LV_SYMBOL_DIRECTORY,
                 a.name, NULL, val, 1);
        set_last_arg2(b, idbuf);
    }
    if (b->item_count == 0) set_empty(b, "没有 Hi-Res 艺术家");
}

void build_lib_filter(BrowserUI *b, int by_album, int hires_only) {
    const char *name = b->page.arg;
    const char *album_artist = b->page.arg2;
    int mode = by_album ? LIST_ALBUM : LIST_ARTIST;
    const char *filter = name;
    if (!by_album && album_artist[0]) {
        /* IT_ARTIST rows carry artists.id in arg2 so same-name/different-MBID
         * entries filter independently; older origins omit it and fall back
         * to display-name matching. */
        long id = strtol(album_artist, NULL, 10);
        if (id > 0) {
            mode = LIST_ARTIST_ID;
            filter = album_artist;
        }
    }
    int n = collect_order(b->sort_buf, UI_LIB_MAX_TRACKS, mode,
                          filter, album_artist, hires_only);
    char sub[64];
    snprintf(sub, sizeof(sub), "%d 首", n);
    set_section(b, sub);
    if (n == 0) {
        set_empty(b, "没有曲目");
        return;
    }
    int limit = n < B_MAX_ITEMS ? n : B_MAX_ITEMS;
    for (int i = 0; i < limit; i++) {
        int idx = b->sort_buf[i];
        const MfTrackInfo *t = ui_lib_borrow(idx);
        /* Artist and album pages both show the credit string; entering
         * "Rihanna" must not hide that the row is "Eminem feat. Rihanna". */
        add_track_item(b, idx, t ? artist_name(t) : NULL);
    }
    if (limit < n) set_empty(b, "仅显示前 1200 首");
}
