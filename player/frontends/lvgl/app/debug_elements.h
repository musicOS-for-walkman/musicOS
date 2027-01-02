/* debug_elements.h - pages that show every shared element in every state, to
 * check a change to one of them in one look.  Reached only by
 * `--state elements-NAME` of a host build; on a device it does nothing. */
#ifndef PLAYER_DEBUG_ELEMENTS_H
#define PLAYER_DEBUG_ELEMENTS_H

#include "frontends/lvgl/ui/ui.h"

/* controls, rows, cards, sheet, dialog, state, steps */
void debug_elements_open(PlayerUI *ui, const char *name);

#endif /* PLAYER_DEBUG_ELEMENTS_H */
