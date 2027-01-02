/* about.c - what album.nfo and artist.nfo say about an album or an artist:
 * the first lines below the cover (page_top.c), and the page with all of it.
 *
 * The files lie beside the music.  They are read while the page is built, so
 * the rows below the text do not move afterwards.
 */
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/ui/ui_rows.h"
#include "shared/log.h"

#define PREVIEW_TOP    4
#define PREVIEW_BOTTOM 16
#define PREVIEW_ICON   24
#define PREVIEW_W      (UI_SCREEN_W - 2 * UI_MARGIN - PREVIEW_ICON - 14)
#define PREVIEW_BYTES  600      /* more than three lines of any text */
#define PREVIEW_SPACE  4        /* between lines */

#define TEXT_TOP       20
#define TEXT_GAP       16
#define TEXT_SPACE     5

/* ---- the file --------------------------------------------------------------- */

static int is_album(const BrowserUI *b) {
    return b->page.type == BP_LIB_ALBUM || b->page.type == BP_LIB_HIRES_ALBUM;
}

static int is_music_root(const char *dir) {
    return !strcasecmp(dir, music_root()) || !strcasecmp(dir, music_sd_root());
}

static int nfo_in(const char *dir, const char *kind, UiNfo *out) {
    char path[560];
    snprintf(path, sizeof(path), "%s/%s.nfo", dir, kind);
    return ui_nfo_load(path, kind, out) == 0;
}

/* In the album's folder, or above the folder of one of its discs. */
static int load_album(BrowserUI *b, UiNfo *out) {
    const MfTrackInfo *t = ui_lib_borrow(browser_item_track(browser_item(b, 0)));
    if (!t) return 0;
    char dir[512];
    ui_path_dirname(t->path, dir, sizeof(dir));
    for (int up = 0; up < 2 && dir[0] && !is_music_root(dir); up++) {
        if (nfo_in(dir, "album", out)) return 1;
        char *slash = strrchr(dir, '/');
        if (!slash) break;
        *slash = 0;
    }
    return 0;
}

static int look_artist(const char *dir, const char *artist, void *out) {
    (void)artist;
    return nfo_in(dir, "artist", out);
}

static void load(BrowserUI *b) {
    ui_nfo_free(&b->about.nfo);
    if (b->item_count <= 0) return;
    if (is_album(b)) load_album(b, &b->about.nfo);
    else if (browser_page_is_artist(b))
        browser_artist_dirs(b->page.arg, look_artist, &b->about.nfo);
}

/* ---- the first lines -------------------------------------------------------- */

static void open_cb(lv_event_t *e) { about_open(lv_event_get_user_data(e)); }

