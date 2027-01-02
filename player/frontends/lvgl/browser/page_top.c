/* page_top.c - what stands around the rows of a browser page: the buttons in
 * the header, the cover with Play and Shuffle above an album, an artist or a
 * playlist, the choice between the two track views, and the button below the
 * library menu.
 *
 * The cover of a collection is 148 px, larger than the thumbnails of the rows.
 * A thread of its own loads it; until then the thumbnail stands in.
 */
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/ui/ui_art.h"
#include "frontends/lvgl/ui/ui_rows.h"

#include <pthread.h>

#define HEAD_ICON   32
#define HEAD_INSET  (UI_MARGIN - (UI_TOUCH - HEAD_ICON) / 2)
#define HEAD_X(n)   (UI_SCREEN_W - HEAD_INSET - ((n) + 1) * UI_TOUCH)
#define HEAD_Y      ((UI_HEADER_H - UI_TOUCH) / 2)

#define COLL_TOP    8
#define COLL_GAP    20
#define COLL_H      (COLL_TOP + UI_COVER_COMPACT + 16)
#define COLL_X      (UI_MARGIN + UI_COVER_COMPACT + COLL_GAP)
#define COLL_W      (UI_SCREEN_W - UI_MARGIN - COLL_X)

#define VIEWS_TOP   4
#define VIEWS_H     (VIEWS_TOP + UI_TOUCH + UI_GAP)
#define BOTTOM_H    (UI_BUTTON_H + UI_MARGIN)

/* ---- the large cover ------------------------------------------------------ */

static struct {
    pthread_mutex_t mu;
    int running;
    unsigned wanted, loaded;        /* request numbers */
    char cover[512], track[512];
    uint8_t *data;                  /* of request `loaded`; NULL = no cover */
    lv_image_dsc_t dsc;
} g_art = { .mu = PTHREAD_MUTEX_INITIALIZER };

static void *art_thread(void *arg) {
    (void)arg;
    pthread_mutex_lock(&g_art.mu);
    while (g_art.loaded != g_art.wanted) {
        unsigned number = g_art.wanted;
        char cover[512], track[512];
        snprintf(cover, sizeof(cover), "%s", g_art.cover);
        snprintf(track, sizeof(track), "%s", g_art.track);
        pthread_mutex_unlock(&g_art.mu);
        uint8_t *data = NULL;
        lv_image_dsc_t dsc;
        int side = ui_sz(UI_COVER_COMPACT);
        int rc = cover[0] ? ui_art_load(cover, side, &data, &dsc) : -1;
        if (rc != 0 && track[0]) rc = ui_art_load(track, side, &data, &dsc);
        pthread_mutex_lock(&g_art.mu);
        ui_art_free(g_art.data);
        g_art.data = rc == 0 ? data : NULL;
        if (rc == 0) g_art.dsc = dsc;
        g_art.loaded = number;
    }
    g_art.running = 0;
    pthread_mutex_unlock(&g_art.mu);
    return NULL;
}

static void art_drop(PageTop *p) {
    lv_image_set_src(p->art, NULL);
    ui_set_hidden(p->art, 1);
    ui_art_free(p->art_data);
    p->art_data = NULL;
}

static void art_request(PageTop *p, const UiListRow *r) {
    pthread_mutex_lock(&g_art.mu);
    p->art_number = ++g_art.wanted;
    snprintf(g_art.cover, sizeof(g_art.cover), "%s", r->cover);
    snprintf(g_art.track, sizeof(g_art.track), "%s", r->track);
    if (!g_art.running) {
        pthread_t t;
        g_art.running = pthread_create(&t, NULL, art_thread, NULL) == 0;
        if (g_art.running) pthread_detach(t);
    }
    pthread_mutex_unlock(&g_art.mu);
}

void page_top_tick(BrowserUI *b) {
    PageTop *p = &b->top;
    if (!p->art_number) return;
    pthread_mutex_lock(&g_art.mu);
    if (g_art.loaded == p->art_number) {
        p->art_number = 0;
        p->art_data = g_art.data;
        p->art_dsc = g_art.dsc;
        g_art.data = NULL;
    }
    pthread_mutex_unlock(&g_art.mu);
    if (!p->art_data || p->art_number) return;
    lv_image_set_src(p->art, &p->art_dsc);
    ui_set_hidden(p->art, 0);
}

/* ---- what a page has ------------------------------------------------------ */

