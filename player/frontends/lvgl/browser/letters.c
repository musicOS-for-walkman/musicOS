/* letters.c - the letter shown while a library list scrolls, and the A-Z grid
 * a tap on it opens.
 *
 * Only the track, album and artist indexes have letters: those are sorted by
 * the name on the row (ui_sortname.h), so each section is one run of rows.
 *
 * The bubble floats inside the scrolling host, so a drag that starts on it
 * still scrolls the list.  It is registered with overlay_tex, which draws it
 * over the GPU row scene.  The grid is plain LVGL: browser_gpu_sync() keeps
 * the row scene off while `open` is set.
 */
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/ui/overlay_tex.h"
#include "frontends/lvgl/ui/ui_sortname.h"
#include "shared/log.h"

#define BUBBLE   124
#define HOLD_MS  1000
#define FADE_MS  200
#define COLS     4
#define ROWS     7      /* 27 letters and the close button */
#define GAP      8
#define MARGIN   16

static int page_has_letters(const BrowserUI *b) {
    switch (b->page.type) {
    case BP_LIB_TRACKS:
    case BP_LIB_ALBUMS:
    case BP_LIB_ARTISTS:
    case BP_LIB_HIRES_TRACKS:
    case BP_LIB_HIRES_ALBUMS:
    case BP_LIB_HIRES_ARTISTS:
        return 1;
    default:
        return 0;
    }
}

/* Section of a row: 0 = '#', 1-26 = A-Z, -1 = not a library entry. */
static int row_section(const BrowserUI *b, int row) {
    const char *name = NULL;
    if (b->lazy_rows) {
        const MfTrackInfo *t = ui_lib_borrow(browser_lazy_track(b, row));
        if (t) name = ui_lib_title(t);
    } else if (b->items[row].type == IT_ALBUM ||
               b->items[row].type == IT_ARTIST) {
        name = b->items[row].arg;
    }
    if (!name) return -1;
    char c = ui_name_section(name);
    return c == '#' ? 0 : c - 'A' + 1;
}

static void set_letter(lv_obj_t *label, int section) {
    char text[2] = { section ? (char)('A' + section - 1) : '#', 0 };
    ui_label_set_if_changed(label, text);
}

static void fade_exec(void *obj, int32_t v) {
    lv_obj_set_style_opa(obj, (lv_opa_t)v, 0);
}

static void fade_done(lv_anim_t *a) { ui_set_hidden(a->var, 1); }

static void bubble_hide(BrowserUI *b) {
    lv_anim_delete(b->letters.bubble, fade_exec);
    lv_timer_pause(b->letters.timer);
    ui_set_hidden(b->letters.bubble, 1);
}

static void bubble_show(BrowserUI *b, int section) {
    LetterIndex *x = &b->letters;
    x->current = section;
    set_letter(x->bubble_label, section);
    lv_anim_delete(x->bubble, fade_exec);
    fade_exec(x->bubble, LV_OPA_COVER);
    ui_set_hidden(x->bubble, 0);
    lv_timer_reset(x->timer);
    lv_timer_resume(x->timer);
}

static void hold_cb(lv_timer_t *t) {
    BrowserUI *b = lv_timer_get_user_data(t);
    if (lv_obj_has_state(b->letters.bubble, LV_STATE_PRESSED)) return;
    lv_timer_pause(t);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, b->letters.bubble);
    lv_anim_set_exec_cb(&a, fade_exec);
    lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_duration(&a, FADE_MS);
    lv_anim_set_completed_cb(&a, fade_done);
    lv_anim_start(&a);
}

/* Restoring a page's offset scrolls too; only a finger, or the glide that
 * follows it, brings the letter up.  LVGL runs the glide from an animation, so
 * lv_indev_active() is NULL then, but the device keeps its scroll object. */
static int finger_scrolls(const BrowserUI *b) {
    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
        if (lv_indev_get_scroll_obj(i) == b->host) return 1;
    return 0;
}

void letters_scrolled(BrowserUI *b) {
    if (!page_has_letters(b) || b->letters.open || b->item_count <= 0) return;
    if (!finger_scrolls(b)) return;
    int y = ui_un((int)lv_obj_get_scroll_y(b->host)) - B_LIST_TOP;
    int row = y > 0 ? (y + B_ROW_H / 2) / B_ROW_H : 0;
    if (row >= b->item_count) row = b->item_count - 1;
    int section = row_section(b, row);
    if (section < 0 && row + 1 < b->item_count)   /* the Shuffle row */
        section = row_section(b, row + 1);
    if (section >= 0) bubble_show(b, section);
}

void letters_close(BrowserUI *b) {
    if (!b->letters.bubble) return;
    bubble_hide(b);
    b->letters.open = 0;
    ui_set_hidden(b->letters.grid, 1);
}

