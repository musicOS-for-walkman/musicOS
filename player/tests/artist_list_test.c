/* artist_list_test.c - the Artists and Album Artists lists and their pages.
 * Runs the real list builders on a small made-up library. */

#include "frontends/lvgl/browser/internal.h"
#include "musicos_frontend/mf_commands.h"
#include "daemon/core/session_path.h"
#include "frontends/lvgl/ui/ui_sortname.h"
#include "shared/fsutil.h"

#define LIB_MAX 4000
static MfTrackInfo g_lib[LIB_MAX];
static int g_count;
static BrowserUI g_b;
static int g_failed;

/* ---- what the builders need from the rest of the program ------------- */
struct MfClient { int unused; };
int64_t mf_lib_track_count(const MfClient *mf) { (void)mf; return g_count; }
int mf_lib_page_count(const MfClient *mf) { (void)mf; return g_count; }
/* Every reload sees a new library. */
uint32_t mf_lib_generation(const MfClient *mf) {
    static uint32_t generation;
    (void)mf;
    return ++generation;
}
MfCommitPoint mf_commit_point(const MfClient *mf) {
    (void)mf;
    return (MfCommitPoint){ 0 };
}
const MfTrackInfo *mf_lib_row_at(const MfClient *mf, int i) {
    (void)mf;
    return i >= 0 && i < g_count ? &g_lib[i] : NULL;
}

/* ---- library ---------------------------------------------------------- */
static MfTrackInfo *add(const char *album_artist, const char *album,
                        const char *artist, const char *a0, const char *a1) {
    static const char *names[LIB_MAX][2];
    static char paths[LIB_MAX][32];
    char *path = paths[g_count];
    const char **n = names[g_count];
    MfTrackInfo *t = &g_lib[g_count++];
    snprintf(path, sizeof(paths[0]), "/m/%02d.flac", g_count);
    *t = (MfTrackInfo){ .uid = "", .path = path, .cover = "",
                        .title = "", .artist = artist, .album = album,
                        .album_artist = album_artist, .codec = "",
                        .format = "", .artists = n };
    if (a0) n[t->artist_count++] = a0;
    if (a1) n[t->artist_count++] = a1;
    return t;
}

/* Page contents as "title=value|title=value|", with the second line of rows
 * that have no value. */
static void expect(const char *what, void (*build)(BrowserUI *),
                   int album_artists, const char *page, const char *want) {
    char got[1024] = "";
    browser_items_clear(&g_b);
    g_b.empty_text[0] = 0;
    g_b.page.album_artists = album_artists;
    snprintf(g_b.page.arg, sizeof(g_b.page.arg), "%s", page ? page : "");
    build(&g_b);
    for (int i = 0; i < g_b.item_count; i++) {
        size_t n = strlen(got);
        const BrowserItem *it = browser_item(&g_b, i);
        snprintf(got + n, sizeof(got) - n, "%s=%s|", it->title,
                 it->value[0] ? it->value : it->sub);
    }
    if (!strcmp(got, want)) return;
    printf("FAIL %s\n  want %s\n  got  %s\n", what, want, got);
    g_failed = 1;
}

static void artists(BrowserUI *b) { build_lib_artists(b, 0); }
static void hires_artists(BrowserUI *b) { build_lib_artists(b, 1); }
static void artist_page(BrowserUI *b) { build_lib_artist_albums(b, 0); }
static void hires_artist_page(BrowserUI *b) { build_lib_artist_albums(b, 1); }

static BrowserPage page(int type, const char *arg, const char *arg2,
                        const char *credit, int album_artists, int scroll) {
    BrowserPage p = { .type = type, .scroll_y = scroll,
                      .album_artists = album_artists };
    snprintf(p.arg, sizeof(p.arg), "%s", arg);
    snprintf(p.arg2, sizeof(p.arg2), "%s", arg2);
    snprintf(p.credit, sizeof(p.credit), "%s", credit);
    return p;
}

/* Tracks on an album page, limited to `credit` unless it is empty. */
static void expect_album(const char *what, const char *album,
                         const char *album_artist, const char *credit,
                         int hires, int want) {
    g_b.page = page(hires ? BP_LIB_HIRES_ALBUM : BP_LIB_ALBUM, album,
                    album_artist, credit, 0, 0);
    g_b.item_count = 0;
    build_lib_filter(&g_b, 1, hires);
    if (g_b.item_count == want) return;
    printf("FAIL %s: want %d tracks, got %d\n", what, want, g_b.item_count);
    g_failed = 1;
}