static int has_collection(const BrowserUI *b) {
    switch (b->page.type) {
    case BP_M3U_TRACKS:
    case BP_LIB_ALBUM:
    case BP_LIB_HIRES_ALBUM:
    case BP_LIB_ARTIST_TRACKS:
    case BP_LIB_HIRES_ARTIST_TRACKS:
        return b->item_count > 0;
    default:
        return browser_page_is_artist(b) && b->item_count > 0;
    }
}

static int has_menu(const BrowserUI *b) {
    return b->page.type == BP_LIB_ROOT || b->page.type == BP_LIB_HIRES;
}

static int has_audio_files(const BrowserUI *b) {
    if (b->page.type != BP_FILES_DIR) return 0;
    for (int i = 0; i < b->item_count; i++)
        if (b->items[i].type == IT_PLAY_PATH) return 1;
    return 0;
}

/* ---- touch ---------------------------------------------------------------- */

static void play_cb(lv_event_t *e) { browser_play_page(lv_event_get_user_data(e), 0); }
static void shuffle_cb(lv_event_t *e) { browser_play_page(lv_event_get_user_data(e), 1); }
static void letters_cb(lv_event_t *e) { letters_open(lv_event_get_user_data(e)); }

static void view_cb(lv_event_t *e) {
    BrowserUI *b = lv_event_get_user_data(e);
    int by_title = (int)(intptr_t)lv_obj_get_user_data(
        lv_event_get_current_target_obj(e));
    if (by_title == b->tracks_by_title || ui_transition_busy()) return;
    b->tracks_by_title = by_title;
    b->page.scroll_y = 0;
    build_page(b);
    if (b->hooks.on_tracks_view) b->hooks.on_tracks_view(b->hooks.ctx, by_title);
}

/* ---- pages ---------------------------------------------------------------- */

static void fill_collection(BrowserUI *b) {
    PageTop *p = &b->top;
    static UiListRow r;
    memset(&r, 0, sizeof(r));
    browser_collection_cover(b, &r);
    cover_thumb_set_track_group(&p->cover, r.group, r.cover, r.track);
    art_request(p, &r);
    /* "2005 - 9 tracks - 38 min" when a file says the year and it fits. */
    char meta[sizeof(b->section_text) + 16];
    const int album = b->page.type == BP_LIB_ALBUM || b->page.type == BP_LIB_HIRES_ALBUM;
    snprintf(meta, sizeof(meta), "%d · %s", b->about.nfo.year, b->section_text);
    const int year = album && b->about.nfo.year && ui_text_width(p->meta, meta) <= ui_sz(COLL_W);
    ui_label_set_if_changed(p->meta, year ? meta : b->section_text);
}

void page_top_built(BrowserUI *b) {
    PageTop *p = &b->top;
    int collection = has_collection(b), menu = has_menu(b);
    int views = browser_page_is_all_tracks(b) && b->item_count > 0;
    int shuffle = views || has_audio_files(b), icons = 0;

    art_drop(p);
    p->art_number = 0;
    ui_set_hidden(p->collection, !collection);
    const int text_h = about_page_built(b);
    lv_obj_set_height(p->collection, COLL_H + text_h);
    if (collection) fill_collection(b);
    else cover_thumb_clear(&p->cover);

    ui_set_hidden(p->views, !views);
    ui_segmented_select(&p->view, b->tracks_by_title ? 1 : 0);
    ui_set_hidden(p->bottom, !menu);
    ui_button_set(p->bottom, NULL, UI_BTN_TONAL, !browser_menu_has_tracks(b));

    ui_set_hidden(p->letters, !b->letters.on);
    if (b->letters.on) lv_obj_set_x(p->letters, HEAD_X(icons++));
    ui_set_hidden(p->shuffle, !shuffle);
    if (shuffle) lv_obj_set_x(p->shuffle, HEAD_X(icons++));
    int title_x = HEAD_INSET + UI_TOUCH;
    int end = icons ? HEAD_X(icons - 1) : UI_SCREEN_W - UI_MARGIN;
    lv_obj_set_width(b->title, end - title_x);
    lv_obj_set_width(b->subtitle, end - title_x);

    int above = views ? VIEWS_H : 0;
    lv_obj_set_y(b->host, UI_HEADER_H + above);
    lv_obj_set_height(b->host, UI_BODY_H - above - (menu ? BOTTOM_H : 0));
    p->height = collection ? COLL_H + text_h : 0;
}

