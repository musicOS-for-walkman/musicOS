/* ui_ticker.c - see ui_ticker.h. */
#include "frontends/lvgl/ui/ui_ticker.h"

#include "frontends/lvgl/ui/gpu_panel.h"
#include "frontends/lvgl/ui/ui_motion.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GAP_W  30   /* between the end of the text and its second copy */
#define FADE_W 20

typedef struct {
    lv_obj_t *view, *label, *dup;
    lv_obj_t *fade[2];      /* left, right; only while it runs */
    char text[160];         /* LVGL writes the dots into the label's own copy */
    int max_w, text_w;
    int running, rested;
    uint32_t since;         /* when it started or came to rest */
} Ticker;

static Ticker *ticker_of(lv_obj_t *view) {
    return view ? (Ticker *)lv_obj_get_user_data(view) : NULL;
}

static int touched_since(uint32_t tick) {
    return lv_display_get_inactive_time(NULL) < lv_tick_elaps(tick);
}

static lv_obj_t *make_fade(lv_obj_t *view, int h, int right) {
    lv_obj_t *f = ui_obj_new(view, 0, 0, FADE_W, h);
    lv_obj_clear_flag(f, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(f, C_BG, 0);
    lv_obj_set_style_bg_grad_color(f, C_BG, 0);
    lv_obj_set_style_bg_grad_dir(f, LV_GRAD_DIR_HOR, 0);
    lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_main_opa(f, right ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    lv_obj_set_style_bg_grad_opa(f, right ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    if (right) lv_obj_align(f, LV_ALIGN_TOP_RIGHT, 0, 0);
    ui_set_hidden(f, 1);
    return f;
}

static void rest(Ticker *t);

static void step_cb(void *var, int32_t x) {
    Ticker *t = ticker_of((lv_obj_t *)var);
    if (!t || !t->running) return;
    if (touched_since(t->since)) {
        rest(t);
        return;
    }
    lv_obj_set_x(t->label, x);
    lv_obj_set_x(t->dup, x + t->text_w + GAP_W);
    ui_set_hidden(t->fade[0], x == 0);
    gpu_panel_mark(t->view);
}

/* Shortened, at its start. */
static void rest(Ticker *t) {
    int w = t->text_w < t->max_w ? t->text_w : t->max_w;
    if (t->running) lv_anim_delete(t->view, step_cb);
    t->running = 0;
    lv_obj_set_width(t->view, w);
    lv_obj_set_x(t->label, 0);
    ui_label_dot(t->label, w, 0, LV_TEXT_ALIGN_RIGHT);
    ui_set_hidden(t->dup, 1);
    ui_set_hidden(t->fade[0], 1);
    ui_set_hidden(t->fade[1], 1);
    gpu_panel_mark(t->view);
}

static void done_cb(lv_anim_t *a) {
    Ticker *t = ticker_of((lv_obj_t *)a->var);
    if (!t) return;
    t->rested = 1;
    t->since = lv_tick_get();
    rest(t);
}

static void run(Ticker *t) {
    int total = t->text_w + GAP_W;
    t->running = 1;
    t->rested = 0;
    t->since = lv_tick_get();
    lv_label_set_long_mode(t->label, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(t->label, t->text_w);
    lv_obj_set_width(t->dup, t->text_w);
    lv_label_set_text(t->dup, t->text);
    ui_set_hidden(t->dup, 0);
    ui_set_hidden(t->fade[1], 0);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, t->view);
    lv_anim_set_exec_cb(&a, step_cb);
    lv_anim_set_completed_cb(&a, done_cb);
    lv_anim_set_values(&a, 0, -total);
    lv_anim_set_duration(&a, (uint32_t)(total * 1000 / UI_TICKER_PX_S));
    lv_anim_set_repeat_delay(&a, UI_TICKER_HOLD);
    lv_anim_set_repeat_count(&a, UI_TICKER_PASSES);
    lv_anim_set_path_cb(&a, UI_EASE_NONE);
    lv_anim_start(&a);
}

static void delete_cb(lv_event_t *e) {
    lv_obj_t *view = lv_event_get_current_target_obj(e);
    lv_anim_delete(view, step_cb);
    free(ticker_of(view));
    lv_obj_set_user_data(view, NULL);
}

lv_obj_t *ui_ticker_new(lv_obj_t *parent, const lv_font_t *font,
                        lv_color_t color, int y, int h) {
    lv_obj_t *view = ui_obj_new(parent, 0, y, 0, h);
    lv_obj_clear_flag(view, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_overflow_visible(view, false);
    Ticker *t = calloc(1, sizeof(*t));
    if (!t) return view;
    t->view = view;
    t->label = ui_label_new(view, "", font, color, 0, 0);
    t->dup = ui_label_new(view, "", font, color, 0, 0);
    lv_label_set_long_mode(t->dup, LV_LABEL_LONG_CLIP);
    t->fade[0] = make_fade(view, h, 0);
    t->fade[1] = make_fade(view, h, 1);
    lv_obj_set_user_data(view, t);
    lv_obj_add_event_cb(view, delete_cb, LV_EVENT_DELETE, NULL);
    rest(t);
    return view;
}

void ui_ticker_set_max_width(lv_obj_t *ticker, int w) {
    Ticker *t = ticker_of(ticker);
    if (!t) return;
    t->max_w = w > 0 ? w : 0;
    rest(t);
}

void ui_ticker_set_text(lv_obj_t *ticker, const char *text) {
    Ticker *t = ticker_of(ticker);
    if (!t) return;
    char next[sizeof(t->text)];
    snprintf(next, sizeof(next), "%s", text ? text : "");
    if (strcmp(t->text, next) == 0) return;
    memcpy(t->text, next, sizeof(next));
    t->text_w = next[0] ? ui_text_width(t->label, next) : 0;
    t->rested = 0;
    lv_label_set_text(t->label, next);
    rest(t);
}

void ui_ticker_tick(lv_obj_t *ticker, int still) {
    Ticker *t = ticker_of(ticker);
    if (!t) return;
    int want = !still && t->max_w > 0 && t->text_w > t->max_w &&
               lv_display_get_inactive_time(NULL) >= UI_TICKER_IDLE &&
               !(t->rested && !touched_since(t->since));
    if (want && !t->running) run(t);
    else if (!want && t->running) rest(t);
}