static int same_page(const BrowserPage *a, const BrowserPage *b) {
    return a->type == b->type && a->scroll_y == b->scroll_y &&
           a->album_artists == b->album_artists && !strcmp(a->arg, b->arg) &&
           !strcmp(a->arg2, b->arg2) && !strcmp(a->credit, b->credit);
}

/* Start a queue on page `p` below an artist, save the origin the way the
 * daemon does, and reopen it. */
static void expect_reopen(const char *what, BrowserPage artist, BrowserPage p) {
    UiQueueOrigin o = { .scroll_y = p.scroll_y,
                        .parent_scroll_y = artist.scroll_y };
    int hires = artist.type == BP_LIB_HIRES_ARTIST;
    char line[1100], *key, *value;
    g_b.stack[0] = artist;
    g_b.depth = 1;
    g_b.page = p;
    browser_origin_pack_artist(&g_b, &o);

    session_queue_path_write(line, sizeof(line), o.arg);
    if (strpbrk(line, "\r\n")) {
        printf("FAIL %s: the origin does not fit on one line\n", what);
        g_failed = 1;
    }
    char kv[1200];
    snprintf(kv, sizeof(kv), "oarg=%s\n", line);
    if (fsutil_split_kv(kv, &key, &value) == 0)
        session_queue_path_read(o.arg, sizeof(o.arg), value);

    memset(g_b.stack, 0xff, sizeof(g_b.stack));
    g_b.depth = 0;
    browser_origin_open_artist(&g_b, &o);
    const BrowserPage *list = &g_b.stack[g_b.depth - 2];
    if (g_b.depth == 3 + hires && same_page(&g_b.page, &p) &&
        same_page(&g_b.stack[g_b.depth - 1], &artist) &&
        list->type == (hires ? BP_LIB_HIRES_ARTISTS : BP_LIB_ARTISTS) &&
        list->album_artists == p.album_artists)
        return;
    printf("FAIL %s: reopened page %d \"%s\" (%s) at depth %d\n", what,
           g_b.page.type, g_b.page.arg, g_b.page.credit, g_b.depth);
    g_failed = 1;
}

/* ---- headings and letters --------------------------------------------- */

static int section_of_name(const char *name) {
    char c = strstr(name, "@i18n:") ? '#' : ui_name_section(name);
    return c == '#' ? 0 : c - 'A' + 1;
}

/* The name that decides under which letter item `i` of the page is. */
static const char *list_name(int i, int by_album) {
    const BrowserItem *it = browser_item(&g_b, i);
    if (it->type != IT_PLAY_INDEX) return it->arg;
    return by_album ? album_name(ui_lib_borrow(it->index)) : it->title;
}

/* Every letter must lead to the first row of its names, every row must be
 * below the one before it, and every item must have exactly one row. */
static void expect_letters(const char *what, int type, int by_title) {
    int first[B_LETTERS], items = 0, bad = 0;
    for (int i = 0; i < B_LETTERS; i++) first[i] = -1;
    browser_items_clear(&g_b);
    g_b.tracks_by_title = by_title;
    g_b.page = page(type, "", "", "", 0, 0);
    if (type == BP_LIB_TRACKS) build_lib_tracks(&g_b);
    else if (type == BP_LIB_ALBUMS) build_lib_albums(&g_b);
    else build_lib_artists(&g_b, 0);
    browser_rows_build(&g_b);
    int by_album = type == BP_LIB_TRACKS && !by_title;
    UiRowMap m = browser_row_map(&g_b);
    for (int row = 0; row < m.count; row++) {
        int item = browser_row_item(&g_b, row);
        bad += m.y[row] + browser_row_height(&g_b, row) > m.y[row + 1];
        if (item < 0) continue;
        bad += item != items++;
        int s = section_of_name(list_name(item, by_album));
        if (first[s] < 0) first[s] = row - 1;     /* its heading */
    }
    bad += items != g_b.item_count;
    int letters = 0;
    for (int i = 0; i < B_LETTERS; i++) {
        bad += g_b.letters.first[i] != first[i];
        letters += first[i] >= 0;
        if (first[i] < 0) continue;
        /* Jumping there puts that heading at the top of the view. */
        int head = ui_rowmap_head(&m, ui_rowmap_y(&m, first[i]));
        bad += head != first[i];
        if (by_album) bad += browser_row_album(&g_b, head, NULL) < 0;
        else bad += browser_row_letter(&g_b, head) != i;
    }
    if (!bad && letters > 20 && g_b.letters.on) return;
    printf("FAIL letters, %s: %d problems, %d letters, %d items\n", what, bad,
           letters, items);
    g_failed = 1;
}