/* A large icon button with the colours of a text button. */
static lv_obj_t *icon_button(lv_obj_t *parent, int x, int w, const char *icon,
                             UiButtonKind kind, lv_event_cb_t cb, void *user) {
    return ui_button(parent, x, COLL_TOP + UI_COVER_COMPACT - UI_TOUCH, w,
                     UI_TOUCH, icon, ui_icon(HEAD_ICON), kind, cb, user);
}

static void collection_create(BrowserUI *b) {
    PageTop *p = &b->top;
    lv_obj_t *c = ui_obj_new(b->host, 0, 0, UI_SCREEN_W, COLL_H);
    lv_obj_set_style_bg_color(c, C_BG, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    p->collection = c;
    cover_thumb_create(&p->cover, c, UI_MARGIN, COLL_TOP, UI_COVER_COMPACT);
    lv_obj_set_style_radius(p->cover.frame, UI_RADIUS_M, 0);
    p->art = lv_image_create(p->cover.frame);
    lv_obj_set_pos(p->art, 0, 0);
    lv_obj_set_size(p->art, UI_COVER_COMPACT, UI_COVER_COMPACT);
    lv_image_set_inner_align(p->art, LV_IMAGE_ALIGN_COVER);
    ui_set_hidden(p->art, 1);
    p->meta = ui_label_new(c, "", b->fonts->text_sm, C_MUTED, COLL_X, COLL_TOP);
    ui_label_dot(p->meta, COLL_W, 0, LV_TEXT_ALIGN_LEFT);
    int w = (COLL_W - UI_GAP) / 2;
    icon_button(c, COLL_X, w, LV_SYMBOL_PLAY, UI_BTN_ACCENT, play_cb, b);
    icon_button(c, COLL_X + w + UI_GAP, w, LV_SYMBOL_SHUFFLE, UI_BTN_TONAL,
                shuffle_cb, b);
    about_create(b, c, COLL_H);
}

/* "Shuffle everything", with its icon, as one label in the middle. */
static lv_obj_t *bottom_create(BrowserUI *b) {
    lv_obj_t *btn = ui_button(b->overlay, UI_MARGIN, UI_CONTENT_H - BOTTOM_H,
                              UI_SCREEN_W - 2 * UI_MARGIN, UI_BUTTON_H,
                              TR(STR_BR_SHUFFLE_EVERYTHING), b->fonts->text_md,
                              UI_BTN_TONAL, shuffle_cb, b);
    lv_obj_t *icon = ui_label_new(btn, LV_SYMBOL_SHUFFLE, ui_icon(HEAD_ICON),
                                  C_ACCENT, 0, 0);
    lv_obj_t *text = lv_obj_get_child(btn, 0);
    lv_obj_align(text, LV_ALIGN_CENTER, ui_sz((HEAD_ICON + 14) / 2), 0);
    lv_obj_update_layout(btn);
    lv_obj_align_to(icon, text, LV_ALIGN_OUT_LEFT_MID, -ui_sz(14), 0);
    return btn;
}

void page_top_create(BrowserUI *b) {
    PageTop *p = &b->top;
    const char *const views[] = { TR(STR_BR_BY_ALBUM), TR(STR_BR_A_TO_Z) };
    p->shuffle = ui_icon_button(b->header, HEAD_X(0), HEAD_Y, UI_TOUCH, UI_TOUCH,
                                LV_SYMBOL_SHUFFLE, HEAD_ICON, C_ACCENT,
                                shuffle_cb, b);
    p->letters = ui_icon_button(b->header, HEAD_X(0), HEAD_Y, UI_TOUCH, UI_TOUCH,
                                UI_ICON_GRID, HEAD_ICON, C_MUTED, letters_cb, b);
    p->views = ui_obj_new(b->overlay, 0, UI_HEADER_H, UI_SCREEN_W, VIEWS_H);
    lv_obj_set_style_bg_color(p->views, C_BG, 0);
    lv_obj_set_style_bg_opa(p->views, LV_OPA_COVER, 0);
    ui_segmented(&p->view, p->views, UI_MARGIN, VIEWS_TOP,
                 UI_SCREEN_W - 2 * UI_MARGIN, UI_TOUCH, views, 2,
                 b->fonts->text_base, view_cb, b);
    p->bottom = bottom_create(b);
    collection_create(b);
    ui_set_hidden(p->collection, 1);
}

void page_top_destroy(BrowserUI *b) {
    cover_thumb_clear(&b->top.cover);
    art_drop(&b->top);
    about_destroy(b);
}
