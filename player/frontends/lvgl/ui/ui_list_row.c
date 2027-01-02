/* ui_list_row.c - see ui_list_row.h. */
#include "frontends/lvgl/ui/ui_list_row.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <string.h>

#define COVER_L     72
#define COVER_S     56
#define COVER_GAP   18
#define COVER_GAP_S 16
#define ICON_PX     32
#define ICON_GAP    20
#define MARK_PX     28      /* waveform, play */
#define CHEVRON_PX  24
#define NUMBER_W    28
#define NUMBER_GAP  18
#define SUB_GAP     2
#define LETTER_H    44
#define LABEL_H     48
#define LABEL_Y     18

int ui_list_row_h(UiListRowKind kind) {
    switch (kind) {
    case UI_LROW_MEDIA:
    case UI_LROW_ICON_2:
    case UI_LROW_ALBUM:  return UI_ROW_L;
    case UI_LROW_LETTER: return LETTER_H;
    case UI_LROW_LABEL:  return LABEL_H;
    default:             return UI_ROW_M;
    }
}

static int line_h(const lv_font_t *font) {
    return ui_un(lv_font_get_line_height(font) + ui_scale() - 1);
}

static int text_w(const lv_font_t *font, const char *text) {
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return ui_un((int)size.x + ui_scale() - 1) + 2;
}

static void put(UiListRowDraw *d, const char *text, const lv_font_t *font,
                UiColorId color, int x, int y, int w, lv_text_align_t align) {
    if (!text[0] || w <= 0 || d->texts >= UI_LROW_TEXTS) return;
    d->text[d->texts++] = (UiListRowText){ text, font, color, x, y, w, align };
}

/* One line, in the middle of the row. */
static void put_mid(UiListRowDraw *d, const char *text, const lv_font_t *font,
                    UiColorId color, int x, int w, lv_text_align_t align) {
    put(d, text, font, color, x, (d->h - line_h(font)) / 2, w, align);
}

void ui_list_row_draw(UiListRowDraw *d, const UiListRow *r, const UiFonts *f) {
    memset(d, 0, sizeof(*d));
    d->h = ui_list_row_h(r->kind);
    int x = UI_MARGIN, right = r->w - UI_MARGIN;
    if (r->kind == UI_LROW_LETTER) {
        put_mid(d, r->title, f->text_base, UI_C_STRONG, x, right - x,
                LV_TEXT_ALIGN_LEFT);
        return;
    }
    if (r->kind == UI_LROW_LABEL) {
        put(d, r->title, f->text_xs, UI_C_DIM, x, LABEL_Y, right - x,
            LV_TEXT_ALIGN_LEFT);
        return;
    }
    d->line_x = x;
    d->line_w = right - x;
    d->line = UI_C_LINE_SOFT;
    UiColorId title = r->playing ? UI_C_ACCENT : r->passed ? UI_C_PASSED
                                                           : UI_C_TEXT;
    UiColorId sub = r->passed ? UI_C_PASSED : UI_C_DIM;
    UiColorId value = sub;
    int mark = r->playing;

    /* What stands at the left. */
    switch (r->kind) {
    case UI_LROW_TRACK:
        /* A number of three digits is wider than its column. */
        if (r->playing)
            put_mid(d, LV_SYMBOL_VIDEO, ui_icon(MARK_PX), UI_C_ACCENT, x,
                    NUMBER_W + 2, LV_TEXT_ALIGN_LEFT);
        else
            put_mid(d, r->number, f->text_sm, UI_C_DIM, x - 8, NUMBER_W + 16,
                    LV_TEXT_ALIGN_CENTER);
        x += NUMBER_W + NUMBER_GAP;
        mark = 0;
        break;
    case UI_LROW_ICON:
    case UI_LROW_ICON_2:
        put_mid(d, r->icon, ui_icon(ICON_PX), UI_C_MUTED, x, ICON_PX + 2,
                LV_TEXT_ALIGN_LEFT);
        x += ICON_PX + ICON_GAP;
        value = UI_C_MUTED;
        break;
    default:
        d->cover = r->kind == UI_LROW_MEDIA_S ? COVER_S : COVER_L;
        d->cover_x = x;
        d->cover_y = (d->h - d->cover) / 2;
        x += d->cover + (r->kind == UI_LROW_MEDIA ? COVER_GAP : COVER_GAP_S);
        break;
    }

    /* What stands at the right, from the edge inwards. */
    if (r->kind == UI_LROW_ALBUM) {
        title = UI_C_STRONG;
        d->line = UI_C_TRACK;
        put_mid(d, LV_SYMBOL_PLAY, ui_icon(MARK_PX), UI_C_MUTED,
                r->w - UI_LROW_PLAY_W, UI_LROW_PLAY_W - 4, LV_TEXT_ALIGN_CENTER);
        right = r->w - UI_LROW_PLAY_W;
        mark = 0;
    }
    if (r->chevron) {
        /* The drawing is narrower than its box; the row ends with the tip. */
        put_mid(d, LV_SYMBOL_RIGHT, ui_icon(CHEVRON_PX), UI_C_CHEVRON,
                right - CHEVRON_PX, CHEVRON_PX + 2, LV_TEXT_ALIGN_RIGHT);
        right -= CHEVRON_PX + UI_GAP / 2;
    }
    if (r->value[0]) {
        int w = text_w(f->text_sm, r->value);
        put_mid(d, r->value, f->text_sm, value, right - w, w,
                LV_TEXT_ALIGN_RIGHT);
        right -= w + UI_GAP;
    }
    if (mark) {
        put_mid(d, LV_SYMBOL_VIDEO, ui_icon(MARK_PX), UI_C_ACCENT,
                right - MARK_PX, MARK_PX + 2, LV_TEXT_ALIGN_LEFT);
        right -= MARK_PX + UI_GAP;
    }

    int th = line_h(f->text_md);
    int y = (d->h - th - (r->sub[0] ? SUB_GAP + line_h(f->text_xs) : 0)) / 2;
    put(d, r->title, f->text_md, title, x, y, right - x, LV_TEXT_ALIGN_LEFT);
    put(d, r->sub, f->text_xs, sub, x, y + th + SUB_GAP, right - x,
        LV_TEXT_ALIGN_LEFT);
}