static void letters_test(void) {
    static const char *const start[] = {
        "The ", "", "É", "ö", "7 ", "¡", "\xe5\x91\xa8", "a", "An ", "(" };
    static char text[LIB_MAX][3][24];
    srand(3);
    g_count = 0;
    while (g_count < LIB_MAX) {
        int n = g_count, same = n && rand() % 8;
        for (int k = 0; k < 3; k++) {
            if (k && same) strcpy(text[n][k], text[n - 1][k]);
            else snprintf(text[n][k], sizeof(text[n][k]), "%s%c%c%d",
                          start[rand() % 3 ? 1 : rand() % 10],
                          'A' + rand() % 26, 'a' + rand() % 26, rand() % 50);
        }
        add(text[n][1], rand() % 40 ? text[n][2] : "", text[n][1], text[n][1],
            NULL)->title = text[n][0];
    }
    expect_letters("tracks by title", BP_LIB_TRACKS, 1);
    expect_letters("tracks by album", BP_LIB_TRACKS, 0);
    expect_letters("albums", BP_LIB_ALBUMS, 0);
    expect_letters("artists", BP_LIB_ARTISTS, 0);
    browser_rows_free(&g_b);
}

int main(void) {
    static struct MfClient mf;
    ui_lib_bind(&mf);
    i18n_set_lang_name("en_US");

    expect("empty library, artists", artists, 0, NULL, "");
    expect("empty library, album artists", artists, 1, NULL, "");

    add("Rihanna", "Loud", "Rihanna", "Rihanna", NULL);
    add("Eminem", "Recovery", "Eminem feat. Rihanna", "Eminem", "Rihanna")
        ->bit_depth = 24;
    add("Eminem", "Recovery", "Eminem", "Eminem", NULL)->cover = "/m/cover.jpg";
    add("Various Artists", "Hits", "Rihanna", "Rihanna", NULL);
    add("Various Artists", "Hits", "Drake", "Drake", "Drake");
    add("", "", "", NULL, NULL);
    /* Names that differ only in case are different artists, and their albums
     * must not split either one into two rows. */
    add("ABBA", "A", "ABBA", NULL, NULL);
    add("Abba", "B", "Abba", NULL, NULL);
    add("ABBA", "C", "ABBA", NULL, NULL);
    add("Hidden", "Hidden", "Hidden", "Hidden", NULL)->ignored = true;

    expect("album artists", artists, 1, NULL,
           "ABBA=2 albums · 2 tracks|Abba=1 album · 1 track|"
           "Eminem=1 album · 2 tracks|Rihanna=1 album · 1 track|"
           "Various Artists=1 album · 2 tracks|"
           "Unknown Artist=1 album · 1 track|");
    expect("artists", artists, 0, NULL,
           "ABBA=2 albums · 2 tracks|Abba=1 album · 1 track|"
           "Drake=1 album · 1 track|Eminem=1 album · 2 tracks|"
           "Rihanna=3 albums · 3 tracks|Unknown Artist=1 album · 1 track|");
    if (g_b.items[3].index != 2 || strcmp(g_b.section_text, "6 artists")) {
        printf("FAIL cover row %d, heading %s\n", g_b.items[3].index,
               g_b.section_text);
        g_failed = 1;
    }
    expect("Hi-Res album artists", hires_artists, 1, NULL,
           "Eminem=1 album · 1 track|");
    expect("Hi-Res artists", hires_artists, 0, NULL,
           "Eminem=1 album · 1 track|Rihanna=1 album · 1 track|");
    expect("library menu", build_lib_root, 0, NULL,
           "Albums=7|Artists=6|Album Artists=6|Tracks=9|Hi-Res=1|");
    expect("Hi-Res menu", build_lib_hires_root, 0, NULL,
           "Albums=1|Artists=2|Album Artists=1|Tracks=1|");

    expect("own albums only", artist_page, 1, "Rihanna",
           "All Tracks=1|Loud=1 track|");
    expect("albums with a guest track", artist_page, 0, "Rihanna",
           "All Tracks=3|Recovery=Eminem · 1 track|Loud=1 track|"
           "Hits=Various Artists · 1 track|");
    expect("Hi-Res guest track", hires_artist_page, 0, "Rihanna",
           "All Tracks=1|Recovery=Eminem · 1 track|");
    expect("whole album of an album artist", artist_page, 1, "Eminem",
           "All Tracks=2|Recovery=2 tracks|");
    expect("untagged files", artist_page, 0, UI_LIB_UNKNOWN_ARTIST,
           "All Tracks=1|Unknown Album=1 track|");
    /* Only an album artist, but opened under Artists (song info). */
    expect("compilation from song info", artist_page, 0, "Various Artists",
           "All Tracks=2|Hits=2 tracks|");
    if (!g_b.page.album_artists) {
        puts("FAIL compilation page still limits its albums");
        g_failed = 1;
    }

    /* What an album opens matches the count on its row. */
    expect_album("guest album", "Recovery", "Eminem", "Rihanna", 0, 1);
    expect_album("whole album", "Recovery", "Eminem", "", 0, 2);
    expect_album("Hi-Res guest album", "Recovery", "Eminem", "Rihanna", 1, 1);
    expect_album("compilation, one artist", "Hits", "Various Artists", "Drake",
                 0, 1);

    for (int hires = 0; hires < 2; hires++) {
        int at = hires ? BP_LIB_HIRES_ARTIST : BP_LIB_ARTIST;
        int album = hires ? BP_LIB_HIRES_ALBUM : BP_LIB_ALBUM;
        int tracks = hires ? BP_LIB_HIRES_ARTIST_TRACKS : BP_LIB_ARTIST_TRACKS;
        expect_reopen("guest album", page(at, "Rihanna", "", "", 0, 40),
                      page(album, "Recovery", "Eminem", "Rihanna", 0, 90));
        expect_reopen("album artist's album", page(at, "Eminem", "", "", 1, 40),
                      page(album, " \"Hits\" ", "Eminem", "", 1, 90));
        expect_reopen("artist's tracks", page(at, "Rihanna", "", "", 0, 40),
                      page(tracks, "Rihanna", "", "", 0, 90));
        expect_reopen("album artist's tracks", page(at, "Eminem", "", "", 1, 40),
                      page(tracks, "Eminem", "", "", 1, 90));
    }

    /* Every list sorts by name: without "The" and without accents. */
    g_count = 0;
    add("The Beatles", "Help!", "The Beatles", "The Beatles", NULL)->title = "Yes";
    add("Beck", "Odelay", "Beck", "Beck", "Édith Piaf")->title = "The Bird";
    add("Édith Piaf", "An Album", "Édith Piaf", "Édith Piaf", NULL)->title = "Été";
    add("Eels", "The Eels", "Eels", "Eels", NULL)->title = "Cat";
    add("ABBA", "Zed", "ABBA", "ABBA", NULL)->title = "Fox";
    expect("artists by name", artists, 0, NULL,
           "ABBA=1 album · 1 track|The Beatles=1 album · 1 track|"
           "Beck=1 album · 1 track|Édith Piaf=2 albums · 2 tracks|"
           "Eels=1 album · 1 track|");
    expect("album artists by name", artists, 1, NULL,
           "ABBA=1 album · 1 track|The Beatles=1 album · 1 track|"
           "Beck=1 album · 1 track|Édith Piaf=1 album · 1 track|"
           "Eels=1 album · 1 track|");
    expect("albums by name", build_lib_albums, 0, NULL,
           "An Album=Édith Piaf · 1 track|The Eels=Eels · 1 track|"
           "Help!=The Beatles · 1 track|Odelay=Beck · 1 track|"
           "Zed=ABBA · 1 track|");
    expect("tracks by album", build_lib_tracks, 0, NULL,
           "Été=0:00|Cat=0:00|Yes=0:00|The Bird=0:00|Fox=0:00|");
    g_b.tracks_by_title = 1;
    expect("tracks by title", build_lib_tracks, 0, NULL,
           "The Bird=0:00|Cat=0:00|Été=0:00|Fox=0:00|Yes=0:00|");

    if (strcmp(browser_tracks_text(1), "1 track") ||
        strcmp(browser_tracks_text(999), "999 tracks") ||
        strcmp(browser_tracks_text(24018), "24,018 tracks") ||
        strcmp(browser_tracks_text(1234567), "1,234,567 tracks")) {
        puts("FAIL numbers");
        g_failed = 1;
    }

    letters_test();
    puts(g_failed ? "artist-list-test: FAILED" : "artist-list-test: OK");
    return g_failed;
}
