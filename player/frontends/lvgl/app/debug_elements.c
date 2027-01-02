/* debug_elements.c - see debug_elements.h.  The texts are samples for the
 * test pictures and never reach a user, so they are not translated. */
#include "frontends/lvgl/app/debug_elements.h"

#ifdef MUSICOS_HOST

#include <string.h>

#include "frontends/lvgl/ui/ui_cards.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_dialog.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/ui/ui_key.h"
#include "frontends/lvgl/ui/ui_path_step.h"
#include "frontends/lvgl/ui/ui_rows.h"
#include "frontends/lvgl/ui/ui_sheet.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_state.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_tick_ring.h"
#include "frontends/lvgl/ui/ui_tune.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#define W2 ((UI_SCREEN_W - 2 * UI_MARGIN - UI_GAP) / 2)
#define X2 (UI_MARGIN + W2 + UI_GAP)
#define W1 (UI_SCREEN_W - 2 * UI_MARGIN)

static void nothing_cb(lv_event_t *e) { (void)e; }

static void controls(lv_obj_t *b, const UiFonts *f) {
    static const char *const three[] = { "Auto", "Small", "Large" };
    static const struct { const char *text; UiButtonKind kind; } kinds[] = {
        { "Outline", UI_BTN_OUTLINE }, { "Accent", UI_BTN_ACCENT },
        { "Tonal", UI_BTN_TONAL },     { "Danger", UI_BTN_DANGER },
    };
    int y = 0;
    for (int i = 0; i < 4; i++) {
        lv_obj_t *on = ui_button(b, UI_MARGIN, y, W2, UI_TOUCH, kinds[i].text,
                                 f->text_md, kinds[i].kind, nothing_cb, NULL);
        lv_obj_t *off = ui_button(b, X2, y, W2, UI_TOUCH, "", f->text_md,
                                  kinds[i].kind, nothing_cb, NULL);
        if (i % 2) lv_obj_add_state(on, LV_STATE_PRESSED);
        ui_button_set(off, "Disabled", kinds[i].kind, 1);
        y += UI_TOUCH + UI_GAP;
    }
    for (int i = 0; i < 2; i++) {
        UiSegmented seg;
        ui_segmented(&seg, b, UI_MARGIN, y, W1, i ? UI_ROW_S : UI_TOUCH, three,
                     3, f->text_base, nothing_cb, NULL);
        ui_segmented_select(&seg, i ? -1 : 1);
        y += (i ? UI_ROW_S : UI_TOUCH) + UI_GAP;
    }
    ui_switch(b, UI_MARGIN, y + 15, 0, nothing_cb, NULL);
    ui_switch(b, UI_MARGIN + 96, y + 15, 1, nothing_cb, NULL);
    ui_icon_button(b, UI_MARGIN + 216, y, UI_TOUCH, UI_TOUCH, LV_SYMBOL_EDIT,
                   32, C_TEXT, nothing_cb, NULL);
    ui_icon_button(b, UI_MARGIN + 288, y, UI_TOUCH, UI_TOUCH, LV_SYMBOL_TRASH,
                   32, C_WARN, nothing_cb, NULL);
    lv_obj_add_state(ui_icon_button(b, UI_MARGIN + 360, y, UI_TOUCH, UI_TOUCH,
                                    LV_SYMBOL_CLOSE, 32, C_TEXT, nothing_cb, NULL),
                     LV_STATE_PRESSED);
    y += UI_TOUCH + UI_GAP;
    ui_slider(b, UI_MARGIN + 16, y, W2 - 32, 0, 100, 40);
    ui_slider(b, X2 + 16, y, W2 - 32, -10, 10, 4);
    y += UI_SLIDER_H + UI_GAP;
    ui_slider_set_disabled(ui_slider(b, UI_MARGIN + 16, y, W2 - 32, 0, 100, 70), 1);
    lv_bar_set_value(ui_progress(b, X2, y + 6, W2, 0), 620, LV_ANIM_OFF);
    lv_bar_set_value(ui_progress(b, X2, y + 22, W2, 1), 620, LV_ANIM_OFF);
}

static void rows(lv_obj_t *b, const UiFonts *f) {
    int y = ui_section_label(b, 0, f, "Section");
    UiRowParams p = { .icon = LV_SYMBOL_WIFI, .title = "Opens a page",
                      .value = "Value", .chevron = 1, .cb = nothing_cb };
    y += ui_row(b, y, f, &p).h;
    p.sub = "With a second line";
    UiRow pressed = ui_row(b, y, f, &p);
    lv_obj_add_state(pressed.row, LV_STATE_PRESSED);
    y += pressed.h;
    UiRow r = ui_row(b, y, f, &(UiRowParams){
        .icon = LV_SYMBOL_IMAGE, .title = "A name that is much too long for it",
        .sub = "Switch", .cb = nothing_cb });
    ui_row_switch(&r, 1, nothing_cb, NULL);
    y += r.h;
    r = ui_row(b, y, f, &(UiRowParams){ .icon = LV_SYMBOL_REFRESH,
        .title = "Progress", .value = "62 %", .meter = 1 });
    lv_bar_set_value(r.bar, 620, LV_ANIM_OFF);
    y += r.h;
    r = ui_row(b, y, f, &(UiRowParams){ .title = "Chosen", .cb = nothing_cb });
    ui_row_mark(&r);
    y += r.h;
    r = ui_row(b, y, f, &(UiRowParams){ .title = "Not available", .indent = 52,
        .value = "Off", .chevron = 1, .cb = nothing_cb });
    ui_row_set_dim(&r, 1);
    y += r.h;
    r = ui_row(b, y, f, &(UiRowParams){ .title = "With a button", .sub = "Row at rest" });
    ui_row_button(&r, f, "Forget", nothing_cb, NULL);
    y += r.h;
    y += ui_fact_row(b, y, f, "Fact", "Value", NULL, NULL).h;
    ui_fact_row(b, y, f, "Fact", "Opens something", nothing_cb, NULL);
}

