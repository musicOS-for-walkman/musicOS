/* ref_ui.h - the software-rendered UI of musicos-ui-ref (ADR-0100 Phase 2b).
 *
 * This is deliberately *not* a second player UI: it is the smallest frontend
 * that proves libmusicos_frontend.a is UI-framework independent.  It paints a
 * BGRA framebuffer with the built-in 8x16 bitmap font and talks to nothing but
 * the SDK's read-only projections.
 *
 * Required MVP surface (ADR-0100 Phase 2b):
 *   1. status bar + current playback summary;
 *   2. one paginated library list, tap a row to play;
 *   3. tap handling for the power handshake (the main loop answers the ACK).
 */
#ifndef MUSICOS_UI_REF_UI_H
#define MUSICOS_UI_REF_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "musicos_frontend/mf.h"

#define REF_PANEL_W 480

/* Run-time layout derived from the panel height (800 on ZX300A, 854 on WM1A). */
typedef struct RefLayout {
    int w, h;
    int status_h;
    int header_h;
    int row_h;
    int footer_h;
    int rows;          /* list rows per page */
} RefLayout;

typedef struct RefUiState {
    int page;          /* 0-based library page */
    char toast[MF_MAX_TOAST];
    uint32_t toast_until_ms;
} RefUiState;

typedef enum RefUiAction {
    REF_ACT_NONE = 0,
    REF_ACT_TOGGLE,      /* tap the now-playing header */
    REF_ACT_PREV_PAGE,
    REF_ACT_NEXT_PAGE,
    REF_ACT_PLAY_ROW     /* tap a library row; `row_arg` is the replica index */
} RefUiAction;

void ref_ui_layout(RefLayout *out, int w, int h);
/* Reset transient state (page 0, no toast). */
void ref_ui_init(RefUiState *st);
/* Remember a toast for `ms` milliseconds (used for op results and errors). */
void ref_ui_toast(RefUiState *st, const char *text, uint32_t now_ms,
                  uint32_t ms);
/* Paint one complete BGRA frame.  Reads only committed SDK state. */
void ref_ui_draw(RefUiState *st, const MfClient *mf, const RefLayout *l,
                 uint32_t *fb, uint32_t now_ms);
/* Translate a panel tap into an action.  `index_arg` receives the library
 * replica index for REF_ACT_PLAY_ROW. */
RefUiAction ref_ui_tap(RefUiState *st, const MfClient *mf, const RefLayout *l,
                       int x, int y, int *index_arg);

#endif /* MUSICOS_UI_REF_UI_H */
