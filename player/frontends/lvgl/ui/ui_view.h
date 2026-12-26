/* ui_view.h - the frontend's view facade (ADR-0100 Phase 3a).
 *
 * Migrated page/UI files read state through ui_view(ui) instead of reaching
 * into the PlayerCore member.  In the split shell it returns the SDK's committed
 * MfView; the in-process/wasm builds project the same shape from their local
 * core until those frontends are removed (Phase 4).
 */
#ifndef PLAYER_UI_VIEW_H
#define PLAYER_UI_VIEW_H

#include "musicos_frontend/mf_view.h"
#include "frontends/lvgl/ui/ui.h"

/* NULL only before the first handshake in a split build. */
const MfView *ui_view(PlayerUI *ui);

#endif /* PLAYER_UI_VIEW_H */