static void cards(lv_obj_t *b, const UiFonts *f) {
    UiSummary c = ui_summary(b, 0, f, LV_SYMBOL_BLUETOOTH, "Headphones",
                             "Connected");
    int y = c.h + UI_GAP;
    c = ui_summary(b, y, f, NULL, "Without an icon", "One quiet line");
    y += c.h + UI_GAP;
    c = ui_summary(b, y, f, LV_SYMBOL_WARNING, "With two buttons", "Went wrong");
    ui_summary_actions(&c, f, "Details", nothing_cb, "Retry", nothing_cb, NULL);
    y = ui_note(b, y + c.h + UI_GAP, f,
                "A note between the margins, long enough to need a second line.",
                C_MUTED);
    lv_obj_t *slider;
    y += ui_slider_row(b, y - UI_MARGIN, f, "Slider row", "50%", 12, 0, 4, 2, &slider).h;
    (void)ui_row(b, y - UI_MARGIN, f, &(UiRowParams){ .title = "Whole name",
        .value = "A value that is too long for the line", .ticker = 1,
        .chevron = 1, .cb = nothing_cb });
}

static void sound(lv_obj_t *b, const UiFonts *f) {
    UiTune t = ui_tune(b, 0, f, "Bass", UI_TUNE_NAME, -24, 24, nothing_cb, NULL, NULL);
    ui_tune_set(&t, 8, "+4.0", 0);
    t = ui_tune(b, UI_TUNE_H, f, "Frequency", UI_TUNE_NAME_L, 0, 1000, nothing_cb,
                nothing_cb, NULL);
    ui_tune_set(&t, 500, "1.8 kHz", 1);
    static const UiPathLine line[4] = { UI_PATH_NONE, UI_PATH_CLEAN, UI_PATH_CHANGED,
                                        UI_PATH_NONE };
    static const char *const title[3] = { "Plain", "On", "Off" };
    int y = 2 * UI_TUNE_H;
    for (int i = 0; i < 3; i++, y += UI_ROW_L) {
        UiPathStep p;
        ui_path_step(&p, b, y, f, UI_ICON_EQUALIZER, title[i], nothing_cb, NULL);
        ui_path_step_set(&p, (UiStepState)i, "What it does", "Value", line[i],
                         line[i + 1]);
    }
    y += UI_GAP;
    for (int i = 0; i < 3; i++) {
        lv_obj_t *k = ui_key(b, UI_MARGIN + i * 148, y, 136, 84, "5", f->text_lg,
                             nothing_cb, NULL);
        ui_key_set(k, NULL, i == 1, i == 2);
    }
}

static void rings(lv_obj_t *b) {
    for (int i = 0; i < 2; i++)
        ui_tick_ring_set(ui_tick_ring(b, 80, i * (UI_TICK_RING + UI_GAP)), i ? 31 : 100,
                         i ? UI_RING_STOPPED : UI_RING_DONE, 0);
}

void debug_elements_open(PlayerUI *ui, const char *name) {
    const UiFonts *f = &ui->fonts;
    UiShell shell;
    ui_shell_create(&shell, ui->content, &(UiShellParams){
        .title = "Elements", .fonts = f, .back_cb = nothing_cb, .right_symbol = LV_SYMBOL_SETTINGS });
    ui_header_set(shell.title, shell.subtitle, "Elements", name);
    lv_obj_t *b = shell.host;
    ui_set_hidden(shell.overlay, 0);
    if (!strcmp(name, "rows")) rows(b, f);
    else if (!strcmp(name, "sound")) sound(b, f);
    else if (!strcmp(name, "rings")) rings(b);
    else if (!strcmp(name, "cards")) {
        cards(b, f);
        ui_show_toast(ui, "A short message");
    } else if (!strcmp(name, "sheet")) {
        UiSheet sheet;
        ui_sheet_open(&sheet, shell.overlay, f, 420, "Sheet", "With a quiet line",
                      nothing_cb, NULL);
        ui_fact_row(sheet.body, 0, f, "Fact", "Value", NULL, NULL);
    } else if (!strcmp(name, "dialog")) {
        UiDialog d;
        ui_dialog_create(&d, shell.overlay, f, &(UiDialogParams){
            .title = "Delete?", .cancel_text = "Cancel", .ok_text = "Delete",
            .ok_danger = 1, .cancel_cb = nothing_cb, .ok_cb = nothing_cb });
        ui_dialog_show(&d, "Delete this?", "A question that needs two lines "
                       "before it comes to an end.");
    } else if (!strcmp(name, "state")) {
        ui_state_page(b, f, &(UiStateParams){ .icon = LV_SYMBOL_WARNING, .warn = 1,
            .title = "Not available", .text = "What went wrong, in one sentence.",
            .note = "A quiet last line", .action = "Retry", .action_cb = nothing_cb,
            .close = "Close", .close_cb = nothing_cb });
    } else if (!strcmp(name, "steps")) {
        static const char *const steps[] = { "Done", "Now", "Later" };
        ui_steps_page(b, f, "Connecting", "Keep the cable in", steps, 3, 1);
    } else {
        controls(b, f);
    }
}

#else

void debug_elements_open(PlayerUI *ui, const char *name) {
    (void)ui;
    (void)name;
}

#endif
