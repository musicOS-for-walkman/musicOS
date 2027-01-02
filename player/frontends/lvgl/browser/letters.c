/* letters.c - finding a name in a long library list: the letters at the right
 * edge, the large letter beside the finger, and the page with all letters.
 *
 * Only the track, album and artist indexes have letters: those are sorted by
 * the name on the row (ui_sortname.h), so each letter is one run of rows.
 * browser_rows_build() records where each run starts.
 *
 * The letters and the bubble float inside the scrolling host.  The GPU row
 * scene draws both on top of the rows.  The letter page is plain LVGL:
 * browser_gpu_sync() keeps the row scene off while `open` is set.
 */
#include "frontends/lvgl/browser/internal.h"
#include "frontends/lvgl/ui/gpu_browser.h"
#include "frontends/lvgl/ui/overlay_tex.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_motion.h"
#include "shared/log.h"

#define RAIL_TOP    16
#define RAIL_H      540
#define RAIL_FIRST  18          /* middle of the first letter */
#define RAIL_X      26          /* middle of the letters */
#define STEPS       (B_LETTERS - 1)
#define NAMED_EVERY 5           /* A F K P U Z are written out */
#define DOT         4
#define MARK        36
#define BUBBLE      112
#define BUBBLE_X    (UI_SCREEN_W - 160 - BUBBLE)
#define HOLD_MS     700
#define MARK_MS     60          /* between two moves of the mark */
#define GRID_COLS   5
#define GRID_CELL_H 90

static void set_letter(lv_obj_t *label, int section) {
    char text[2] = { section ? (char)('A' + section - 1) : '#', 0 };
    ui_label_set_if_changed(label, text);
}

/* Middle of a letter on the rail; '#' stands above A. */
static int letter_y(int section) {
    return RAIL_FIRST + section * (RAIL_H - 2 * RAIL_FIRST) / STEPS;
}

/* ---- rows and letters ---------------------------------------------------- */

static int list_y(const BrowserUI *b) {
    return ui_un((int)lv_obj_get_scroll_y(b->host)) - b->list.list_top;
}

/* The letter of the rows at the top of the view. */
static int section_at_top(const BrowserUI *b) {
    UiRowMap m = browser_row_map(b);
    int row = ui_rowmap_at(&m, list_y(b)), best = -1;
    for (int i = 0; i < B_LETTERS; i++) {
        int first = b->letters.first[i];
        if (first >= 0 && first <= row &&
            (best < 0 || first > b->letters.first[best])) best = i;
    }
    return best;
}

/* The nearest letter that has rows: this one, a later one, an earlier one. */
static int nearest(const BrowserUI *b, int section) {
    for (int i = section; i < B_LETTERS; i++)
        if (b->letters.first[i] >= 0) return i;
    for (int i = section; i >= 0; i--)
        if (b->letters.first[i] >= 0) return i;
    return -1;
}

/* The circle needs the room of its neighbours. */
static void show_steps(LetterIndex *x) {
    for (int i = 0; i < B_LETTERS; i++)
        ui_set_hidden(x->step[i], abs(i - x->current) <= 1 ||
                                      (i == 0 && x->first[0] < 0));
}

static void set_mark(BrowserUI *b, int section) {
    LetterIndex *x = &b->letters;
    if (section < 0 || section == x->current) return;
    x->current = section;
    x->mark_ms = lv_tick_get();
    set_letter(x->mark_label, section);
    lv_obj_set_y(x->mark, letter_y(section) - MARK / 2);
    show_steps(x);
    gpu_browser_mark(x->rail);
}

static void jump(BrowserUI *b, int section) {
    int row = section >= 0 ? b->letters.first[section] : -1;
    if (row < 0 || row >= b->rows.count) return;
    UiRowMap m = browser_row_map(b);
    lv_obj_scroll_to_y(b->host, ui_sz(b->list.list_top + ui_rowmap_y(&m, row)),
                       LV_ANIM_OFF);
    refresh_list(b);
    LOG_I("browser", "letters jump section=%d row=%d\n", section, row);
}

/* ---- the large letter ----------------------------------------------------- */

static void fade_exec(void *obj, int32_t v) {
    lv_obj_set_style_opa(obj, (lv_opa_t)v, 0);
}

static void fade_done(lv_anim_t *a) { ui_set_hidden(a->var, 1); }

static void set_dim(BrowserUI *b, int on) {
    gpu_browser_set_dim(on && b->gpu_active);
    ui_set_hidden(b->letters.scrim, !on || b->gpu_active);
}

static void bubble_hide(BrowserUI *b) {
    lv_anim_delete(b->letters.bubble, fade_exec);
    lv_timer_pause(b->letters.timer);
    ui_set_hidden(b->letters.bubble, 1);
    set_dim(b, 0);
}

