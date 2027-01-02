/* ui_cards.h - raised cards that sum up one thing: what is connected, what
 * went wrong, what is playing out.  Built on ui_card(). */
#ifndef PLAYER_UI_CARDS_H
#define PLAYER_UI_CARDS_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct {
    lv_obj_t *card;
    lv_obj_t *icon;    /* NULL without an icon */
    lv_obj_t *title;
    lv_obj_t *sub;
    int h;             /* grows with ui_summary_actions() */
} UiSummary;

/* Card between the margins: icon, title and one quiet line. */
UiSummary ui_summary(lv_obj_t *parent, int y, const UiFonts *fonts,
                     const char *icon, const char *title, const char *sub);
/* Two buttons below the text, equally wide. */
void ui_summary_actions(UiSummary *c, const UiFonts *fonts,
                        const char *left, lv_event_cb_t left_cb,
                        const char *right, lv_event_cb_t right_cb, void *user);

/* Details of one connection, from the bottom edge: title, name, `count` facts
 * and two buttons.  The right one closes it, and so do the close button and the
 * scrim.  `out` receives the value label when not NULL.  Returns the scrim. */
typedef struct {
    const char *name;
    const char *value;
    lv_obj_t **out;
} UiFact;

lv_obj_t *ui_facts_sheet(lv_obj_t *parent, const UiFonts *fonts,
                         const char *title, const char *sub,
                         const UiFact *facts, int count,
                         const char *left, lv_event_cb_t left_cb,
                         const char *right, lv_event_cb_t right_cb,
                         void *user);

#endif /* PLAYER_UI_CARDS_H */