void about_create(BrowserUI *b, lv_obj_t *parent, int y) {
    About *a = &b->about;
    a->preview = ui_obj_new(parent, 0, y, UI_SCREEN_W, UI_ROW_M);
    lv_obj_add_flag(a->preview, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(a->preview);
    ui_style_pressed(a->preview, C_HOVER);
    lv_obj_add_event_cb(a->preview, open_cb, LV_EVENT_CLICKED, b);
    a->first = ui_label_new(a->preview, "", b->fonts->text_sm, C_MUTED,
                            UI_MARGIN, PREVIEW_TOP);
    lv_obj_set_style_text_line_space(a->first, PREVIEW_SPACE, 0);
    a->arrow = ui_label_new(a->preview, LV_SYMBOL_RIGHT, ui_icon(PREVIEW_ICON),
                            C_CHEVRON, UI_SCREEN_W - UI_MARGIN - PREVIEW_ICON, 0);
    a->line = ui_line(a->preview, UI_MARGIN, 0, UI_SCREEN_W - 2 * UI_MARGIN);
    ui_set_hidden(a->preview, 1);
}

int about_page_built(BrowserUI *b) {
    About *a = &b->about;
    load(b);
    ui_set_hidden(a->preview, !a->nfo.text);
    if (!a->nfo.text) return 0;

    char text[PREVIEW_BYTES + 1];
    snprintf(text, sizeof(text), "%s", a->nfo.text);
    size_t n = strlen(text);
    if (a->nfo.text[n])         /* cut: end at a whole character */
        while (n > 0 && ((unsigned char)a->nfo.text[n] & 0xC0) == 0x80) n--;
    text[n] = 0;
    for (char *p = text; *p; p++) if (*p == '\n') *p = ' ';

    const lv_font_t *font = b->fonts->text_sm;
    const int line = ui_un((int)lv_font_get_line_height(font));
    const int most = is_album(b) ? 2 : 3;
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, ui_sz(PREVIEW_SPACE),
                     ui_sz(PREVIEW_W), LV_TEXT_FLAG_NONE);
    int lines = (ui_un((int)size.y) + PREVIEW_SPACE) / (line + PREVIEW_SPACE);
    if (lines > most) lines = most;
    if (lines < 1) lines = 1;
    const int text_h = lines * (line + PREVIEW_SPACE) - PREVIEW_SPACE;
    const int h = PREVIEW_TOP + text_h + PREVIEW_BOTTOM;
    lv_label_set_text(a->first, text);
    ui_label_dot(a->first, PREVIEW_W, text_h, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_height(a->preview, h);
    lv_obj_set_y(a->arrow, PREVIEW_TOP + (text_h - PREVIEW_ICON) / 2);
    lv_obj_set_y(a->line, h - 1);
    return h;
}

/* ---- the page ----------------------------------------------------------------- */

static void close_cb(lv_event_t *e) { about_close(lv_event_get_user_data(e)); }

static void artist_cb(lv_event_t *e) {
    browser_open_album_artist(lv_event_get_user_data(e));
}

static void date_text(const UiNfo *n, char *out, size_t cap) {
    const int year_first = i18n_lang() == I18N_LANG_ZH_CN;
    const char *month = n->month ? TR(STR_MON_01 + n->month - 1) : "";
    char year[24];
    snprintf(year, sizeof(year), TR(STR_BR_ABOUT_YEAR_FMT), n->year);
    if (!n->month) snprintf(out, cap, "%s", year);
    else if (!n->day)
        snprintf(out, cap, year_first ? "%s%s" : "%s %s", year_first ? year : month,
                 year_first ? month : year);
    else
        snprintf(out, cap, TR(STR_BR_ABOUT_DATE_FMT), year_first ? n->year : n->day,
                 month, year_first ? n->day : n->year);
}

/* Returns the height of the row. */
static int fact(BrowserUI *b, lv_obj_t *host, int y, const char *name, const char *value) {
    UiRow r = ui_fact_row(host, y, b->fonts, name, value, NULL, NULL);
    ui_fact_row_wrap(&r);
    return r.h;
}

static int facts(BrowserUI *b, lv_obj_t *host) {
    const UiNfo *n = &b->about.nfo;
    int y = 0;
    if (is_album(b)) {
        if (b->page.arg2[0] && strcmp(b->page.arg2, UI_LIB_UNKNOWN_ARTIST))
            y += ui_fact_row(host, y, b->fonts, TR(STR_BR_ABOUT_ARTIST),
                             b->page.arg2, artist_cb, b).h;
        if (n->year) {
            char date[48];
            date_text(n, date, sizeof(date));
            y += fact(b, host, y, TR(STR_BR_ABOUT_RELEASED), date);
        }
    }
    if (n->genre[0])
        y += fact(b, host, y, TR(STR_BR_ABOUT_GENRE), n->genre);
    if (is_album(b) && n->label[0])
        y += fact(b, host, y, TR(STR_BR_ABOUT_LABEL), n->label);
    return y;
}

/* One label for each paragraph: LVGL skips those off the screen. */
static void paragraphs(BrowserUI *b, lv_obj_t *host, int y) {
    char *text = strdup(b->about.nfo.text), *rest = text, *part;
    if (!text) return;
    while ((part = strsep(&rest, "\n")) != NULL) {
        lv_obj_t *l = ui_label_new(host, part, b->fonts->text_base, C_TEXT, UI_MARGIN, y);
        lv_obj_set_width(l, UI_SCREEN_W - 2 * UI_MARGIN);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_line_space(l, TEXT_SPACE, 0);
        lv_obj_update_layout(l);
        y += ui_un((int)lv_obj_get_height(l)) + TEXT_GAP;
    }
    free(text);
    ui_obj_new(host, 0, y, 1, UI_MARGIN - TEXT_GAP);    /* room at the end */
}

void about_open(BrowserUI *b) {
    About *a = &b->about;
    if (a->open || !a->nfo.text || ui_transition_busy()) return;
    browser_gpu_stop(b);
    UiShellParams p = { .title = "", .fonts = b->fonts, .back_cb = close_cb, .user = b };
    ui_shell_create(&a->page, b->overlay, &p);
    char name[128];
    ui_header_set(a->page.title, a->page.subtitle,
                  TR(is_album(b) ? STR_BR_ABOUT_ALBUM : STR_BR_ABOUT_ARTIST_TITLE),
                  i18n_localize(b->page.arg, name, sizeof(name)));
    int y = facts(b, a->page.host);
    paragraphs(b, a->page.host, y + (y ? TEXT_TOP : PREVIEW_TOP));
    a->open = 1;
    ui_set_hidden(a->page.overlay, 0);
    ui_transition_slide_in(a->page.overlay);
    LOG_I("browser", "about open page=%d bytes=%d\n", b->page.type, (int)strlen(a->nfo.text));
}

void about_close(BrowserUI *b) {
    About *a = &b->about;
    if (!a->open) return;
    /* Not any other one: on the way to the artist this runs inside it. */
    ui_transition_finish_of(a->page.overlay);
    a->open = 0;
    lv_obj_delete_async(a->page.overlay);
    ui_set_hidden(a->page.overlay, 1);
}

void about_destroy(BrowserUI *b) { ui_nfo_free(&b->about.nfo); }

/* ---- test pages ---------------------------------------------------------------- */

/* The album of the first track that has a text, or its artist. */
void browser_ui_debug_about(BrowserUI *b, const char *what) {
    const int album = !strncmp(what, "album", 5);
    browser_ui_open(b, "library", "root");
    for (int i = 0; i < ui_lib_count(); i++) {
        const MfTrackInfo *t = ui_lib_borrow(i);
        if (!t) continue;
        b->page = (BrowserPage){ .type = album ? BP_LIB_ALBUM : BP_LIB_ARTIST, .album_artists = 1 };
        snprintf(b->page.arg, sizeof(b->page.arg), "%s", album ? album_name(t) : album_artist_name(t));
        if (album) snprintf(b->page.arg2, sizeof(b->page.arg2), "%s", album_artist_name(t));
        build_page(b);
        if (b->about.nfo.text) break;
    }
    ui_transition_finish();
    if (strstr(what, "-text")) about_open(b);
    ui_transition_finish();
}