static void bubble_show(BrowserUI *b, int section, int y) {
    LetterIndex *x = &b->letters;
    int max = ui_un((int)lv_obj_get_height(b->host)) - BUBBLE - 8;
    y -= BUBBLE / 2;
    lv_obj_set_y(x->bubble, y < 8 ? 8 : y > max ? max : y);
    set_letter(x->bubble_label, section);
    lv_anim_delete(x->bubble, fade_exec);
    fade_exec(x->bubble, LV_OPA_COVER);
    ui_set_hidden(x->bubble, 0);
    set_dim(b, 1);
    lv_timer_reset(x->timer);
    lv_timer_resume(x->timer);
}

static void hold_cb(lv_timer_t *t) {
    BrowserUI *b = lv_timer_get_user_data(t);
    if (lv_obj_has_state(b->letters.rail, LV_STATE_PRESSED)) return;
    lv_timer_pause(t);
    set_dim(b, 0);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, b->letters.bubble);
    lv_anim_set_exec_cb(&a, fade_exec);
    lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_duration(&a, UI_T_BASE);
    lv_anim_set_completed_cb(&a, fade_done);
    lv_anim_start(&a);
}

static void rail_cb(lv_event_t *e) {
    BrowserUI *b = lv_event_get_user_data(e);
    LetterIndex *x = &b->letters;
    lv_indev_t *dev = lv_indev_active();
    if (!dev || !x->on) return;
    lv_point_t p;
    lv_area_t a;
    lv_indev_get_point(dev, &p);
    lv_obj_get_coords(x->rail, &a);
    int y = ui_un((int)(p.y - a.y1)), range = RAIL_H - 2 * RAIL_FIRST;
    int s = ((y - RAIL_FIRST) * STEPS + range / 2) / range;
    s = nearest(b, s < 0 ? 0 : s > STEPS ? STEPS : s);
    if (s < 0) return;
    bubble_show(b, s, RAIL_TOP + y);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED || s != x->dragged) jump(b, s);
    x->dragged = s;
    set_mark(b, s);
}

/* ---- the page with all letters -------------------------------------------- */

