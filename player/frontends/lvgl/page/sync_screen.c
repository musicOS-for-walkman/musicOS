/* page/sync_screen.c - see page/sync_screen.h. */
#include "frontends/lvgl/page/sync_screen.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdio.h>
#include <stdlib.h>

#define INNER_W  (UI_SCREEN_W - 2 * UI_MARGIN)
#define RING_Y   (UI_HEADER_H + 8 + UI_PANEL_EXTRA / 2)
#define BELOW_Y  (RING_Y + UI_TICK_RING + 20)
#define FACTS_H  28
#define NUMBER_DY 14        /* the percent sign hangs below the digits' top */

struct SyncScreen {
    const UiFonts *fonts;
    void (*on_close)(void *ctx);
    void *ctx;
    lv_obj_t *parent;
    /* Built on show and deleted on hide, so that colours and language are
     * always current and nothing is kept between syncs. */
    lv_obj_t *overlay;
    UiHeader header;
    lv_obj_t *ring;
    lv_obj_t *number;
    lv_obj_t *percent;
    lv_obj_t *caption;
    lv_obj_t *file;
    lv_obj_t *folder;
    lv_obj_t *note;
    lv_obj_t *files;
    lv_obj_t *size;
    lv_obj_t *button;
};

static void close_cb(lv_event_t *e) {
    SyncScreen *s = lv_event_get_user_data(e);
    if (s && s->on_close) s->on_close(s->ctx);
}

SyncScreen *sync_screen_create(lv_obj_t *parent, const UiFonts *fonts,
                               void (*on_close)(void *ctx), void *ctx) {
    if (!parent || !fonts) return NULL;
    SyncScreen *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->parent = parent;
    s->fonts = fonts;
    s->on_close = on_close;
    s->ctx = ctx;
    return s;
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, lv_color_t col,
                      int y, int h) {
    lv_obj_t *l = ui_label_new(parent, "", font, col, UI_MARGIN, y);
    ui_label_dot(l, INNER_W, h, LV_TEXT_ALIGN_LEFT);
    return l;
}

/* The number and its percent sign, together in the middle of the ring. */
static void place_number(SyncScreen *s, const SyncScreenText *t) {
    char num[16] = "";
    const int part = t->percent >= 0, done = t->ring == UI_RING_DONE;
    if (!done && (part || t->count >= 0))
        snprintf(num, sizeof(num), "%d", part ? t->percent : t->count);
    ui_label_set_if_changed(s->number, num);
    ui_label_set_if_changed(s->percent, num[0] && part ? "%" : "");
    ui_label_set_if_changed(s->caption, part || done ? "" : t->caption);
    lv_obj_set_style_text_color(s->number, t->ring == UI_RING_STOPPED ? C_MUTED : C_STRONG,
                                0);
    const int nw = ui_un(ui_text_width(s->number, num));
    const int pw = num[0] && part ? ui_un(ui_text_width(s->percent, "%")) + 8 : 0;
    const int x = (UI_SCREEN_W - nw - pw) / 2;
    const int h = ui_un(lv_font_get_line_height(ui_font_number(0)));
    const int y = RING_Y + (UI_TICK_RING - h) / 2;
    lv_obj_set_pos(s->number, x, y);
    lv_obj_set_pos(s->percent, x + nw + 8, y + NUMBER_DY);
}

void sync_screen_show(SyncScreen *s) {
    if (!s || s->overlay) return;
    const UiFonts *f = s->fonts;
    lv_obj_t *ov = ui_obj_new(s->parent, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    s->overlay = ov;
    lv_obj_set_style_bg_color(ov, C_BG, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_COVER, 0);
    lv_obj_set_clickable(ov, true);
    ui_mark_interactive(ov);

    UiShellParams hp = { .title = "", .fonts = f };
    ui_header(&s->header, ov, &hp);
    s->ring = ui_tick_ring(ov, (UI_SCREEN_W - UI_TICK_RING) / 2, RING_Y);
    s->number = ui_label_new(ov, "", ui_font_number(0), C_STRONG, 0, 0);
    lv_obj_set_style_text_letter_space(s->number, -4, 0);
    s->percent = ui_label_new(ov, "", f->text_xl, C_MUTED, 0, 0);
    s->caption = ui_label_new(ov, "", f->text_sm, C_MUTED, UI_MARGIN,
                              RING_Y + UI_TICK_RING / 2 + 52);
    ui_label_dot(s->caption, INNER_W, FACTS_H, LV_TEXT_ALIGN_CENTER);

    s->file = text(ov, f->text_md, C_TEXT, BELOW_Y + 17, 32);
    s->folder = text(ov, f->text_xs, C_DIM, BELOW_Y + 50, 26);
    s->note = ui_label_new(ov, "", f->text_base, C_TEXT, UI_MARGIN, 0);
    lv_obj_set_width(s->note, INNER_W);
    s->files = text(ov, f->text_sm, C_MUTED, 0, FACTS_H);
    s->size = text(ov, f->text_sm, C_MUTED, 0, FACTS_H);
    lv_obj_set_style_text_align(s->size, LV_TEXT_ALIGN_RIGHT, 0);

    s->button = ui_button(ov, UI_MARGIN, UI_CONTENT_H - UI_MARGIN - UI_BUTTON_H,
                          INNER_W, UI_BUTTON_H, "", f->text_md, UI_BTN_TONAL,
                          close_cb, s);
    lv_obj_move_foreground(ov);
}

void sync_screen_hide(SyncScreen *s) {
    if (!s || !s->overlay) return;
    /* The press that closes it is still being handled in there. */
    ui_set_hidden(s->overlay, 1);
    lv_obj_delete_async(s->overlay);
    s->overlay = NULL;
}

int sync_screen_is_open(const SyncScreen *s) { return s && s->overlay; }

void sync_screen_set(SyncScreen *s, const SyncScreenText *t) {
    if (!s || !s->overlay || !t) return;
    ui_header_set(s->header.title, s->header.sub, t->title, t->from);
    ui_tick_ring_set(s->ring, t->percent, t->ring, t->moving);
    place_number(s, t);
    /* While it runs there is a file, or a note in its place.  At the end the
     * totals move up and the note follows them. */
    const int run = t->ring == UI_RING_RUN, file = run && t->file[0];
    ui_label_set_if_changed(s->file, file ? t->file : "");
    ui_label_set_if_changed(s->folder, file ? t->folder : "");
    ui_label_set_if_changed(s->note, file ? "" : t->note);
    lv_obj_set_style_text_color(s->note, run ? C_MUTED : C_TEXT, 0);
    lv_obj_set_y(s->note, BELOW_Y + (run ? 17 : FACTS_H + 16));
    ui_label_set_if_changed(s->files, t->files);
    ui_label_set_if_changed(s->size, t->size);
    lv_obj_set_y(s->files, BELOW_Y + (run ? UI_ROW_L + 8 : 0));
    lv_obj_set_y(s->size, BELOW_Y + (run ? UI_ROW_L + 8 : 0));
    ui_button_set(s->button, t->button, UI_BTN_TONAL, 0);
}

void sync_screen_destroy(SyncScreen *s) {
    if (!s) return;
    if (s->overlay) lv_obj_delete(s->overlay);
    free(s);
}