static void open_cb(lv_event_t *e) {
    BrowserUI *b = lv_event_get_user_data(e);
    LetterIndex *x = &b->letters;
    if (x->open || !page_has_letters(b)) return;
    for (int i = 0; i < B_LETTERS; i++) x->first[i] = -1;
    for (int row = 0; row < b->item_count; row++) {
        int s = row_section(b, row);
        if (s >= 0 && x->first[s] < 0) x->first[s] = row;
    }
    for (int i = 0; i < B_LETTERS; i++) {
        int on = x->first[i] >= 0;
        lv_obj_set_style_bg_opa(x->cells[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(x->cells[i], !on ? C_DIM :
                                    i == x->current ? C_ACCENT : C_STRONG, 0);
        lv_obj_set_style_opa(x->cells[i], on ? LV_OPA_COVER : LV_OPA_40, 0);
        if (on) lv_obj_add_flag(x->cells[i], LV_OBJ_FLAG_CLICKABLE);
        else lv_obj_remove_flag(x->cells[i], LV_OBJ_FLAG_CLICKABLE);
    }
    bubble_hide(b);
    x->open = 1;
    ui_set_hidden(x->grid, 0);
    lv_obj_move_foreground(x->grid);
    browser_gpu_stop(b);
    LOG_I("browser", "letters open page=%d\n", b->page.type);
}

static void cell_cb(lv_event_t *e) {
    BrowserUI *b = lv_event_get_user_data(e);
    int s = (int)(intptr_t)lv_obj_get_user_data(
        lv_event_get_current_target_obj(e));
    int row = s >= 0 && s < B_LETTERS ? b->letters.first[s] : -1;
    letters_close(b);
    if (row < 0 || row >= b->item_count) return;
    lv_obj_scroll_to_y(b->host, ui_sz(B_LIST_TOP + row * B_ROW_H), LV_ANIM_OFF);
    refresh_list(b);
    bubble_show(b, s);
    LOG_I("browser", "letters jump section=%d row=%d\n", s, row);
}

static lv_obj_t *cell_new(BrowserUI *b, int pos, int section, const char *text,
                          const lv_font_t *font, int nudge) {
    int w = (UI_SCREEN_W - 2 * MARGIN - (COLS - 1) * GAP) / COLS;
    int h = (UI_BODY_H - 2 * MARGIN - (ROWS - 1) * GAP) / ROWS;
    lv_obj_t *c = ui_obj_new(b->letters.grid, MARGIN + pos % COLS * (w + GAP),
                             MARGIN + pos / COLS * (h + GAP), w, h);
    lv_obj_set_style_bg_color(c, C_ELEV, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 6, 0);
    lv_obj_set_style_text_color(c, C_STRONG, 0);
    lv_obj_set_user_data(c, (void *)(intptr_t)section);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c, cell_cb, LV_EVENT_CLICKED, b);
    ui_mark_interactive(c);
    ui_style_pressed(c, C_HOVER);
    /* A bare label inherits the cell's text colour. */
    lv_obj_t *l = lv_label_create(c);
    lv_obj_set_style_text_font(l, font, 0);
    lv_label_set_text(l, text);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, nudge);
    return c;
}

void letters_create(BrowserUI *b) {
    LetterIndex *x = &b->letters;
    x->bubble = ui_obj_new(b->host, (UI_SCREEN_W - BUBBLE) / 2,
                           (UI_BODY_H - BUBBLE) / 2, BUBBLE, BUBBLE);
    lv_obj_add_flag(x->bubble, LV_OBJ_FLAG_FLOATING);
    lv_obj_add_flag(x->bubble, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(x->bubble, C_ELEV, 0);
    lv_obj_set_style_bg_opa(x->bubble, LV_OPA_90, 0);
    lv_obj_set_style_border_width(x->bubble, 1, 0);
    lv_obj_set_style_border_color(x->bubble, C_LINE, 0);
    lv_obj_set_style_radius(x->bubble, 14, 0);
    ui_mark_interactive(x->bubble);
    ui_style_pressed(x->bubble, C_HOVER);
    lv_obj_add_event_cb(x->bubble, open_cb, LV_EVENT_CLICKED, b);
    x->bubble_label = ui_label_new(x->bubble, "", b->fonts->letter, C_STRONG,
                                   0, 0);
    lv_obj_align(x->bubble_label, LV_ALIGN_CENTER, 0, 0);
    ui_set_hidden(x->bubble, 1);
    overlay_tex_register(x->bubble);
    x->timer = lv_timer_create(hold_cb, HOLD_MS, b);
    lv_timer_pause(x->timer);

    x->grid = ui_obj_new(b->overlay, 0, UI_HEADER_H, UI_SCREEN_W, UI_BODY_H);
    lv_obj_set_style_bg_color(x->grid, C_BG, 0);
    lv_obj_set_style_bg_opa(x->grid, LV_OPA_COVER, 0);
    lv_obj_add_flag(x->grid, LV_OBJ_FLAG_CLICKABLE);   /* covers the rows */
    ui_mark_interactive(x->grid);
    for (int i = 0; i < B_LETTERS; i++) {
        char text[2] = { i ? (char)('A' + i - 1) : '#', 0 };
        x->cells[i] = cell_new(b, i, i, text, b->fonts->text_xl, -3);
    }
    cell_new(b, B_LETTERS, -1, LV_SYMBOL_CLOSE, ui_icon(32), 0);
    ui_set_hidden(x->grid, 1);
}

void letters_destroy(BrowserUI *b) {
    if (!b->letters.timer) return;
    lv_anim_delete(b->letters.bubble, fade_exec);
    lv_timer_delete(b->letters.timer);
    b->letters.timer = NULL;
}