void letters_open(BrowserUI *b) {
    LetterIndex *x = &b->letters;
    if (x->open || !x->on) return;
    int current = section_at_top(b);
    for (int i = 0; i < B_LETTERS; i++) {
        int on = x->first[i] >= 0, here = i == current;
        lv_obj_set_style_bg_color(x->cells[i], here ? C_STRONG : C_ELEV, 0);
        lv_obj_set_style_bg_opa(x->cells[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(x->cells[i], !on ? C_DISABLED :
                                    here ? C_BG : C_TEXT, 0);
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

void letters_close(BrowserUI *b) {
    if (!b->letters.bubble) return;
    bubble_hide(b);
    b->letters.open = 0;
    ui_set_hidden(b->letters.grid, 1);
}

static void close_cb(lv_event_t *e) { letters_close(lv_event_get_user_data(e)); }

static void cell_cb(lv_event_t *e) {
    BrowserUI *b = lv_event_get_user_data(e);
    int s = (int)(intptr_t)lv_obj_get_user_data(
        lv_event_get_current_target_obj(e));
    letters_close(b);
    jump(b, s);
    set_mark(b, s);
}

static void grid_create(BrowserUI *b) {
    LetterIndex *x = &b->letters;
    x->grid = ui_obj_new(b->overlay, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(x->grid, C_BG, 0);
    lv_obj_set_style_bg_opa(x->grid, LV_OPA_COVER, 0);
    lv_obj_add_flag(x->grid, LV_OBJ_FLAG_CLICKABLE);   /* covers the page */
    ui_mark_interactive(x->grid);
    UiHeader h;
    ui_header(&h, x->grid, &(UiShellParams){
        .title = TR(STR_BR_JUMP_TO), .fonts = b->fonts,
        .right_symbol = LV_SYMBOL_CLOSE, .back_cb = close_cb,
        .right_cb = close_cb, .user = b });
    int w = (UI_SCREEN_W - 2 * UI_MARGIN - (GRID_COLS - 1) * UI_GAP) / GRID_COLS;
    for (int i = 0; i < B_LETTERS; i++) {
        int pos = (i + B_LETTERS - 1) % B_LETTERS;      /* '#' comes last */
        lv_obj_t *c = ui_segment(x->grid,
                                 UI_MARGIN + pos % GRID_COLS * (w + UI_GAP),
                                 UI_HEADER_H + 4 +
                                     pos / GRID_COLS * (GRID_CELL_H + UI_GAP),
                                 w, GRID_CELL_H, "", b->fonts->text_lg, cell_cb, b);
        lv_obj_t *label = lv_obj_get_child(c, 0);
        lv_obj_remove_local_style_prop(label, LV_STYLE_TEXT_COLOR, 0);
        set_letter(label, i);
        lv_obj_set_user_data(c, (void *)(intptr_t)i);
        x->cells[i] = c;
    }
    ui_set_hidden(x->grid, 1);
}

/* ---- the letters at the edge ---------------------------------------------- */

void letters_page_built(BrowserUI *b) {
    LetterIndex *x = &b->letters;
    ui_set_hidden(x->rail, !x->on);
    x->current = x->dragged = -1;
    if (x->on) set_mark(b, section_at_top(b));
}

void letters_scrolled(BrowserUI *b) {
    LetterIndex *x = &b->letters;
    if (!x->on || lv_obj_has_state(x->rail, LV_STATE_PRESSED)) return;
    if (lv_tick_elaps(x->mark_ms) >= MARK_MS) set_mark(b, section_at_top(b));
    else x->mark_late = 1;
}

/* A mark that was skipped while the list moved fast. */
void letters_tick(BrowserUI *b) {
    LetterIndex *x = &b->letters;
    if (!x->on || !x->mark_late || lv_obj_has_state(x->rail, LV_STATE_PRESSED))
        return;
    x->mark_late = 0;
    set_mark(b, section_at_top(b));
}

/* A part that is only looked at: the touch belongs to what is below it. */
static lv_obj_t *part_new(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = ui_obj_new(parent, x, y, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *dot_new(lv_obj_t *parent, int section) {
    lv_obj_t *d = part_new(parent, RAIL_X - DOT / 2,
                           letter_y(section) - DOT / 2, DOT, DOT);
    lv_obj_set_style_radius(d, DOT / 2, 0);
    lv_obj_set_style_bg_color(d, C_DISABLED, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    return d;
}

static void rail_create(BrowserUI *b) {
    LetterIndex *x = &b->letters;
    /* Up to the edge, where a thumb comes from. */
    x->rail = ui_obj_new(b->host, UI_SCREEN_W - B_RAIL_W - UI_MARGIN / 3,
                         RAIL_TOP, B_RAIL_W + UI_MARGIN / 3, RAIL_H);
    lv_obj_add_flag(x->rail, LV_OBJ_FLAG_FLOATING);
    lv_obj_add_flag(x->rail, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(x->rail, LV_OBJ_FLAG_SCROLL_CHAIN);
    ui_mark_interactive(x->rail);
    lv_obj_add_event_cb(x->rail, rail_cb, LV_EVENT_PRESSED, b);
    lv_obj_add_event_cb(x->rail, rail_cb, LV_EVENT_PRESSING, b);
    x->step[0] = dot_new(x->rail, 0);
    int line = ui_un(lv_font_get_line_height(b->fonts->text_xs));
    for (int i = 1; i < B_LETTERS; i++) {
        if ((i - 1) % NAMED_EVERY) {
            x->step[i] = dot_new(x->rail, i);
            continue;
        }
        char text[2] = { (char)('A' + i - 1), 0 };
        lv_obj_t *l = ui_label_new(x->rail, text, b->fonts->text_xs, C_DIM, 0,
                                   letter_y(i) - line / 2);
        x->step[i] = l;
        lv_obj_set_width(l, 2 * RAIL_X);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    }
    x->mark = part_new(x->rail, RAIL_X - MARK / 2, 0, MARK, MARK);
    lv_obj_set_style_radius(x->mark, MARK / 2, 0);
    lv_obj_set_style_bg_color(x->mark, C_STRONG, 0);
    lv_obj_set_style_bg_opa(x->mark, LV_OPA_COVER, 0);
    x->mark_label = ui_label_new(x->mark, "", b->fonts->text_sm, C_BG, 0, 0);
    lv_obj_center(x->mark_label);
    ui_set_hidden(x->rail, 1);
}

void letters_create(BrowserUI *b) {
    LetterIndex *x = &b->letters;
    /* Leaves the rows at 35 % without the GPU scene. */
    x->scrim = part_new(b->host, 0, 0, UI_SCREEN_W, UI_BODY_H);
    lv_obj_add_flag(x->scrim, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_style_bg_color(x->scrim, C_BG, 0);
    lv_obj_set_style_bg_opa(x->scrim, 166, 0);
    ui_set_hidden(x->scrim, 1);
    rail_create(b);

    x->bubble = part_new(b->host, BUBBLE_X, 0, BUBBLE, BUBBLE);
    lv_obj_add_flag(x->bubble, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_style_bg_color(x->bubble, C_ELEV, 0);
    lv_obj_set_style_bg_opa(x->bubble, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(x->bubble, UI_RADIUS_M, 0);
    x->bubble_label = ui_label_new(x->bubble, "", b->fonts->letter, C_STRONG,
                                   0, 0);
    lv_obj_center(x->bubble_label);
    ui_set_hidden(x->bubble, 1);
    overlay_tex_register(x->bubble);
    x->timer = lv_timer_create(hold_cb, HOLD_MS, b);
    lv_timer_pause(x->timer);
    grid_create(b);
}

void letters_destroy(BrowserUI *b) {
    if (!b->letters.timer) return;
    lv_anim_delete(b->letters.bubble, fade_exec);
    lv_timer_delete(b->letters.timer);
    b->letters.timer = NULL;
}
