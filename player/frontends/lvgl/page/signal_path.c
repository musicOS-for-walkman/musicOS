/* signal_path.c - see signal_path.h. */
#include "frontends/lvgl/page/signal_path.h"

#include "frontends/lvgl/ui/ui_cards.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_transition.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "shared/i18n.h"

#include <stdio.h>
#include <stdlib.h>

#define REFRESH_MS 500

struct SignalPath {
    SignalPathHooks hooks;
    UiShell page;
    UiSummary card;
    UiPathStep step[PATH_STEPS];
    lv_timer_t *timer;
};

static void refresh(SignalPath *p) {
    SignalPathModel m = {0};
    p->hooks.read(p->hooks.ctx, &m);
    const int changed = m.changed_by[0] != 0;
    char by[192];
    snprintf(by, sizeof(by), TR(STR_PATH_BY_FMT), m.changed_by);
    ui_label_set_if_changed(p->card.title, TR(changed ? STR_PATH_CHANGED : STR_PATH_CLEAN));
    ui_label_set_if_changed(p->card.sub, changed ? by : TR(STR_PATH_CLEAN_SUB));
    lv_obj_set_style_text_color(p->card.icon, changed ? C_ACCENT : C_TEXT, 0);

    /* The line takes the accent from the first step that changes the sound. */
    UiPathLine line = UI_PATH_NONE;
    for (int i = 0; i < PATH_STEPS; i++) {
        const UiPathLine above = line;
        if (m.step[i].state == UI_STEP_ON) line = UI_PATH_CHANGED;
        else if (line == UI_PATH_NONE) line = UI_PATH_CLEAN;
        ui_path_step_set(&p->step[i], m.step[i].state, m.step[i].sub, m.step[i].value,
                         above, i == PATH_STEPS - 1 ? UI_PATH_NONE : line);
    }
}

static void timer_cb(lv_timer_t *t) { refresh((SignalPath *)lv_timer_get_user_data(t)); }

static void close_cb(lv_event_t *e) {
    SignalPath *p = (SignalPath *)lv_event_get_user_data(e);
    lv_timer_pause(p->timer);
    ui_set_hidden(p->page.overlay, 1);
    p->hooks.on_close(p->hooks.ctx);
}

static void step_cb(lv_event_t *e) {
    SignalPath *p = (SignalPath *)lv_event_get_user_data(e);
    for (int i = 0; i < PATH_STEPS; i++)
        if (p->step[i].row == lv_event_get_current_target_obj(e))
            p->hooks.on_step(p->hooks.ctx, (PathStepId)i);
}

SignalPath *signal_path_create(lv_obj_t *parent, const UiFonts *fonts,
                               const SignalPathHooks *hooks) {
    if (!parent || !fonts || !hooks) return NULL;
    SignalPath *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->hooks = *hooks;
    UiShellParams sp = {
        .title = TR(STR_PATH_TITLE), .fonts = fonts, .back_cb = close_cb, .user = p,
    };
    ui_shell_create(&p->page, parent, &sp);
    static const struct { const char *icon; UiStrId title; } STEP[PATH_STEPS] = {
        { LV_SYMBOL_AUDIO, STR_PATH_FILE },
        { UI_ICON_EQUALIZER, STR_EQ_TITLE },
        { UI_ICON_ALBUM, STR_EQ_EFFECTS },
        { LV_SYMBOL_VIDEO, STR_PATH_LEVEL },
        { LV_SYMBOL_VOLUME_MAX, STR_PATH_VOLUME },
        { UI_ICON_HEADPHONES, STR_PATH_OUTPUT },
    };
    lv_obj_t *host = p->page.host;
    p->card = ui_summary(host, 4, fonts, UI_ICON_EQUALIZER, "", "");
    int y = 4 + p->card.h + UI_GAP;
    for (int i = 0; i < PATH_STEPS; i++, y += UI_ROW_L)
        ui_path_step(&p->step[i], host, y, fonts, STEP[i].icon, TR(STEP[i].title),
                     step_cb, p);
    p->timer = lv_timer_create(timer_cb, REFRESH_MS, p);
    lv_timer_pause(p->timer);
    return p;
}

void signal_path_open(SignalPath *p) {
    refresh(p);
    lv_obj_scroll_to_y(p->page.host, 0, LV_ANIM_OFF);
    ui_set_hidden(p->page.overlay, 0);
    lv_obj_move_foreground(p->page.overlay);
    lv_timer_resume(p->timer);
    ui_transition_slide_in(p->page.overlay);
}

int signal_path_is_open(const SignalPath *p) {
    return p && !lv_obj_is_hidden(p->page.overlay);
}