/* ---- LVGL -------------------------------------------------------------- */

void ui_list_row_create(UiListRowView *v, lv_obj_t *row, const UiFonts *f) {
    cover_thumb_create(&v->cover, row, 0, 0, COVER_L);
    for (int i = 0; i < UI_LROW_TEXTS; i++)
        v->text[i] = ui_label_new(row, "", f->text_md, C_TEXT, 0, 0);
    v->line = ui_obj_new(row, 0, 0, 1, 1);
    lv_obj_remove_flag(v->line, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(v->line, LV_OPA_COVER, 0);
}

static void bind_cover(CoverThumb *t, const UiListRow *r,
                       const UiListRowDraw *d) {
    cover_thumb_show(t, d->cover > 0);
    if (!d->cover) return;
    lv_obj_set_pos(t->frame, d->cover_x, d->cover_y);
    lv_obj_set_size(t->frame, d->cover, d->cover);
    lv_obj_set_size(t->img, d->cover, d->cover);
    lv_obj_center(t->ph);
    cover_thumb_set_track_group(t, r->group, r->cover, r->track);
}

void ui_list_row_bind(UiListRowView *v, const UiListRow *r, const UiFonts *f) {
    UiListRowDraw d;
    ui_list_row_draw(&d, r, f);
    bind_cover(&v->cover, r, &d);
    for (int i = 0; i < UI_LROW_TEXTS; i++) {
        lv_obj_t *l = v->text[i];
        ui_set_hidden(l, i >= d.texts);
        if (i >= d.texts) continue;
        const UiListRowText *t = &d.text[i];
        lv_obj_set_style_text_font(l, t->font, 0);
        lv_obj_set_style_text_color(l, ui_theme_color(t->color), 0);
        ui_label_dot(l, t->w, 0, t->align);
        lv_obj_set_pos(l, t->x, t->y);
        ui_label_set_if_changed(l, t->text);
    }
    ui_set_hidden(v->line, d.line_w == 0);
    lv_obj_set_pos(v->line, d.line_x, d.h - 1);
    lv_obj_set_width(v->line, d.line_w);
    lv_obj_set_style_bg_color(v->line, ui_theme_color(d.line), 0);
}
